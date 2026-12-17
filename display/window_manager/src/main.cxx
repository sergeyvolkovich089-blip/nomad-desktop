#include <giraffa/apps/app_registry.hxx>
#include <giraffa/apps/launcher.hxx>
#include <giraffa/backend/libinput_source.hxx>
#include <giraffa/backend/platform_backend.hxx>
#include <giraffa/config/session_config.hxx>
#include <giraffa/config/theme_pack.hxx>
#include <giraffa/ipc/shared_memory.hxx>
#include <giraffa/ipc/transport.hxx>
#include <giraffa/protocol/codec.hxx>
#include <giraffa/raster/raster_engine.hxx>
#include <giraffa/raster/shell_surface.hxx>
#include <giraffa/raster/window_theme.hxx>
#include <giraffa/vfs/launch_memory.hxx>
#include <giraffa/vfs/trash_policy.hxx>
#include <giraffa/vfs/vfs_backend.hxx>
#include <giraffa/wm/project_snapshot.hxx>
#include <giraffa/wm/wm_thread.hxx>

#if defined(GIRAFFA_HAS_WAYLAND_VULKAN)
#include <giraffa/backend/wayland_vulkan_backend.hxx>
#endif

#if defined(GIRAFFA_HAS_POSIX_IPC)
#include <giraffa/ipc/posix_transport.hxx>
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace {

using namespace giraffa;

constexpr raster::SurfaceId kDesktopSurfaceId = 9000;

std::filesystem::path resolve_project_path(std::string_view raw_path) {
  std::filesystem::path p(raw_path);
  if (p.is_absolute()) {
    return p;
  }
  if (std::filesystem::exists(p)) {
    return p;
  }
  return std::filesystem::path(GIRAFFA_PROJECT_ROOT) / p;
}

std::vector<std::uint8_t> read_file_bytes(const std::filesystem::path &path) {
  std::ifstream ifs(path, std::ios::binary | std::ios::ate);
  if (!ifs) {
    return {};
  }
  const auto sz = ifs.tellg();
  if (sz <= 0) {
    return {};
  }
  std::vector<std::uint8_t> buf(static_cast<std::size_t>(sz));
  ifs.seekg(0, std::ios::beg);
  ifs.read(reinterpret_cast<char *>(buf.data()), sz);
  return buf;
}


struct ClientSession {
  std::uint64_t id = 0;
  std::string client_name;
  std::unique_ptr<ipc::ITransportChannel> channel;
  std::vector<raster::SurfaceId> surfaces;
};

struct LiveSessionState {
  config::SessionConfig cfg;
  config::ThemePack theme;
  std::vector<std::string> available_themes;
  std::uint32_t viewport_w = 1280;
  std::uint32_t viewport_h = 720;
  std::size_t active_board_index = 0;
  bool rail_collapsed = false;
  bool rail_collapsed_before_max = false;
  raster::SurfaceId maximized_surface = 0;
  std::string status_text;
  std::vector<std::string> shelf_items;
  std::vector<std::pair<raster::SurfaceId, std::string>> morphed_widgets;
  std::vector<std::pair<raster::SurfaceId, std::string>> running_windows;
  std::uint64_t frame_counter = 0;
};

raster::ShellInfoCard os_service_info(std::string_view service_id,
                                   const LiveSessionState &st) {
  std::string title(service_id);
  std::string kind = "OS Service";
  std::string detail = "active";

  if (service_id == "compositor") {
    title = "Giraffa Compositor";
    kind = "Vulkan / Mode 1+2";
    detail = "Frames: " + std::to_string(st.frame_counter);
  } else if (service_id == "input_hal") {
    title = "Input HAL";
    kind = "libinput / evdev";
    detail = backend::LibinputSource::is_compiled_with_libinput()
                 ? "native libinput"
                 : "host wayland input";
  } else if (service_id == "powerbox") {
    title = "Powerbox Broker";
    kind = "OsHandle IPC";
    detail = "Windows: " + std::to_string(st.running_windows.size());
  } else if (service_id == "vfs_trash") {
    title = "VFS & Trash Policy";
    kind = "ITrashPolicy";
    detail = "policy: " + st.cfg.trash_policy +
             " | shred: " + std::to_string(st.cfg.shredder_passes) + "x";
  } else if (service_id == "theme_engine") {
    title = "Theme Engine";
    kind = "HTML+CSS Pack";
    detail = st.theme.tokens.name + " (" +
             std::to_string(st.available_themes.size()) + " installed)";
  }

  return raster::ShellInfoCard{title, kind, detail};
}

/// Thread-safe mailbox between the session thread (builds models) and the
/// compositor thread (owns the native shell surface and paints it).
struct ShellHandle {
  std::mutex mu;
  std::shared_ptr<raster::ShellSurfaceContent> surface;
  std::shared_ptr<const raster::ShellModel> latest;

  void publish(std::shared_ptr<const raster::ShellModel> m) {
    std::lock_guard lock(mu);
    latest = std::move(m);
    if (surface) surface->set_model(latest);
  }
  void attach(std::shared_ptr<raster::ShellSurfaceContent> s) {
    std::lock_guard lock(mu);
    surface = std::move(s);
    if (latest) surface->set_model(latest);
  }
};

raster::Color color_or(const std::string &hex, raster::Color fb = {}) {
  return raster::parse_hex_color(hex, fb);
}

std::shared_ptr<const raster::ShellModel>
build_shell_model(const LiveSessionState &st) {
  using namespace raster;
  auto m = std::make_shared<ShellModel>();
  m->style = ShellStyle::from_tokens(st.theme.tokens);
  m->style.inner_radius = static_cast<float>(st.cfg.panel_inner_corner_radius);
  m->style.header_height = static_cast<float>(st.cfg.window_header_height);
  m->theme_name = st.theme.tokens.name;
  m->status_text = st.status_text;
  m->top_height = static_cast<float>(st.cfg.panel_top_height);
  m->rail_collapsed = st.rail_collapsed;
  m->rail_width = static_cast<float>(st.rail_collapsed
                                         ? st.cfg.panel_right_collapsed_width
                                         : st.cfg.panel_right_width);

  for (std::size_t i = 0; i < st.cfg.boards.size(); ++i) {
    const auto &b = st.cfg.boards[i];
    m->boards.push_back(ShellBoard{b.id, b.name, b.locked,
                                   i == st.active_board_index,
                                   color_or(b.accent_color, m->style.accent)});
  }

  if (st.active_board_index < st.cfg.boards.size()) {
    const auto &ab = st.cfg.boards[st.active_board_index];
    if (ab.locked) {
      m->stage_header =
          "Immutable OS Board: " + ab.name + " (protected system services)";
      for (const auto &svc : ab.services) {
        m->info_cards.push_back(os_service_info(svc, st));
      }
    } else {
      m->stage_header =
          "Project Space: " + ab.name + " | Theme: " + st.theme.tokens.name;
    }
  }

  for (const auto &[sid, title] : st.running_windows) {
    m->dock.push_back(ShellDockItem{sid, title});
  }

  for (const auto &[sid, title] : st.morphed_widgets) {
    RailCard rc;
    rc.kind = RailCardKind::Morphed;
    rc.id = "popout-" + std::to_string(sid);
    rc.title = title.empty() ? "Win #" + std::to_string(sid) : title;
    rc.mini_tag = title.empty() ? "W" : title.substr(0, 2);
    rc.lines = {"Live responsive widget"};
    m->rail.push_back(std::move(rc));
  }
  for (const auto &w : st.cfg.panel_widgets) {
    RailCard rc;
    rc.id = w + "-card";
    rc.mini_tag = w.empty() ? "?" : w.substr(0, 2);
    if (w == "telemetry") {
      rc.id = "telemetry";
      rc.title = "System";
      rc.badge = std::to_string(st.running_windows.size()) + " win";
      rc.lines = {"Theme: " + st.theme.tokens.name,
                  "Trash: " + st.cfg.trash_policy};
    } else if (w == "shelf") {
      rc.kind = RailCardKind::Shelf;
      rc.id = "shelf-drop";
      rc.title = "Flow Shelf";
      rc.badge = std::to_string(st.shelf_items.size());
      rc.mini_tag = std::to_string(st.shelf_items.size());
      rc.chips = st.shelf_items;
      rc.hint = "Drop live objects here";
      rc.obj_type = "giraffa/fs.dir";
      rc.obj_ref = "giraffa://session/shelf";
      rc.obj_label = "Flow Shelf";
      rc.accepts = {"giraffa/export.save-source", "giraffa/fs.file",
                    "giraffa/project.snapshot", "text/*"};
    } else if (w == "transformer") {
      rc.kind = RailCardKind::Transformer;
      rc.id = "transformer-drop";
      rc.title = "Transformer";
      rc.badge = "Drop";
      rc.hint = "Drop object to export onto Shelf";
      rc.obj_type = "giraffa/flow.transformer";
      rc.obj_ref = "giraffa://session/transformer";
      rc.obj_label = "Transformer";
      rc.accepts = {"giraffa/export.save-source", "giraffa/fs.file", "text/*"};
    } else {
      rc.title = w;
    }
    m->rail.push_back(std::move(rc));
  }

  if (st.maximized_surface != 0 && st.cfg.merge_maximized_header) {
    std::string title = "Window #" + std::to_string(st.maximized_surface);
    for (const auto &[sid, t] : st.running_windows) {
      if (sid == st.maximized_surface && !t.empty()) {
        title = t;
        break;
      }
    }
    const auto &ac = st.theme.tokens.default_app_colors;
    m->merged.active = true;
    m->merged.title = title;
    m->merged.primary_bg = color_or(ac.primary_bg);
    m->merged.primary_fg = color_or(ac.primary_fg);
    m->merged.slash_bg = color_or(ac.slash_bg);
    m->merged.secondary_bg = color_or(ac.secondary_bg);
    m->merged.secondary_fg = color_or(ac.secondary_fg);
  }
  return m;
}

void push_session_shell(ShellHandle &h, const LiveSessionState &st) {
  h.publish(build_shell_model(st));
}

raster::RectF compute_workarea(const LiveSessionState &st) {
  const float rail_w = static_cast<float>(
      st.rail_collapsed ? st.cfg.panel_right_collapsed_width
                        : st.cfg.panel_right_width);
  const float top_h = static_cast<float>(st.cfg.panel_top_height);
  return raster::RectF{
      0.0f, top_h,
      std::max(100.0f, static_cast<float>(st.viewport_w) - rail_w),
      std::max(100.0f, static_cast<float>(st.viewport_h) - top_h)};
}

} // namespace

