#define VK_USE_PLATFORM_WAYLAND_KHR
#include <vulkan/vulkan.h>

#include <nanovg_vk.h>

#include <giraffa/backend/evdev_keymap.hxx>
#include <giraffa/backend/wayland_vulkan_backend.hxx>
#include <giraffa/raster/nanovg_canvas.hxx>

#include <wayland-client.h>
#include <wayland-cursor.h>
#include <xkbcommon/xkbcommon.h>

#include "xdg-shell-client-protocol.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <iostream>
#include <poll.h>
#include <string>
#include <sys/mman.h>
#include <unistd.h>
#include <vector>

namespace giraffa::backend {

namespace {

const char *cursor_name_for_shape(input::CursorShape shape) noexcept {
  switch (shape) {
  case input::CursorShape::Pointer:    return "pointer";
  case input::CursorShape::Text:       return "text";
  case input::CursorShape::Grab:       return "grab";
  case input::CursorShape::Grabbing:   return "grabbing";
  case input::CursorShape::Move:       return "move";
  case input::CursorShape::ResizeN:    return "n-resize";
  case input::CursorShape::ResizeS:    return "s-resize";
  case input::CursorShape::ResizeE:    return "e-resize";
  case input::CursorShape::ResizeW:    return "w-resize";
  case input::CursorShape::ResizeNE:   return "ne-resize";
  case input::CursorShape::ResizeNW:   return "nw-resize";
  case input::CursorShape::ResizeSE:   return "se-resize";
  case input::CursorShape::ResizeSW:   return "sw-resize";
  case input::CursorShape::NotAllowed: return "not-allowed";
  case input::CursorShape::Crosshair:  return "crosshair";
  case input::CursorShape::Default:
  default:                             return "left_ptr";
  }
}

std::uint32_t find_memory_type(VkPhysicalDevice gpu, std::uint32_t type_filter,
                               VkMemoryPropertyFlags properties) {
  VkPhysicalDeviceMemoryProperties mem_props{};
  vkGetPhysicalDeviceMemoryProperties(gpu, &mem_props);
  for (std::uint32_t i = 0; i < mem_props.memoryTypeCount; ++i) {
    if ((type_filter & (1U << i)) != 0 &&
        (mem_props.memoryTypes[i].propertyFlags & properties) == properties) {
      return i;
    }
  }
  return UINT32_MAX;
}

VkFormat find_depth_stencil_format(VkPhysicalDevice gpu) {
  static constexpr std::array<VkFormat, 2> kCandidates = {
      VK_FORMAT_D24_UNORM_S8_UINT,
      VK_FORMAT_D32_SFLOAT_S8_UINT,
  };
  for (VkFormat fmt : kCandidates) {
    VkFormatProperties props{};
    vkGetPhysicalDeviceFormatProperties(gpu, fmt, &props);
    if ((props.optimalTilingFeatures &
         VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) != 0) {
      return fmt;
    }
  }
  return VK_FORMAT_D24_UNORM_S8_UINT;
}

} // namespace

struct WaylandVulkanBackend::Impl {
  // Wayland objects
  wl_display *display = nullptr;
  wl_registry *registry = nullptr;
  wl_compositor *compositor = nullptr;
  wl_shm *shm = nullptr;
  wl_seat *seat = nullptr;
  wl_pointer *pointer = nullptr;
  wl_keyboard *keyboard = nullptr;
  wl_surface *surface = nullptr;
  xdg_wm_base *xdg_wm = nullptr;
  xdg_surface *xdg_surf = nullptr;
  xdg_toplevel *toplevel = nullptr;
  wl_cursor_theme *cursor_theme = nullptr;
  wl_surface *cursor_surface = nullptr;

  // XKB keyboard state
  xkb_context *xkb_ctx = nullptr;
  xkb_keymap *xkb_km = nullptr;
  xkb_state *xkb_st = nullptr;
  input::BasicKeymap fallback_keymap;
  /// System keymap service; when set, the host's keymap is only a fallback.
  std::shared_ptr<input::IKeymapService> keymap_service;

  // Window & input state
  std::uint32_t width = 1280;
  std::uint32_t height = 720;
  std::uint32_t pending_width = 1280;
  std::uint32_t pending_height = 720;
  bool configured = false;
  bool resize_pending = false;
  bool closed = false;

  float pointer_x = 0.0f;
  float pointer_y = 0.0f;
  std::uint32_t modifiers = 0;
  std::uint32_t last_enter_serial = 0;
  input::CursorShape current_cursor = input::CursorShape::Default;
  std::vector<input::InputEvent> staged_events;

  // Vulkan objects
  VkInstance vk_instance = VK_NULL_HANDLE;
  VkSurfaceKHR vk_surface = VK_NULL_HANDLE;
  VkPhysicalDevice vk_gpu = VK_NULL_HANDLE;
  VkDevice vk_device = VK_NULL_HANDLE;
  VkQueue vk_queue = VK_NULL_HANDLE;
  std::uint32_t vk_queue_family = UINT32_MAX;

  VkSwapchainKHR swapchain = VK_NULL_HANDLE;
  VkFormat swapchain_format = VK_FORMAT_B8G8R8A8_UNORM;
  VkFormat depth_format = VK_FORMAT_D24_UNORM_S8_UINT;
  VkExtent2D swapchain_extent{};
  std::vector<VkImage> swapchain_images;
  std::vector<VkImageView> swapchain_views;
  std::vector<VkFramebuffer> framebuffers;

  VkImage depth_image = VK_NULL_HANDLE;
  VkDeviceMemory depth_memory = VK_NULL_HANDLE;
  VkImageView depth_view = VK_NULL_HANDLE;

  VkRenderPass render_pass = VK_NULL_HANDLE;
  VkCommandPool cmd_pool = VK_NULL_HANDLE;
  std::vector<VkCommandBuffer> cmd_buffers;
  /// Separate buffer for NanoVG texture uploads, which can happen mid-frame
  /// (font atlas growth) and must never touch the frame being recorded.
  VkCommandBuffer upload_cmd = VK_NULL_HANDLE;

  VkSemaphore image_available_sem = VK_NULL_HANDLE;
  VkSemaphore render_finished_sem = VK_NULL_HANDLE;
  VkFence in_flight_fence = VK_NULL_HANDLE;
  std::uint32_t current_frame = 0;