int main(int argc, char **argv) {
  bool headless = false;
  bool use_libinput = false;
  int max_frames = -1;
  std::string config_path = "config/session.conf";
  std::string theme_override;
  std::string socket_path = "/tmp/giraffa-display.sock";
  std::string open_project_path;

  if (const char *env_cfg = std::getenv("GIRAFFA_CONFIG");
      env_cfg != nullptr && env_cfg[0] != '\0') {
    config_path = env_cfg;
  }
  if (const char *env_sock = std::getenv("GIRAFFA_DISPLAY");
      env_sock != nullptr && env_sock[0] != '\0') {
    socket_path = env_sock;
  }

  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "--headless") {
      headless = true;
    } else if (arg == "--libinput") {
      use_libinput = true;
    } else if (arg == "--config" && i + 1 < argc) {
      config_path = argv[++i];
    } else if (arg == "--theme" && i + 1 < argc) {
      theme_override = argv[++i];
    } else if (arg == "--socket" && i + 1 < argc) {
      socket_path = argv[++i];
    } else if (arg == "--frames" && i + 1 < argc) {
      max_frames = std::atoi(argv[++i]);
    } else if (arg == "--open-project" && i + 1 < argc) {
      open_project_path = argv[++i];
    }
  }

  // 1) Load data-driven SessionConfig & ThemePack (zero hardcodes!)
  LiveSessionState session;
  const auto resolved_cfg_path = resolve_project_path(config_path);
  if (!config::SessionConfig::load_file(resolved_cfg_path.string(),
                                        session.cfg)) {
    std::cerr << "[WM] Failed to load session config: " << resolved_cfg_path
              << "\n";
    return 1;
  }
  if (!theme_override.empty()) {
    session.cfg.theme = theme_override;
  }

  const auto themes_dir = resolve_project_path(session.cfg.themes_dir);
  session.available_themes =
      config::ThemePack::list_available_themes(themes_dir.string());
  if (!config::ThemePack::load(themes_dir.string(), session.cfg.theme,
                               session.theme)) {
    std::cerr << "[WM] Failed to load theme \"" << session.cfg.theme
              << "\" from " << themes_dir << "\n";
    return 1;
  }

  session.rail_collapsed = session.cfg.panel_right_collapsed;
  // Pick first non-locked user board as initial active board
  for (std::size_t i = 0; i < session.cfg.boards.size(); ++i) {
    if (!session.cfg.boards[i].locked) {
      session.active_board_index = i;
      break;
    }
  }
  session.status_text = "Loaded " + session.theme.tokens.name + " (" +
                        std::to_string(session.cfg.window_header_height) +
                        "px header)";

  const auto font_path = resolve_project_path(session.cfg.font_path);
  const auto projects_dir = resolve_project_path(session.cfg.projects_dir);
  auto host_vfs = vfs::create_local_fs_vfs();
  host_vfs->mkdir_p(projects_dir.string());

  // Trusted application manifests: the only source of commands the session runs.
  const std::filesystem::path apps_dir =
      session.cfg.apps_dir.empty()
          ? std::filesystem::path(GIRAFFA_DEFAULT_APPS_DIR)
          : resolve_project_path(session.cfg.apps_dir);
  apps::AppRegistry app_registry;
  (void)app_registry.load_dir(*host_vfs, apps_dir.string());
  auto app_launcher = apps::create_posix_launcher();
  std::cout << "[WM] Apps: " << app_registry.all().size() << " manifest(s) in "
            << apps_dir << (app_launcher ? "" : " (no process launcher)")
            << "\n";

  std::cout << "[WM] Config: " << resolved_cfg_path
            << " | Theme: " << session.theme.tokens.name
            << " | Boards: " << session.cfg.boards.size() << "\n";

  // 2) Optional nested Wayland + Vulkan backend
  std::unique_ptr<backend::IPlatformBackend> display_backend;
  if (!headless) {
#if defined(GIRAFFA_HAS_WAYLAND_VULKAN)
    auto wl_vk = std::make_unique<backend::WaylandVulkanBackend>();
    if (wl_vk->initialize(
            session.viewport_w, session.viewport_h,
            "GiraffaOS — Hybrid Compositor (" + session.theme.tokens.name + ")")) {
      display_backend = std::move(wl_vk);
      session.viewport_w = display_backend->width();
      session.viewport_h = display_backend->height();
      std::cout << "[WM] Nested Wayland + Vulkan backend active ("
                << session.viewport_w << "x" << session.viewport_h << ")\n";
    } else {
      std::cerr << "[WM] Wayland/Vulkan init failed, falling back to --headless.\n";
      headless = true;
    }
#else
    headless = true;
#endif
  }

  // Optional libinput hardware source
  backend::LibinputSource libinput_src(nullptr,
                                       static_cast<float>(session.viewport_w),
                                       static_cast<float>(session.viewport_h));
  if (use_libinput && libinput_src.open_udev_seat("seat0")) {
    std::cout << "[WM] libinput udev seat0 active\n";
  }

  const auto font_bytes = read_file_bytes(font_path);
  if (display_backend && !font_bytes.empty()) {
    display_backend->register_font(1, "Roboto", font_bytes);
  }

  // 3) Native ┐-panel shell: drawn directly on the canvas (no HTML);
  //    themes only provide color tokens / metrics.
  ShellHandle shell;
  push_session_shell(shell, session);

  // 4) Launch WindowManagerThread with data-driven WindowTheme & boards
#if defined(GIRAFFA_HAS_POSIX_IPC)
  auto shm_alloc = ipc::posix::create_posix_shm_allocator();
#else
  auto shm_alloc = ipc::create_in_memory_shm_allocator();
#endif

  wm::WindowManagerThread wm_thread(compute_workarea(session), shm_alloc);
  wm_thread.start();

  const auto initial_theme = raster::WindowTheme::from_theme_pack(
      session.theme, session.cfg.window_header_height);

  wm_thread.post_command(
      [&](raster::RasterEngine &engine, wm::WindowManager &wm) {
        if (!font_bytes.empty() &&
            engine.fonts().register_font_file("Roboto", 400, false,
                                              font_path.string())) {
          engine.fonts().set_default_family("Roboto");
        }
        engine.scene().set_window_theme(initial_theme);
        wm.workspaces().configure_boards(session.cfg.boards);
        auto shell_surface =
            std::make_shared<raster::ShellSurfaceContent>(engine.fonts());
        shell.attach(shell_surface);
        engine.register_native_surface(
            kDesktopSurfaceId,
            raster::RectF{0.0f, 0.0f, static_cast<float>(session.viewport_w),
                          static_cast<float>(session.viewport_h)},
            std::move(shell_surface), protocol::SurfaceRole::Desktop);
      });
  wm_thread.wait_idle();

  // 5) POSIX AF_UNIX IPC server + live ┐-panel & Powerbox routing
  std::atomic<bool> stop_ipc{false};
  std::mutex state_mutex;
  std::unordered_map<std::uint64_t, std::unique_ptr<ClientSession>> clients;
  std::unordered_map<raster::SurfaceId, std::uint64_t> surface_owner;
  std::unordered_map<raster::SurfaceId, std::string> surface_titles;
  std::unordered_map<std::uint64_t, ipc::SharedMemoryRegion> drop_shms;
  std::unordered_map<std::uint64_t, std::string> drop_targets;
  std::uint64_t next_client_id = 1;

  // `.giraffa-project` capture state: touched only on the WM thread.
  struct PendingProjectSave {
    std::string file_name;
    std::string full_path;
  };
  wm::ProjectSnapshotCollector project_collector;
  std::optional<PendingProjectSave> project_save_target;
  std::uint64_t next_snapshot_id = 1;
  // Finished saves handed back to the main loop: (ok, file_name).
  std::mutex save_results_mutex;
  std::vector<std::pair<bool, std::string>> save_results;

  auto refresh_shell_locked = [&]() {
    session.running_windows.clear();
    for (const auto &[sid, title] : surface_titles) {
      session.running_windows.emplace_back(sid, title);
    }
    push_session_shell(shell, session);
  };

  // Reopens a `.giraffa-project` (call with state_mutex held):
  // switch to its board, queue window restores, THEN start the apps, so a
  // fast app cannot create its surface before the restore is queued.
  auto open_project_locked = [&](const std::filesystem::path &path) {
    const auto snap = vfs::ProjectSnapshot::load_from_vfs(*host_vfs, path.string());
    if (!snap) {
      session.status_text = "Cannot open project: " + path.filename().string();
      refresh_shell_locked();
      return;
    }
    for (std::size_t i = 0; i < session.cfg.boards.size(); ++i) {
      const auto &b = session.cfg.boards[i];
      if (!b.locked && b.name == snap->project_name) {
        session.active_board_index = i;
        wm_thread.post_command(
            [i](raster::RasterEngine &, wm::WindowManager &wm) {
              wm.switch_workspace(static_cast<wm::WorkspaceId>(i));
            });
        break;
      }
    }
    wm_thread.post_command(
        [snap = *snap](raster::RasterEngine &eng, wm::WindowManager &) {
          (void)wm::queue_project_restore(eng, snap);
        });
    wm_thread.wait_idle();

    const auto plan = apps::plan_project_open(*snap, app_registry, socket_path);
    std::size_t started = 0;
    for (const auto &rq : plan.launches) {
      if (app_launcher && app_launcher->launch(rq)) {
        ++started;
      } else {
        std::cerr << "[WM] Failed to launch " << rq.app_id << "\n";
      }
    }
    session.status_text = "Opened " + snap->project_name + ": " +
                          std::to_string(started) + " app(s)";
    if (!plan.unknown_apps.empty()) {
      session.status_text += ", not installed:";
      for (const auto &id : plan.unknown_apps) {
        session.status_text += " " + id;
      }
    }
    std::cout << "[WM] " << session.status_text << "\n";
    refresh_shell_locked();
  };

  std::thread ipc_thread;