  // NanoVG Vulkan context & canvas
  NVGcontext *nvg = nullptr;
  std::unique_ptr<raster::NanoVGCanvas> canvas;

  struct SavedFont {
    raster::FontId id;
    std::string name;
    std::vector<std::uint8_t> bytes;
  };
  std::vector<SavedFont> registered_fonts;

  // ---- Wayland listener callbacks ----
  static void on_xdg_wm_ping(void * /*data*/, xdg_wm_base *wm,
                             std::uint32_t serial) {
    xdg_wm_base_pong(wm, serial);
  }

  static void on_xdg_surface_configure(void *data, xdg_surface *surf,
                                       std::uint32_t serial) {
    auto *self = static_cast<Impl *>(data);
    xdg_surface_ack_configure(surf, serial);
    self->configured = true;
    if (self->pending_width > 0 && self->pending_height > 0 &&
        (self->pending_width != self->width ||
         self->pending_height != self->height)) {
      self->width = self->pending_width;
      self->height = self->pending_height;
      self->resize_pending = true;
    }
  }

  static void on_xdg_toplevel_configure(void *data, xdg_toplevel * /*tl*/,
                                        std::int32_t w, std::int32_t h,
                                        wl_array * /*states*/) {
    auto *self = static_cast<Impl *>(data);
    if (w > 0 && h > 0) {
      self->pending_width = static_cast<std::uint32_t>(w);
      self->pending_height = static_cast<std::uint32_t>(h);
    }
  }

  static void on_xdg_toplevel_close(void *data, xdg_toplevel * /*tl*/) {
    static_cast<Impl *>(data)->closed = true;
  }

  static void on_pointer_enter(void *data, wl_pointer * /*ptr*/,
                               std::uint32_t serial, wl_surface * /*surf*/,
                               wl_fixed_t sx, wl_fixed_t sy) {
    auto *self = static_cast<Impl *>(data);
    self->last_enter_serial = serial;
    self->pointer_x = static_cast<float>(wl_fixed_to_double(sx));
    self->pointer_y = static_cast<float>(wl_fixed_to_double(sy));
    self->apply_cursor(self->current_cursor);
    self->staged_events.emplace_back(input::PointerMoveEvent{
        self->pointer_x, self->pointer_y, self->modifiers, 0});
  }

  static void on_pointer_leave(void *data, wl_pointer * /*ptr*/,
                               std::uint32_t /*serial*/,
                               wl_surface * /*surf*/) {
    auto *self = static_cast<Impl *>(data);
    self->staged_events.emplace_back(input::PointerLeaveEvent{0});
  }

  static void on_pointer_motion(void *data, wl_pointer * /*ptr*/,
                                std::uint32_t time_ms, wl_fixed_t sx,
                                wl_fixed_t sy) {
    auto *self = static_cast<Impl *>(data);
    self->pointer_x = static_cast<float>(wl_fixed_to_double(sx));
    self->pointer_y = static_cast<float>(wl_fixed_to_double(sy));
    self->staged_events.emplace_back(input::PointerMoveEvent{
        self->pointer_x, self->pointer_y, self->modifiers,
        static_cast<std::uint64_t>(time_ms) * 1000000ULL});
  }

  static void on_pointer_button(void *data, wl_pointer * /*ptr*/,
                                std::uint32_t /*serial*/, std::uint32_t time_ms,
                                std::uint32_t button, std::uint32_t state) {
    auto *self = static_cast<Impl *>(data);
    const std::uint32_t mb = evdev_button_to_mouse_button(button);
    const auto act = (state == WL_POINTER_BUTTON_STATE_PRESSED)
                         ? input::ButtonAction::Pressed
                         : input::ButtonAction::Released;
    self->staged_events.emplace_back(input::PointerButtonEvent{
        mb, act, self->pointer_x, self->pointer_y, self->modifiers,
        static_cast<std::uint64_t>(time_ms) * 1000000ULL});
  }

  static void on_pointer_axis(void *data, wl_pointer * /*ptr*/,
                              std::uint32_t time_ms, std::uint32_t axis,
                              wl_fixed_t value) {
    auto *self = static_cast<Impl *>(data);
    const float v = static_cast<float>(wl_fixed_to_double(value));
    const float dx = (axis == WL_POINTER_AXIS_HORIZONTAL_SCROLL) ? v : 0.0f;
    const float dy = (axis == WL_POINTER_AXIS_VERTICAL_SCROLL) ? v : 0.0f;
    self->staged_events.emplace_back(input::PointerScrollEvent{
        dx, dy, self->pointer_x, self->pointer_y, self->modifiers,
        static_cast<std::uint64_t>(time_ms) * 1000000ULL});
  }

  static void on_pointer_frame(void *, wl_pointer *) {}
  static void on_pointer_axis_source(void *, wl_pointer *, std::uint32_t) {}
  static void on_pointer_axis_stop(void *, wl_pointer *, std::uint32_t,
                                   std::uint32_t) {}
  static void on_pointer_axis_discrete(void *, wl_pointer *, std::uint32_t,
                                       std::int32_t) {}

  static void on_keyboard_keymap(void *data, wl_keyboard * /*kb*/,
                                 std::uint32_t format, std::int32_t fd,
                                 std::uint32_t size) {
    auto *self = static_cast<Impl *>(data);
    if (format != WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1 || fd < 0) {
      if (fd >= 0) {
        ::close(fd);
      }
      return;
    }
    void *map = ::mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd, 0);
    ::close(fd);
    if (map == MAP_FAILED) {
      return;
    }
    if (self->xkb_st != nullptr) {
      xkb_state_unref(self->xkb_st);
      self->xkb_st = nullptr;
    }
    if (self->xkb_km != nullptr) {
      xkb_keymap_unref(self->xkb_km);
      self->xkb_km = nullptr;
    }
    self->xkb_km = xkb_keymap_new_from_string(
        self->xkb_ctx, static_cast<const char *>(map),
        XKB_KEYMAP_FORMAT_TEXT_V1, XKB_KEYMAP_COMPILE_NO_FLAGS);
    ::munmap(map, size);
    if (self->xkb_km != nullptr) {
      self->xkb_st = xkb_state_new(self->xkb_km);
    }
  }