#if defined(GIRAFFA_HAS_POSIX_IPC)
  auto ipc_server = ipc::posix::create_unix_server(socket_path);
  if (ipc_server) {
    std::cout << "[WM] Listening for Giraffa libdisplay clients on "
              << socket_path << "\n";
    ipc_thread = std::thread([&]() {
      while (!stop_ipc.load(std::memory_order_relaxed)) {
        if (auto ch = ipc_server->accept(5)) {
          std::lock_guard lock(state_mutex);
          const auto cid = next_client_id++;
          auto sess = std::make_unique<ClientSession>();
          sess->id = cid;
          sess->channel = std::move(ch);
          clients.emplace(cid, std::move(sess));
          std::cout << "[WM] Client #" << cid << " connected\n";
        }

        std::vector<std::uint64_t> disconnected;
        {
          std::lock_guard lock(state_mutex);
          bool dock_dirty = false;
          for (auto &[cid, sess] : clients) {
            ipc::Packet pkt;
            while (true) {
              const auto st = sess->channel->recv(pkt, 0);
              if (st == ipc::TransportStatus::Ok) {
                if (const auto *env =
                        protocol::decode_client_envelope(pkt.payload)) {
                  if (env->payload_type() == protocol::ClientMessage::Hello) {
                    if (const auto *h = env->payload_as_Hello();
                        h && h->client_name()) {
                      sess->client_name = h->client_name()->str();
                    }
                  } else if (env->payload_type() ==
                             protocol::ClientMessage::CreateSurface) {
                    if (const auto *cs = env->payload_as_CreateSurface();
                        cs && raster::client_of_surface(cs->surface_id()) ==
                                  cid) {
                      // Ids outside the client's range are rejected by
                      // RasterEngine; never let them hijack surface_owner.
                      surface_owner[cs->surface_id()] = cid;
                      sess->surfaces.push_back(cs->surface_id());
                      surface_titles[cs->surface_id()] =
                          cs->title() ? cs->title()->str() : sess->client_name;
                      dock_dirty = true;
                    }
                  }
                }
                wm_thread.post_client_packet(std::move(pkt), cid);
                continue;
              }
              if (st == ipc::TransportStatus::Closed ||
                  st == ipc::TransportStatus::Error) {
                disconnected.push_back(cid);
              }
              break;
            }
          }
          for (const auto cid : disconnected) {
            if (auto it = clients.find(cid); it != clients.end()) {
              for (const auto sid : it->second->surfaces) {
                surface_owner.erase(sid);
                surface_titles.erase(sid);
                dock_dirty = true;
                wm_thread.post_command([sid](raster::RasterEngine &eng,
                                             wm::WindowManager &wm) {
                  wm.unmanage_window(sid);
                  eng.scene().destroy_window(sid);
                });
              }
              clients.erase(it);
              std::cout << "[WM] Client #" << cid << " disconnected\n";
            }
          }
          if (dock_dirty) {
            refresh_shell_locked();
          }
        }

        auto outgoing = wm_thread.drain_outgoing_packets();
        if (!outgoing.empty()) {
          std::lock_guard lock(state_mutex);
          for (auto &rp : outgoing) {
            if (rp.destination_surface == kDesktopSurfaceId) {
              if (const auto *env =
                      protocol::decode_server_envelope(rp.packet.payload)) {
                // Interactive ┐-panel clicks!
                if (env->payload_type() == protocol::ServerMessage::UiEvent) {
                  if (const auto *ui = env->payload_as_UiEvent();
                      ui && ui->kind() == protocol::UiEventKind::Click &&
                      ui->target_id()) {
                    const std::string tid = ui->target_id()->str();
                    if (tid == "btn-toggle-rail") {
                      session.rail_collapsed = !session.rail_collapsed;
                      session.status_text =
                          session.rail_collapsed
                              ? "Widget rail collapsed to miniatures"
                              : "Widget rail expanded";
                      const auto wa = compute_workarea(session);
                      std::vector<raster::SurfaceId> widget_ids;
                      for (const auto &mw : session.morphed_widgets) {
                        widget_ids.push_back(mw.first);
                      }
                      const auto widget_mode =
                          session.rail_collapsed
                              ? protocol::SurfacePresentationMode::Mini
                              : protocol::SurfacePresentationMode::Widget;
                      wm_thread.post_command(
                          [wa, widget_ids, widget_mode](
                              raster::RasterEngine &eng,
                              wm::WindowManager &wm) {
                            wm.set_workarea(wa);
                            for (const auto id : widget_ids) {
                              (void)eng.notify_presentation_mode(id,
                                                                 widget_mode);
                            }
                          });
                      refresh_shell_locked();
                    } else if (tid == "btn-cycle-theme" &&
                               !session.available_themes.empty()) {
                      auto it = std::find(session.available_themes.begin(),
                                          session.available_themes.end(),
                                          session.theme.tokens.name);
                      std::size_t idx =
                          (it == session.available_themes.end())
                              ? 0
                              : (static_cast<std::size_t>(
                                     it - session.available_themes.begin()) +
                                 1) %
                                    session.available_themes.size();
                      config::ThemePack next_pack;
                      if (config::ThemePack::load(themes_dir.string(),
                                                  session.available_themes[idx],
                                                  next_pack)) {
                        session.theme = std::move(next_pack);
                        session.cfg.theme = session.theme.tokens.name;
                        session.status_text =
                            "Switched theme -> " + session.theme.tokens.name;
                        const auto next_wt =
                            raster::WindowTheme::from_theme_pack(
                                session.theme,
                                session.cfg.window_header_height);
                        wm_thread.post_command(
                            [next_wt](raster::RasterEngine &eng,
                                      wm::WindowManager &) {
                              eng.scene().set_window_theme(next_wt);
                            });
                        refresh_shell_locked();
                      }
                    } else if (tid == "btn-save-project" &&
                               session.active_board_index <
                                   session.cfg.boards.size()) {
                      const auto &b =
                          session.cfg.boards[session.active_board_index];
                      if (!b.locked) {
                        // Native State Snapshot API: ask native apps of the
                        // active board for their state, finish asynchronously
                        // (see pump_project_save in the main loop).
                        vfs::ProjectSnapshot base;
                        base.project_name = b.name;
                        base.theme_name = session.theme.tokens.name;
                        base.accent_color = b.accent_color;
                        base.shelf_object_uris = session.shelf_items;
                        const std::string fname = b.id + ".giraffa-project";
                        const std::string full_path =
                            (projects_dir / fname).string();
                        const auto ws_id =
                            static_cast<wm::WorkspaceId>(
                                session.active_board_index);
                        session.status_text = "Saving project " + b.name + "...";
                        wm_thread.post_command(
                            [&, base, fname, full_path, ws_id](
                                raster::RasterEngine &eng,
                                wm::WindowManager &wm) mutable {
                              if (project_collector.active()) {
                                return; // previous save still collecting
                              }
                              auto windows =
                                  wm::collect_board_windows(eng, wm, ws_id);
                              std::vector<raster::SurfaceId> ids;
                              for (const auto &w : windows) {
                                ids.push_back(w.id);
                              }
                              const auto sid = next_snapshot_id++;
                              auto asked =
                                  eng.request_state_snapshots(sid, ids);
                              project_collector.begin(sid, std::move(base),
                                                      std::move(windows),
                                                      std::move(asked));
                              project_save_target =
                                  PendingProjectSave{fname, full_path};
                            });
                        refresh_shell_locked();
                      } else {
                        session.status_text =
                            "Locked OS boards cannot be exported as projects";
                        refresh_shell_locked();
                      }
                    } else if (tid == "btn-merged-unmax" &&
                               session.maximized_surface != 0) {
                      const auto sid = session.maximized_surface;
                      session.maximized_surface = 0;
                      if (session.cfg.auto_collapse_widgets_on_max) {
                        session.rail_collapsed =
                            session.rail_collapsed_before_max;
                      }
                      const auto wa = compute_workarea(session);
                      wm_thread.post_command(
                          [sid, wa](raster::RasterEngine &eng,
                                    wm::WindowManager &wm) {
                            wm.set_workarea(wa);
                            if (auto *w = eng.scene().find_window(sid)) {
                              eng.scene().set_window_maximized(sid, false);
                              eng.scene().set_window_decoration(
                                  sid, protocol::DecorationMode::Themed);
                              eng.scene().set_window_geometry(
                                  sid, raster::RectF{80.0f, 60.0f, 560.0f,
                                                     420.0f});
                            }
                          });
                      session.status_text = "Restored floating window";
                      refresh_shell_locked();
                    } else if (tid == "btn-merged-close" &&
                               session.maximized_surface != 0) {
                      const auto sid = session.maximized_surface;
                      session.maximized_surface = 0;
                      if (session.cfg.auto_collapse_widgets_on_max) {
                        session.rail_collapsed =
                            session.rail_collapsed_before_max;
                      }
                      const auto wa = compute_workarea(session);
                      wm_thread.post_command(
                          [sid, wa](raster::RasterEngine &,
                                    wm::WindowManager &wm) {
                            wm.set_workarea(wa);
                            wm.request_close_window(sid);
                          });
                      refresh_shell_locked();
                    } else if (tid.starts_with("popout-")) {
                      const auto sid = static_cast<raster::SurfaceId>(
                          std::stoull(tid.substr(7)));
                      session.morphed_widgets.erase(
                          std::remove_if(session.morphed_widgets.begin(),
                                         session.morphed_widgets.end(),
                                         [sid](const auto &p) {
                                           return p.first == sid;
                                         }),
                          session.morphed_widgets.end());
                      wm_thread.post_command(
                          [sid](raster::RasterEngine &eng,
                                wm::WindowManager &) {
                            if (auto *w = eng.scene().find_window(sid)) {
                              w->visible = true;
                              w->interactive = true;
                              eng.scene().raise_window(sid);
                              eng.scene().set_window_focused(sid);
                            }
                            (void)eng.notify_presentation_mode(
                                sid,
                                protocol::SurfacePresentationMode::Window);
                          });
                      session.status_text = "Popped widget back to window";
                      refresh_shell_locked();
                    } else if (tid.starts_with("shelf-item-")) {
                      const auto idx = static_cast<std::size_t>(
                          std::strtoull(tid.c_str() + 11, nullptr, 10));
                      if (idx < session.shelf_items.size()) {
                        const std::string item = session.shelf_items[idx];
                        // Only project files, and only from projects_dir.
                        const auto name =
                            std::filesystem::path(item).filename();
                        if (name.extension() == ".giraffa-project") {
                          open_project_locked(projects_dir / name);
                        } else {
                          session.status_text = "Shelf: " + item;
                          refresh_shell_locked();
                        }
                      }
                    } else if (tid.starts_with("board-")) {
                      const std::string key = tid.substr(6);
                      for (std::size_t i = 0; i < session.cfg.boards.size();
                           ++i) {
                        if (session.cfg.boards[i].id == key) {
                          session.active_board_index = i;
                          session.status_text =
                              "Board: " + session.cfg.boards[i].name;
                          wm_thread.post_command(
                              [i](raster::RasterEngine &,
                                  wm::WindowManager &wm) {
                                wm.switch_workspace(
                                    static_cast<wm::WorkspaceId>(i));
                              });
                          refresh_shell_locked();
                          break;
                        }
                      }
                    }
                  }
                } else if (env->payload_type() ==
                           protocol::ServerMessage::PresentationDropped) {
                  if (const auto *pd = env->payload_as_PresentationDropped()) {
                    auto region = shm_alloc->allocate(65536, "giraffa-drop");
                    if (region.valid()) {
                      const std::string tgt_id =
                          pd->target_element_id()
                              ? pd->target_element_id()->str()
                              : "shelf-drop";
                      flatbuffers::FlatBufferBuilder b(256);
                      const auto neg = b.CreateString("text/markdown");
                      const auto tgt =
                          b.CreateString("giraffa://session/" + tgt_id);
                      const auto acc = protocol::CreateAcceptTransfer(
                          b, pd->transfer_id(), true, neg, tgt, 0);
                      const auto cenv = protocol::CreateClientEnvelope(
                          b, 1, protocol::ClientMessage::AcceptTransfer,
                          acc.Union());
                      b.Finish(cenv);
                      ipc::Packet acc_pkt;
                      acc_pkt.payload = protocol::extract_bytes(b);
                      acc_pkt.handles.push_back(region.duplicate_handle());
                      drop_shms[pd->transfer_id()] = std::move(region);
                      drop_targets[pd->transfer_id()] = tgt_id;
                      wm_thread.post_client_packet(std::move(acc_pkt));
                    }
                  }
                } else if (env->payload_type() ==
                           protocol::ServerMessage::TransferFinished) {
                  if (const auto *tf = env->payload_as_TransferFinished()) {
                    if (auto it = drop_shms.find(tf->transfer_id());
                        it != drop_shms.end()) {
                      const std::string tgt = drop_targets[tf->transfer_id()];
                      const std::string label =
                          (tgt == "transformer-drop")
                              ? ("exported_" + std::to_string(tf->transfer_id()) +
                                 ".pdf")
                              : ("object_" + std::to_string(tf->transfer_id()) +
                                 ".md");
                      session.shelf_items.push_back(label);
                      session.status_text = "Flow received: " + label;
                      drop_shms.erase(it);
                      drop_targets.erase(tf->transfer_id());
                      refresh_shell_locked();
                    }
                  }
                }
              }
              continue;
            }

            if (rp.destination_client != 0) {
              // Direct reply (Welcome / ErrorEvent / Pong) to one connection.
              if (auto cit = clients.find(rp.destination_client);
                  cit != clients.end()) {
                (void)cit->second->channel->send(std::move(rp.packet));
              }
            } else if (rp.destination_surface != 0) {
              if (auto oit = surface_owner.find(rp.destination_surface);
                  oit != surface_owner.end()) {
                if (auto cit = clients.find(oit->second);
                    cit != clients.end()) {
                  (void)cit->second->channel->send(std::move(rp.packet));
                }
              }
            } else {
              // Check internal WM shell hooks (maximize merge & morph-to-widget)
              bool consumed_by_shell = false;
              if (const auto *env =
                      protocol::decode_server_envelope(rp.packet.payload);
                  env && env->payload_type() == protocol::ServerMessage::UiEvent) {
                if (const auto *ui = env->payload_as_UiEvent();
                    ui && ui->target_id()) {
                  const std::string tid = ui->target_id()->str();
                  if (tid.starts_with("wm-maximize:")) {
                    consumed_by_shell = true;
                    const auto sid = static_cast<raster::SurfaceId>(
                        std::stoull(tid.substr(12)));
                    if (session.maximized_surface == sid) {
                      session.maximized_surface = 0;
                      if (session.cfg.auto_collapse_widgets_on_max) {
                        session.rail_collapsed =
                            session.rail_collapsed_before_max;
                      }
                      const auto wa = compute_workarea(session);
                      wm_thread.post_command(
                          [sid, wa](raster::RasterEngine &eng,
                                    wm::WindowManager &wm) {
                            wm.set_workarea(wa);
                            eng.scene().set_window_decoration(
                                sid, protocol::DecorationMode::Themed);
                          });
                    } else {
                      if (session.maximized_surface == 0 &&
                          session.cfg.auto_collapse_widgets_on_max) {
                        session.rail_collapsed_before_max =
                            session.rail_collapsed;
                        session.rail_collapsed = true;
                      }
                      session.maximized_surface = sid;
                      const auto wa = compute_workarea(session);
                      const bool merge_hdr = session.cfg.merge_maximized_header;
                      wm_thread.post_command(
                          [sid, wa, merge_hdr](raster::RasterEngine &eng,
                                               wm::WindowManager &wm) {
                            wm.set_workarea(wa);
                            if (merge_hdr) {
                              eng.scene().set_window_decoration(
                                  sid, protocol::DecorationMode::Custom);
                            }
                            eng.scene().set_window_geometry(sid, wa);
                          });
                    }
                    refresh_shell_locked();
                  } else if (tid.starts_with("wm-morph:")) {
                    consumed_by_shell = true;
                    const auto sid = static_cast<raster::SurfaceId>(
                        std::stoull(tid.substr(9)));
                    const std::string title =
                        surface_titles.contains(sid)
                            ? surface_titles[sid]
                            : ("Surface #" + std::to_string(sid));
                    bool exists = false;
                    for (const auto &mw : session.morphed_widgets) {
                      if (mw.first == sid) {
                        exists = true;
                        break;
                      }
                    }
                    if (!exists) {
                      session.morphed_widgets.emplace_back(sid, title);
                    }
                    session.rail_collapsed = false;
                    wm_thread.post_command(
                        [sid](raster::RasterEngine &eng, wm::WindowManager &) {
                          if (auto *w = eng.scene().find_window(sid)) {
                            w->visible = false;
                            w->interactive = false;
                          }
                          (void)eng.notify_presentation_mode(
                              sid, protocol::SurfacePresentationMode::Widget);
                        });
                    session.status_text =
                        "Morphed " + title + " into live ┐-panel widget";
                    refresh_shell_locked();
                  }
                }
              }
              if (!consumed_by_shell) {
                for (auto &[cid, sess] : clients) {
                  ipc::Packet copy;
                  copy.payload = rp.packet.payload;
                  (void)sess->channel->send(std::move(copy));
                }
              }
            }
          }
        }
      }
    });
  }