  static void on_keyboard_enter(void *, wl_keyboard *, std::uint32_t,
                                wl_surface *, wl_array *) {}
  static void on_keyboard_leave(void *data, wl_keyboard *, std::uint32_t,
                                wl_surface *) {
    // Keys released outside our window never reach us: forget held keys.
    auto *self = static_cast<Impl *>(data);
    if (self->keymap_service) {
      self->keymap_service->release_all_keys();
      self->modifiers = self->keymap_service->modifiers();
    }
  }

  static void on_keyboard_key(void *data, wl_keyboard * /*kb*/,
                              std::uint32_t /*serial*/, std::uint32_t time_ms,
                              std::uint32_t key, std::uint32_t state) {
    auto *self = static_cast<Impl *>(data);
    const input::KeyCode kc = evdev_key_to_keycode(key);
    const auto act = (state == WL_KEYBOARD_KEY_STATE_PRESSED)
                         ? input::KeyAction::Pressed
                         : input::KeyAction::Released;
    const std::uint64_t ts_ns =
        static_cast<std::uint64_t>(time_ms) * 1000000ULL;

    std::uint32_t sym = 0;
    std::string utf8;
    std::uint32_t group = 0;
    if (self->keymap_service) {
      // Same layouts / group as a standalone session ([keyboard] config).
      const auto tr = self->keymap_service->process_key(kc, key, act);
      sym = tr.keysym;
      utf8 = tr.utf8;
      group = tr.layout_group;
      self->modifiers = tr.modifiers;
    } else if (self->xkb_st != nullptr) {
      const xkb_keycode_t xkb_code = key + 8;
      sym = static_cast<std::uint32_t>(
          xkb_state_key_get_one_sym(self->xkb_st, xkb_code));
      if (act == input::KeyAction::Pressed) {
        char buf[32]{};
        const int n =
            xkb_state_key_get_utf8(self->xkb_st, xkb_code, buf, sizeof(buf));
        if (n > 0 && static_cast<unsigned char>(buf[0]) >= 0x20U) {
          utf8.assign(buf, static_cast<std::size_t>(n));
        }
      }
    } else {
      const auto tr = self->fallback_keymap.translate(kc, act, self->modifiers);
      sym = tr.keysym;
      utf8 = tr.utf8;
    }

    self->staged_events.emplace_back(
        input::KeyInputEvent{kc, key, sym, act, self->modifiers, ts_ns, group});
    if (act == input::KeyAction::Pressed && !utf8.empty()) {
      self->staged_events.emplace_back(input::TextInputEvent{utf8, ts_ns});
    }
  }

  static void on_keyboard_modifiers(void *data, wl_keyboard * /*kb*/,
                                    std::uint32_t /*serial*/,
                                    std::uint32_t depressed,
                                    std::uint32_t latched, std::uint32_t locked,
                                    std::uint32_t group) {
    auto *self = static_cast<Impl *>(data);
    if (self->keymap_service || self->xkb_st == nullptr) {
      return; // the keymap service tracks modifiers from the keys themselves
    }
    xkb_state_update_mask(self->xkb_st, depressed, latched, locked, 0, 0,
                          group);
    std::uint32_t m = 0;
    if (xkb_state_mod_name_is_active(self->xkb_st, XKB_MOD_NAME_SHIFT,
                                     XKB_STATE_MODS_EFFECTIVE) > 0) {
      m |= input::ModShift;
    }
    if (xkb_state_mod_name_is_active(self->xkb_st, XKB_MOD_NAME_CTRL,
                                     XKB_STATE_MODS_EFFECTIVE) > 0) {
      m |= input::ModControl;
    }
    if (xkb_state_mod_name_is_active(self->xkb_st, XKB_MOD_NAME_ALT,
                                     XKB_STATE_MODS_EFFECTIVE) > 0) {
      m |= input::ModAlt;
    }
    if (xkb_state_mod_name_is_active(self->xkb_st, XKB_MOD_NAME_LOGO,
                                     XKB_STATE_MODS_EFFECTIVE) > 0) {
      m |= input::ModSuper;
    }
    self->modifiers = m;
  }

  static void on_keyboard_repeat_info(void *, wl_keyboard *, std::int32_t,
                                      std::int32_t) {}