#endif

  if (!open_project_path.empty()) {
    std::lock_guard lock(state_mutex);
    open_project_locked(resolve_project_path(open_project_path));
  }

  // 6) Main Presentation Loop (zero demo pixel stream!)
  input::InputQueue host_input(static_cast<float>(session.viewport_w),
                               static_cast<float>(session.viewport_h));
  auto last_time = std::chrono::steady_clock::now();
  int frames = 0;

  while (true) {
    if (display_backend && display_backend->should_close()) {
      break;
    }
    if (max_frames >= 0 && frames >= max_frames) {
      break;
    }

    const auto now = std::chrono::steady_clock::now();
    const float dt = std::chrono::duration<float>(now - last_time).count();
    last_time = now;

    if (display_backend) {
      display_backend->poll_events(host_input);
      // Dynamically track host Wayland window resize!
      const std::uint32_t bw = display_backend->width();
      const std::uint32_t bh = display_backend->height();
      if (bw > 0 && bh > 0 &&
          (bw != session.viewport_w || bh != session.viewport_h)) {
        std::lock_guard lock(state_mutex);
        session.viewport_w = bw;
        session.viewport_h = bh;
        host_input.set_screen_bounds(static_cast<float>(bw),
                                     static_cast<float>(bh));
        const auto wa = compute_workarea(session);
        wm_thread.post_command(
            [bw, bh, wa](raster::RasterEngine &eng, wm::WindowManager &wm) {
              wm.set_workarea(wa);
              eng.scene().set_window_geometry(
                  kDesktopSurfaceId,
                  raster::RectF{0.0f, 0.0f, static_cast<float>(bw),
                                static_cast<float>(bh)});
            });
        refresh_shell_locked();
      }
    }
    if (libinput_src.is_open()) {
      host_input.ingest(libinput_src);
    }
    for (auto &ev : host_input.drain()) {
      wm_thread.post_input(std::move(ev));
    }

    const float tick_dt = std::max(1.0f / 240.0f, std::min(dt, 0.05f));
    // pump_project_save: feed snapshot replies to the collector, write the
    // `.giraffa-project` once every native app answered or on timeout.
    wm_thread.post_command(
        [&, tick_dt](raster::RasterEngine &eng, wm::WindowManager &) {
          auto replies = eng.take_submitted_snapshots();
          if (!project_collector.active()) {
            return;
          }
          for (const auto &r : replies) {
            (void)project_collector.offer(r);
          }
          if (!project_collector.tick(tick_dt)) {
            return;
          }
          eng.cancel_state_snapshot(project_collector.snapshot_id());
          const auto snap = project_collector.finish();
          const auto target = std::exchange(project_save_target, std::nullopt);
          if (!target) {
            return;
          }
          const bool ok = snap.save_to_vfs(*host_vfs, target->full_path);
          std::lock_guard lock(save_results_mutex);
          save_results.emplace_back(ok, target->file_name);
        });
    wm_thread.post_tick(tick_dt);
    wm_thread.wait_idle();
    if (app_launcher) {
      (void)app_launcher->reap_exited();
    }

    {
      std::vector<std::pair<bool, std::string>> done;
      {
        std::lock_guard lock(save_results_mutex);
        done.swap(save_results);
      }
      if (!done.empty()) {
        std::lock_guard lock(state_mutex);
        for (const auto &[ok, fname] : done) {
          if (ok) {
            if (std::find(session.shelf_items.begin(),
                          session.shelf_items.end(),
                          fname) == session.shelf_items.end()) {
              session.shelf_items.push_back(fname);
            }
            session.status_text = "Saved snapshot: " + fname;
          } else {
            session.status_text = "Failed to save " + fname;
          }
        }
        refresh_shell_locked();
      }
    }

    if (auto frame = wm_thread.latest_frame(); frame && frame->display_list) {
      if (display_backend) {
        display_backend->set_cursor(frame->cursor);
        display_backend->present_display_list(*frame->display_list);
      }
    }

    ++frames;
    {
      std::lock_guard lock(state_mutex);
      session.frame_counter = static_cast<std::uint64_t>(frames);
    }
    if (headless) {
      std::this_thread::sleep_for(std::chrono::milliseconds(16));
    }
  }

  stop_ipc.store(true);
  if (ipc_thread.joinable()) {
    ipc_thread.join();
  }
#if defined(GIRAFFA_HAS_POSIX_IPC)
  if (ipc_server) {
    ipc_server->close();
  }
#endif
  wm_thread.stop();
  if (display_backend) {
    display_backend->shutdown();
  }
  return 0;
}