  static void on_seat_capabilities(void *data, wl_seat *st,
                                   std::uint32_t caps) {
    auto *self = static_cast<Impl *>(data);
    static const wl_pointer_listener kPointerListener = {
        &on_pointer_enter,        &on_pointer_leave,
        &on_pointer_motion,       &on_pointer_button,
        &on_pointer_axis,         &on_pointer_frame,
        &on_pointer_axis_source,  &on_pointer_axis_stop,
        &on_pointer_axis_discrete,
    };
    static const wl_keyboard_listener kKeyboardListener = {
        &on_keyboard_keymap,    &on_keyboard_enter,
        &on_keyboard_leave,     &on_keyboard_key,
        &on_keyboard_modifiers, &on_keyboard_repeat_info,
    };

    if ((caps & WL_SEAT_CAPABILITY_POINTER) != 0 && self->pointer == nullptr) {
      self->pointer = wl_seat_get_pointer(st);
      wl_pointer_add_listener(self->pointer, &kPointerListener, self);
    }
    if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) != 0 &&
        self->keyboard == nullptr) {
      self->keyboard = wl_seat_get_keyboard(st);
      wl_keyboard_add_listener(self->keyboard, &kKeyboardListener, self);
    }
  }

  static void on_seat_name(void *, wl_seat *, const char *) {}

  static void on_registry_global(void *data, wl_registry *reg, std::uint32_t id,
                                 const char *iface, std::uint32_t version) {
    auto *self = static_cast<Impl *>(data);
    static const xdg_wm_base_listener kXdgWmListener = {&on_xdg_wm_ping};
    static const wl_seat_listener kSeatListener = {&on_seat_capabilities,
                                                   &on_seat_name};

    if (std::strcmp(iface, wl_compositor_interface.name) == 0) {
      self->compositor = static_cast<wl_compositor *>(
          wl_registry_bind(reg, id, &wl_compositor_interface,
                           std::min<std::uint32_t>(version, 4)));
    } else if (std::strcmp(iface, wl_shm_interface.name) == 0) {
      self->shm = static_cast<wl_shm *>(
          wl_registry_bind(reg, id, &wl_shm_interface, 1));
    } else if (std::strcmp(iface, xdg_wm_base_interface.name) == 0) {
      self->xdg_wm = static_cast<xdg_wm_base *>(
          wl_registry_bind(reg, id, &xdg_wm_base_interface, 1));
      xdg_wm_base_add_listener(self->xdg_wm, &kXdgWmListener, self);
    } else if (std::strcmp(iface, wl_seat_interface.name) == 0) {
      self->seat = static_cast<wl_seat *>(
          wl_registry_bind(reg, id, &wl_seat_interface,
                           std::min<std::uint32_t>(version, 5)));
      wl_seat_add_listener(self->seat, &kSeatListener, self);
    }
  }

  static void on_registry_global_remove(void *, wl_registry *, std::uint32_t) {}

  void apply_cursor(input::CursorShape shape) {
    current_cursor = shape;
    if (pointer == nullptr || cursor_theme == nullptr ||
        cursor_surface == nullptr || last_enter_serial == 0) {
      return;
    }
    wl_cursor *cur =
        wl_cursor_theme_get_cursor(cursor_theme, cursor_name_for_shape(shape));
    if (cur == nullptr) {
      cur = wl_cursor_theme_get_cursor(cursor_theme, "left_ptr");
    }
    if (cur == nullptr || cur->image_count == 0) {
      return;
    }
    wl_cursor_image *img = cur->images[0];
    wl_buffer *buf = wl_cursor_image_get_buffer(img);
    if (buf == nullptr) {
      return;
    }
    wl_pointer_set_cursor(pointer, last_enter_serial, cursor_surface,
                          static_cast<std::int32_t>(img->hotspot_x),
                          static_cast<std::int32_t>(img->hotspot_y));
    wl_surface_attach(cursor_surface, buf, 0, 0);
    wl_surface_damage(cursor_surface, 0, 0,
                      static_cast<std::int32_t>(img->width),
                      static_cast<std::int32_t>(img->height));
    wl_surface_commit(cursor_surface);
  }

  // ---- Vulkan setup & swapchain lifecycle ----
  bool init_vulkan() {
    VkApplicationInfo app{};
    app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app.pApplicationName = "GiraffaDesktop";
    app.apiVersion = VK_API_VERSION_1_1;

    const char *exts[] = {VK_KHR_SURFACE_EXTENSION_NAME,
                          VK_KHR_WAYLAND_SURFACE_EXTENSION_NAME};
    VkInstanceCreateInfo ici{};
    ici.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    ici.pApplicationInfo = &app;
    ici.enabledExtensionCount = 2;
    ici.ppEnabledExtensionNames = exts;

    if (vkCreateInstance(&ici, nullptr, &vk_instance) != VK_SUCCESS) {
      return false;
    }

    VkWaylandSurfaceCreateInfoKHR sci{};
    sci.sType = VK_STRUCTURE_TYPE_WAYLAND_SURFACE_CREATE_INFO_KHR;
    sci.display = display;
    sci.surface = surface;
    if (vkCreateWaylandSurfaceKHR(vk_instance, &sci, nullptr, &vk_surface) !=
        VK_SUCCESS) {
      return false;
    }

    std::uint32_t gpu_count = 0;
    vkEnumeratePhysicalDevices(vk_instance, &gpu_count, nullptr);
    if (gpu_count == 0) {
      return false;
    }
    std::vector<VkPhysicalDevice> gpus(gpu_count);
    vkEnumeratePhysicalDevices(vk_instance, &gpu_count, gpus.data());

    for (VkPhysicalDevice candidate : gpus) {
      std::uint32_t qcount = 0;
      vkGetPhysicalDeviceQueueFamilyProperties(candidate, &qcount, nullptr);
      std::vector<VkQueueFamilyProperties> qprops(qcount);
      vkGetPhysicalDeviceQueueFamilyProperties(candidate, &qcount,
                                               qprops.data());
      for (std::uint32_t i = 0; i < qcount; ++i) {
        VkBool32 present_ok = VK_FALSE;
        vkGetPhysicalDeviceSurfaceSupportKHR(candidate, i, vk_surface,
                                             &present_ok);
        if ((qprops[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) != 0 &&
            present_ok == VK_TRUE) {
          vk_gpu = candidate;
          vk_queue_family = i;
          break;
        }
      }
      if (vk_gpu != VK_NULL_HANDLE) {
        break;
      }
    }
    if (vk_gpu == VK_NULL_HANDLE) {
      return false;
    }

    const float prio = 1.0f;
    VkDeviceQueueCreateInfo qci{};
    qci.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    qci.queueFamilyIndex = vk_queue_family;
    qci.queueCount = 1;
    qci.pQueuePriorities = &prio;

    const char *dev_exts[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
    VkDeviceCreateInfo dci{};
    dci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    dci.queueCreateInfoCount = 1;
    dci.pQueueCreateInfos = &qci;
    dci.enabledExtensionCount = 1;
    dci.ppEnabledExtensionNames = dev_exts;

    if (vkCreateDevice(vk_gpu, &dci, nullptr, &vk_device) != VK_SUCCESS) {
      return false;
    }
    vkGetDeviceQueue(vk_device, vk_queue_family, 0, &vk_queue);

    VkCommandPoolCreateInfo cpci{};
    cpci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    cpci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    cpci.queueFamilyIndex = vk_queue_family;
    if (vkCreateCommandPool(vk_device, &cpci, nullptr, &cmd_pool) !=
        VK_SUCCESS) {
      return false;
    }

    VkSemaphoreCreateInfo sem_ci{};
    sem_ci.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    VkFenceCreateInfo fence_ci{};
    fence_ci.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    fence_ci.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    if (vkCreateSemaphore(vk_device, &sem_ci, nullptr, &image_available_sem) !=
            VK_SUCCESS ||
        vkCreateSemaphore(vk_device, &sem_ci, nullptr, &render_finished_sem) !=
            VK_SUCCESS ||
        vkCreateFence(vk_device, &fence_ci, nullptr, &in_flight_fence) !=
            VK_SUCCESS) {
      return false;
    }

    depth_format = find_depth_stencil_format(vk_gpu);
    return create_swapchain_and_nvg();
  }

  void destroy_swapchain_and_nvg() {
    if (vk_device == VK_NULL_HANDLE) {
      return;
    }
    vkDeviceWaitIdle(vk_device);

    canvas.reset();
    if (nvg != nullptr) {
      nvgDeleteVk(nvg);
      nvg = nullptr;
    }
    if (!cmd_buffers.empty()) {
      vkFreeCommandBuffers(vk_device, cmd_pool,
                           static_cast<std::uint32_t>(cmd_buffers.size()),
                           cmd_buffers.data());
      cmd_buffers.clear();
    }
    if (upload_cmd != VK_NULL_HANDLE) {
      vkFreeCommandBuffers(vk_device, cmd_pool, 1, &upload_cmd);
      upload_cmd = VK_NULL_HANDLE;
    }
    for (VkFramebuffer fb : framebuffers) {
      vkDestroyFramebuffer(vk_device, fb, nullptr);
    }
    framebuffers.clear();
    if (depth_view != VK_NULL_HANDLE) {
      vkDestroyImageView(vk_device, depth_view, nullptr);
      depth_view = VK_NULL_HANDLE;
    }
    if (depth_image != VK_NULL_HANDLE) {
      vkDestroyImage(vk_device, depth_image, nullptr);
      depth_image = VK_NULL_HANDLE;
    }
    if (depth_memory != VK_NULL_HANDLE) {
      vkFreeMemory(vk_device, depth_memory, nullptr);
      depth_memory = VK_NULL_HANDLE;
    }
    for (VkImageView iv : swapchain_views) {
      vkDestroyImageView(vk_device, iv, nullptr);
    }
    swapchain_views.clear();
    swapchain_images.clear();
    if (render_pass != VK_NULL_HANDLE) {
      vkDestroyRenderPass(vk_device, render_pass, nullptr);
      render_pass = VK_NULL_HANDLE;
    }
    if (swapchain != VK_NULL_HANDLE) {
      vkDestroySwapchainKHR(vk_device, swapchain, nullptr);
      swapchain = VK_NULL_HANDLE;
    }
  }

  bool create_swapchain_and_nvg() {
    VkSurfaceCapabilitiesKHR caps{};
    vkGetPhysicalDeviceSurfaceCapabilitiesKHR(vk_gpu, vk_surface, &caps);

    std::uint32_t fmt_count = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(vk_gpu, vk_surface, &fmt_count,
                                         nullptr);
    if (fmt_count == 0) {
      return false;
    }
    std::vector<VkSurfaceFormatKHR> fmts(fmt_count);
    vkGetPhysicalDeviceSurfaceFormatsKHR(vk_gpu, vk_surface, &fmt_count,
                                         fmts.data());

    VkSurfaceFormatKHR chosen = fmts[0];
    for (const auto &f : fmts) {
      if (f.format == VK_FORMAT_B8G8R8A8_UNORM &&
          f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
        chosen = f;
        break;
      }
    }
    swapchain_format = chosen.format;

    if (caps.currentExtent.width != UINT32_MAX) {
      swapchain_extent = caps.currentExtent;
    } else {
      swapchain_extent.width =
          std::clamp(width, caps.minImageExtent.width, caps.maxImageExtent.width);
      swapchain_extent.height = std::clamp(height, caps.minImageExtent.height,
                                           caps.maxImageExtent.height);
    }
    width = std::max<std::uint32_t>(1, swapchain_extent.width);
    height = std::max<std::uint32_t>(1, swapchain_extent.height);

    std::uint32_t img_count = caps.minImageCount + 1;
    if (caps.maxImageCount > 0 && img_count > caps.maxImageCount) {
      img_count = caps.maxImageCount;
    }

    VkSwapchainCreateInfoKHR sc_ci{};
    sc_ci.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    sc_ci.surface = vk_surface;
    sc_ci.minImageCount = img_count;
    sc_ci.imageFormat = chosen.format;
    sc_ci.imageColorSpace = chosen.colorSpace;
    sc_ci.imageExtent = swapchain_extent;
    sc_ci.imageArrayLayers = 1;
    sc_ci.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    sc_ci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    sc_ci.preTransform = caps.currentTransform;
    sc_ci.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    sc_ci.presentMode = VK_PRESENT_MODE_FIFO_KHR;
    sc_ci.clipped = VK_TRUE;

    if (vkCreateSwapchainKHR(vk_device, &sc_ci, nullptr, &swapchain) !=
        VK_SUCCESS) {
      return false;
    }

    std::uint32_t actual_count = 0;
    vkGetSwapchainImagesKHR(vk_device, swapchain, &actual_count, nullptr);
    swapchain_images.resize(actual_count);
    vkGetSwapchainImagesKHR(vk_device, swapchain, &actual_count,
                            swapchain_images.data());

    swapchain_views.resize(actual_count);
    for (std::uint32_t i = 0; i < actual_count; ++i) {
      VkImageViewCreateInfo iv{};
      iv.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
      iv.image = swapchain_images[i];
      iv.viewType = VK_IMAGE_VIEW_TYPE_2D;
      iv.format = swapchain_format;
      iv.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
      iv.subresourceRange.levelCount = 1;
      iv.subresourceRange.layerCount = 1;
      if (vkCreateImageView(vk_device, &iv, nullptr, &swapchain_views[i]) !=
          VK_SUCCESS) {
        return false;
      }
    }

    // Depth + Stencil attachment required by nanovg_vulkan for stencil fills/strokes
    VkImageCreateInfo di{};
    di.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    di.imageType = VK_IMAGE_TYPE_2D;
    di.format = depth_format;
    di.extent = {swapchain_extent.width, swapchain_extent.height, 1};
    di.mipLevels = 1;
    di.arrayLayers = 1;
    di.samples = VK_SAMPLE_COUNT_1_BIT;
    di.tiling = VK_IMAGE_TILING_OPTIMAL;
    di.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    if (vkCreateImage(vk_device, &di, nullptr, &depth_image) != VK_SUCCESS) {
      return false;
    }
    VkMemoryRequirements mem_req{};
    vkGetImageMemoryRequirements(vk_device, depth_image, &mem_req);
    VkMemoryAllocateInfo mai{};
    mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    mai.allocationSize = mem_req.size;
    mai.memoryTypeIndex = find_memory_type(vk_gpu, mem_req.memoryTypeBits,
                                           VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (mai.memoryTypeIndex == UINT32_MAX ||
        vkAllocateMemory(vk_device, &mai, nullptr, &depth_memory) !=
            VK_SUCCESS ||
        vkBindImageMemory(vk_device, depth_image, depth_memory, 0) !=
            VK_SUCCESS) {
      return false;
    }

    VkImageViewCreateInfo div{};
    div.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    div.image = depth_image;
    div.viewType = VK_IMAGE_VIEW_TYPE_2D;
    div.format = depth_format;
    div.subresourceRange.aspectMask =
        VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
    div.subresourceRange.levelCount = 1;
    div.subresourceRange.layerCount = 1;
    if (vkCreateImageView(vk_device, &div, nullptr, &depth_view) !=
        VK_SUCCESS) {
      return false;
    }

    // Render pass (color + depth/stencil)
    std::array<VkAttachmentDescription, 2> attachments{};
    attachments[0].format = swapchain_format;
    attachments[0].samples = VK_SAMPLE_COUNT_1_BIT;
    attachments[0].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    attachments[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    attachments[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachments[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachments[0].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    attachments[0].finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;

    attachments[1].format = depth_format;
    attachments[1].samples = VK_SAMPLE_COUNT_1_BIT;
    attachments[1].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    attachments[1].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachments[1].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    attachments[1].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachments[1].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    attachments[1].finalLayout =
        VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

    VkAttachmentReference color_ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkAttachmentReference depth_ref{
        1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};

    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &color_ref;
    subpass.pDepthStencilAttachment = &depth_ref;

    VkSubpassDependency dep{};
    dep.srcSubpass = VK_SUBPASS_EXTERNAL;
    dep.dstSubpass = 0;
    dep.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                       VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
    dep.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                       VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
    dep.srcAccessMask = 0;
    dep.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                        VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;

    VkRenderPassCreateInfo rpci{};
    rpci.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    rpci.attachmentCount = static_cast<std::uint32_t>(attachments.size());
    rpci.pAttachments = attachments.data();
    rpci.subpassCount = 1;
    rpci.pSubpasses = &subpass;
    rpci.dependencyCount = 1;
    rpci.pDependencies = &dep;
    if (vkCreateRenderPass(vk_device, &rpci, nullptr, &render_pass) !=
        VK_SUCCESS) {
      return false;
    }

    framebuffers.resize(actual_count);
    for (std::uint32_t i = 0; i < actual_count; ++i) {
      std::array<VkImageView, 2> views = {swapchain_views[i], depth_view};
      VkFramebufferCreateInfo fbci{};
      fbci.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
      fbci.renderPass = render_pass;
      fbci.attachmentCount = static_cast<std::uint32_t>(views.size());
      fbci.pAttachments = views.data();
      fbci.width = swapchain_extent.width;
      fbci.height = swapchain_extent.height;
      fbci.layers = 1;
      if (vkCreateFramebuffer(vk_device, &fbci, nullptr, &framebuffers[i]) !=
          VK_SUCCESS) {
        return false;
      }
    }

    cmd_buffers.resize(actual_count);
    VkCommandBufferAllocateInfo cbai{};
    cbai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    cbai.commandPool = cmd_pool;
    cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cbai.commandBufferCount = actual_count;
    if (vkAllocateCommandBuffers(vk_device, &cbai, cmd_buffers.data()) !=
        VK_SUCCESS) {
      return false;
    }

    VkCommandBufferAllocateInfo up{};
    up.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    up.commandPool = cmd_pool;
    up.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    up.commandBufferCount = 1;
    if (vkAllocateCommandBuffers(vk_device, &up, &upload_cmd) != VK_SUCCESS) {
      return false;
    }

    current_frame = 0;
    VKNVGCreateInfo nvg_ci{};
    nvg_ci.gpu = vk_gpu;
    nvg_ci.device = vk_device;
    nvg_ci.renderpass = render_pass;
    nvg_ci.cmdBuffer = cmd_buffers.data();
    nvg_ci.swapchainImageCount = actual_count;
    nvg_ci.currentFrame = &current_frame;
    nvg_ci.uploadCmdBuffer = upload_cmd;

    nvg = nvgCreateVk(nvg_ci, NVG_ANTIALIAS | NVG_STENCIL_STROKES, vk_queue);
    if (nvg == nullptr) {
      return false;
    }
    canvas = std::make_unique<raster::NanoVGCanvas>(nvg);

    // Re-register any previously loaded fonts into the fresh NanoVG context
    for (const auto &f : registered_fonts) {
      canvas->register_font(f.id, f.name, f.bytes);
    }
    return true;
  }
};

WaylandVulkanBackend::WaylandVulkanBackend()
    : m_Impl(std::make_unique<Impl>()) {}

WaylandVulkanBackend::~WaylandVulkanBackend() { shutdown(); }

bool WaylandVulkanBackend::initialize(std::uint32_t width, std::uint32_t height,
                                      std::string_view title) {
  shutdown();
  m_Impl->width = std::max<std::uint32_t>(1, width);
  m_Impl->height = std::max<std::uint32_t>(1, height);
  m_Impl->pending_width = m_Impl->width;
  m_Impl->pending_height = m_Impl->height;
  m_Impl->closed = false;

  m_Impl->xkb_ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
  m_Impl->display = wl_display_connect(nullptr);
  if (m_Impl->display == nullptr) {
    return false;
  }

  static const wl_registry_listener kRegistryListener = {
      &Impl::on_registry_global, &Impl::on_registry_global_remove};
  m_Impl->registry = wl_display_get_registry(m_Impl->display);
  wl_registry_add_listener(m_Impl->registry, &kRegistryListener, m_Impl.get());
  wl_display_roundtrip(m_Impl->display);

  if (m_Impl->compositor == nullptr || m_Impl->xdg_wm == nullptr) {
    shutdown();
    return false;
  }

  if (m_Impl->shm != nullptr) {
    m_Impl->cursor_theme = wl_cursor_theme_load(nullptr, 24, m_Impl->shm);
    m_Impl->cursor_surface = wl_compositor_create_surface(m_Impl->compositor);
  }

  m_Impl->surface = wl_compositor_create_surface(m_Impl->compositor);
  m_Impl->xdg_surf =
      xdg_wm_base_get_xdg_surface(m_Impl->xdg_wm, m_Impl->surface);
  static const xdg_surface_listener kXdgSurfListener = {
      &Impl::on_xdg_surface_configure};
  xdg_surface_add_listener(m_Impl->xdg_surf, &kXdgSurfListener, m_Impl.get());

  m_Impl->toplevel = xdg_surface_get_toplevel(m_Impl->xdg_surf);
  static const xdg_toplevel_listener kToplevelListener = {
      &Impl::on_xdg_toplevel_configure, &Impl::on_xdg_toplevel_close};
  xdg_toplevel_add_listener(m_Impl->toplevel, &kToplevelListener, m_Impl.get());

  std::string title_str(title);
  xdg_toplevel_set_title(m_Impl->toplevel, title_str.c_str());
  xdg_toplevel_set_app_id(m_Impl->toplevel, "org.giraffa.desktop");
  wl_surface_commit(m_Impl->surface);

  while (!m_Impl->configured && !m_Impl->closed) {
    if (wl_display_dispatch(m_Impl->display) < 0) {
      shutdown();
      return false;
    }
  }

  if (!m_Impl->init_vulkan()) {
    shutdown();
    return false;
  }
  return true;
}

void WaylandVulkanBackend::shutdown() {
  if (!m_Impl) {
    return;
  }
  m_Impl->destroy_swapchain_and_nvg();

  if (m_Impl->vk_device != VK_NULL_HANDLE) {
    if (m_Impl->in_flight_fence != VK_NULL_HANDLE) {
      vkDestroyFence(m_Impl->vk_device, m_Impl->in_flight_fence, nullptr);
      m_Impl->in_flight_fence = VK_NULL_HANDLE;
    }
    if (m_Impl->image_available_sem != VK_NULL_HANDLE) {
      vkDestroySemaphore(m_Impl->vk_device, m_Impl->image_available_sem,
                         nullptr);
      m_Impl->image_available_sem = VK_NULL_HANDLE;
    }
    if (m_Impl->render_finished_sem != VK_NULL_HANDLE) {
      vkDestroySemaphore(m_Impl->vk_device, m_Impl->render_finished_sem,
                         nullptr);
      m_Impl->render_finished_sem = VK_NULL_HANDLE;
    }
    if (m_Impl->cmd_pool != VK_NULL_HANDLE) {
      vkDestroyCommandPool(m_Impl->vk_device, m_Impl->cmd_pool, nullptr);
      m_Impl->cmd_pool = VK_NULL_HANDLE;
    }
    vkDestroyDevice(m_Impl->vk_device, nullptr);
    m_Impl->vk_device = VK_NULL_HANDLE;
  }
  if (m_Impl->vk_surface != VK_NULL_HANDLE) {
    vkDestroySurfaceKHR(m_Impl->vk_instance, m_Impl->vk_surface, nullptr);
    m_Impl->vk_surface = VK_NULL_HANDLE;
  }
  if (m_Impl->vk_instance != VK_NULL_HANDLE) {
    vkDestroyInstance(m_Impl->vk_instance, nullptr);
    m_Impl->vk_instance = VK_NULL_HANDLE;
  }

  if (m_Impl->xkb_st != nullptr) {
    xkb_state_unref(m_Impl->xkb_st);
    m_Impl->xkb_st = nullptr;
  }
  if (m_Impl->xkb_km != nullptr) {
    xkb_keymap_unref(m_Impl->xkb_km);
    m_Impl->xkb_km = nullptr;
  }
  if (m_Impl->xkb_ctx != nullptr) {
    xkb_context_unref(m_Impl->xkb_ctx);
    m_Impl->xkb_ctx = nullptr;
  }

  if (m_Impl->cursor_surface != nullptr) {
    wl_surface_destroy(m_Impl->cursor_surface);
    m_Impl->cursor_surface = nullptr;
  }
  if (m_Impl->cursor_theme != nullptr) {
    wl_cursor_theme_destroy(m_Impl->cursor_theme);
    m_Impl->cursor_theme = nullptr;
  }
  if (m_Impl->toplevel != nullptr) {
    xdg_toplevel_destroy(m_Impl->toplevel);
    m_Impl->toplevel = nullptr;
  }
  if (m_Impl->xdg_surf != nullptr) {
    xdg_surface_destroy(m_Impl->xdg_surf);
    m_Impl->xdg_surf = nullptr;
  }
  if (m_Impl->surface != nullptr) {
    wl_surface_destroy(m_Impl->surface);
    m_Impl->surface = nullptr;
  }
  if (m_Impl->pointer != nullptr) {
    wl_pointer_destroy(m_Impl->pointer);
    m_Impl->pointer = nullptr;
  }
  if (m_Impl->keyboard != nullptr) {
    wl_keyboard_destroy(m_Impl->keyboard);
    m_Impl->keyboard = nullptr;
  }
  if (m_Impl->seat != nullptr) {
    wl_seat_destroy(m_Impl->seat);
    m_Impl->seat = nullptr;
  }
  if (m_Impl->xdg_wm != nullptr) {
    xdg_wm_base_destroy(m_Impl->xdg_wm);
    m_Impl->xdg_wm = nullptr;
  }
  if (m_Impl->shm != nullptr) {
    wl_shm_destroy(m_Impl->shm);
    m_Impl->shm = nullptr;
  }
  if (m_Impl->compositor != nullptr) {
    wl_compositor_destroy(m_Impl->compositor);
    m_Impl->compositor = nullptr;
  }
  if (m_Impl->registry != nullptr) {
    wl_registry_destroy(m_Impl->registry);
    m_Impl->registry = nullptr;
  }
  if (m_Impl->display != nullptr) {
    wl_display_disconnect(m_Impl->display);
    m_Impl->display = nullptr;
  }
}

void WaylandVulkanBackend::poll_events(input::InputQueue &out_queue) {
  if (m_Impl->display == nullptr) {
    return;
  }

  wl_display_dispatch_pending(m_Impl->display);
  wl_display_flush(m_Impl->display);

  struct pollfd pfd {};
  pfd.fd = wl_display_get_fd(m_Impl->display);
  pfd.events = POLLIN;
  if (::poll(&pfd, 1, 0) > 0) {
    if (wl_display_dispatch(m_Impl->display) < 0) {
      m_Impl->closed = true;
    }
  }

  for (auto &ev : m_Impl->staged_events) {
    out_queue.push(std::move(ev));
  }
  m_Impl->staged_events.clear();
}

bool WaylandVulkanBackend::register_font(
    raster::FontId font_id, std::string_view name,
    std::span<const std::uint8_t> font_bytes) {
  Impl::SavedFont sf;
  sf.id = font_id;
  sf.name = std::string(name);
  sf.bytes.assign(font_bytes.begin(), font_bytes.end());
  m_Impl->registered_fonts.push_back(std::move(sf));
  if (m_Impl->canvas) {
    return m_Impl->canvas->register_font(font_id, name, font_bytes);
  }
  return true;
}

void WaylandVulkanBackend::set_keymap_service(
    std::shared_ptr<input::IKeymapService> keymap) {
  m_Impl->keymap_service = std::move(keymap);
}

void WaylandVulkanBackend::set_cursor(input::CursorShape shape) {
  if (shape != m_Impl->current_cursor) {
    m_Impl->apply_cursor(shape);
  }
}

bool WaylandVulkanBackend::present_display_list(
    const raster::DisplayList &display_list) {
  if (m_Impl->vk_device == VK_NULL_HANDLE || m_Impl->nvg == nullptr ||
      !m_Impl->canvas) {
    return false;
  }

  if (m_Impl->resize_pending) {
    m_Impl->resize_pending = false;
    m_Impl->destroy_swapchain_and_nvg();
    if (!m_Impl->create_swapchain_and_nvg()) {
      return false;
    }
  }

  vkWaitForFences(m_Impl->vk_device, 1, &m_Impl->in_flight_fence, VK_TRUE,
                  UINT64_MAX);

  std::uint32_t img_idx = 0;
  VkResult res = vkAcquireNextImageKHR(
      m_Impl->vk_device, m_Impl->swapchain, UINT64_MAX,
      m_Impl->image_available_sem, VK_NULL_HANDLE, &img_idx);
  if (res == VK_ERROR_OUT_OF_DATE_KHR) {
    m_Impl->destroy_swapchain_and_nvg();
    return m_Impl->create_swapchain_and_nvg();
  }
  if (res != VK_SUCCESS && res != VK_SUBOPTIMAL_KHR) {
    return false;
  }

  m_Impl->current_frame = img_idx;

  // CRITICAL for nanovg_vulkan: upload/create textures OUTSIDE vkBeginCommandBuffer!
  display_list.upload_images(*m_Impl->canvas);

  vkResetFences(m_Impl->vk_device, 1, &m_Impl->in_flight_fence);
  VkCommandBuffer cmd = m_Impl->cmd_buffers[img_idx];
  vkResetCommandBuffer(cmd, 0);

  VkCommandBufferBeginInfo cbi{};
  cbi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
  cbi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  if (vkBeginCommandBuffer(cmd, &cbi) != VK_SUCCESS) {
    return false;
  }

  std::array<VkClearValue, 2> clears{};
  clears[0].color = {{0.043f, 0.067f, 0.125f, 1.0f}}; // Deep Giraffa slate
  clears[1].depthStencil = {1.0f, 0};

  VkRenderPassBeginInfo rpbi{};
  rpbi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
  rpbi.renderPass = m_Impl->render_pass;
  rpbi.framebuffer = m_Impl->framebuffers[img_idx];
  rpbi.renderArea.extent = m_Impl->swapchain_extent;
  rpbi.clearValueCount = static_cast<std::uint32_t>(clears.size());
  rpbi.pClearValues = clears.data();

  vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);

  // nanovg_vulkan enables VK_DYNAMIC_STATE_VIEWPORT and VK_DYNAMIC_STATE_SCISSOR
  VkViewport viewport{};
  viewport.x = 0.0f;
  viewport.y = 0.0f;
  viewport.width = static_cast<float>(m_Impl->swapchain_extent.width);
  viewport.height = static_cast<float>(m_Impl->swapchain_extent.height);
  viewport.minDepth = 0.0f;
  viewport.maxDepth = 1.0f;
  vkCmdSetViewport(cmd, 0, 1, &viewport);

  VkRect2D scissor{};
  scissor.offset = {0, 0};
  scissor.extent = m_Impl->swapchain_extent;
  vkCmdSetScissor(cmd, 0, 1, &scissor);

  nvgBeginFrame(m_Impl->nvg, static_cast<float>(m_Impl->width),
                static_cast<float>(m_Impl->height), 1.0f);
  display_list.replay_commands(*m_Impl->canvas);
  nvgEndFrame(m_Impl->nvg);

  vkCmdEndRenderPass(cmd);
  if (vkEndCommandBuffer(cmd) != VK_SUCCESS) {
    return false;
  }

  VkPipelineStageFlags wait_stage =
      VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
  VkSubmitInfo si{};
  si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
  si.waitSemaphoreCount = 1;
  si.pWaitSemaphores = &m_Impl->image_available_sem;
  si.pWaitDstStageMask = &wait_stage;
  si.commandBufferCount = 1;
  si.pCommandBuffers = &cmd;
  si.signalSemaphoreCount = 1;
  si.pSignalSemaphores = &m_Impl->render_finished_sem;

  if (vkQueueSubmit(m_Impl->vk_queue, 1, &si, m_Impl->in_flight_fence) !=
      VK_SUCCESS) {
    return false;
  }

  VkPresentInfoKHR pi{};
  pi.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
  pi.waitSemaphoreCount = 1;
  pi.pWaitSemaphores = &m_Impl->render_finished_sem;
  pi.swapchainCount = 1;
  pi.pSwapchains = &m_Impl->swapchain;
  pi.pImageIndices = &img_idx;

  res = vkQueuePresentKHR(m_Impl->vk_queue, &pi);
  if (res == VK_ERROR_OUT_OF_DATE_KHR || res == VK_SUBOPTIMAL_KHR) {
    m_Impl->resize_pending = true;
  }
  return true;
}

std::uint32_t WaylandVulkanBackend::width() const noexcept {
  return m_Impl->width;
}
std::uint32_t WaylandVulkanBackend::height() const noexcept {
  return m_Impl->height;
}
float WaylandVulkanBackend::scale_factor() const noexcept { return 1.0f; }
bool WaylandVulkanBackend::should_close() const noexcept {
  return m_Impl->closed;
}

} // namespace giraffa::backend
