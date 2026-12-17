#include <giraffa/wm/animation.hxx>
#include <giraffa/wm/layout.hxx>
#include <giraffa/wm/window_manager.hxx>
#include <giraffa/wm/wm_thread.hxx>

#include <cmath>
#include <cstdlib>
#include <iostream>
#include <vector>

namespace {

using namespace giraffa;

void require(bool cond, const char *expr, int line) {
  if (!cond) {
    std::cerr << "[FAIL] line " << line << ": " << expr << '\n';
    std::exit(1);
  }
}

#define CHECK(expr) require((expr), #expr, __LINE__)

void test_spring_physics_and_layouts() {
  std::cout << "1) Testing SpringFloat physics, Snap, Master-Stack & Overview layouts...\n";

  wm::SpringFloat s(0.0f);
  s.set_target(100.0f);
  for (int i = 0; i < 60; ++i) {
    (void)s.step(1.0f / 60.0f);
  }
  CHECK(s.settled());
  CHECK(std::abs(s.value - 100.0f) < 0.05f);

  const raster::RectF work{0, 0, 1280, 720};
  CHECK(wm::detect_snap_zone(5.0f, 360.0f, work) == wm::SnapZone::LeftHalf);
  CHECK(wm::detect_snap_zone(1275.0f, 360.0f, work) == wm::SnapZone::RightHalf);
  CHECK(wm::detect_snap_zone(640.0f, 5.0f, work) == wm::SnapZone::Maximize);
  CHECK(wm::detect_snap_zone(5.0f, 10.0f, work) == wm::SnapZone::TopLeft);

  const auto left_snap = wm::compute_snap_rect(wm::SnapZone::LeftHalf, work);
  CHECK(left_snap.width > 600.0f && left_snap.width < 640.0f);
  CHECK(left_snap.height > 690.0f);

  const auto tiled = wm::compute_master_stack_layout(3, work);
  CHECK(tiled.size() == 3);
  CHECK(tiled[0].width > tiled[1].width); // Master wider than stack
  CHECK(tiled[1].x > tiled[0].x + tiled[0].width);
  CHECK(tiled[2].y > tiled[1].y + tiled[1].height);

  const auto grid = wm::compute_overview_layout(4, work);
  CHECK(grid.size() == 4);
  CHECK(grid[1].x > grid[0].x);
  CHECK(grid[2].y > grid[0].y);

  std::cout << "   [PASS] Spring convergence & Snap/Tiling/Overview geometry\n";
}

void test_wm_animations_snap_workspaces_and_effects() {
  std::cout << "2) Testing WindowManager (open/close springs, Snap, Tiling, Overview, Drag Ghost & Portals)...\n";

  raster::CompositorScene scene;
  CHECK(scene.fonts().register_font_file("Roboto", 400, false,
                                         GIRAFFA_TEST_FONT_PATH));
  scene.fonts().set_default_family("Roboto");

  wm::WindowManager manager(scene, raster::RectF{0, 0, 1280, 720}, 4);

  // Desktop background surface
  auto desk = std::make_shared<raster::DocumentSurfaceContent>(
      scene.fonts(), &scene.shared_resources());
  desk->document().load_document(
      "<div id='folder' data-obj-type='giraffa/fs.dir' "
      "data-obj-ref='file:///home/sergey/Desktop' "
      "data-accepts='image/png'>Desktop</div>",
      "body{margin:0}#folder{width:160px;height:100px;margin:40px}");
  raster::WindowCreateParams dp;
  dp.id = 1;
  dp.role = protocol::SurfaceRole::Desktop;
  dp.decoration = protocol::DecorationMode::Custom;
  dp.geometry = raster::RectF{0, 0, 1280, 720};
  CHECK(scene.create_window(dp, desk) != nullptr);

  // Wayland Window 10 (Themed -> auto-receives default "wm-wl-snapshot" Live Widget!)
  auto wl_px = std::make_shared<raster::PixelSurfaceContent>(
      scene.allocate_pixel_image_id());
  std::vector<std::uint8_t> bgra(64 * 64 * 4, 0xAA);
  CHECK(wl_px->commit_pixels(64, 64, 64 * 4, protocol::PixelFormat::BGRA8888,
                             bgra));
  raster::WindowCreateParams wp;
  wp.id = 10;
  wp.origin = raster::ClientOrigin::Wayland;
  wp.role = protocol::SurfaceRole::Toplevel;
  wp.decoration = protocol::DecorationMode::Themed;
  wp.title = "Wayland Player";
  wp.geometry = raster::RectF{200, 120, 480, 320};
  auto *wl_win = scene.create_window(wp, wl_px);
  CHECK(wl_win != nullptr);
  manager.manage_window(10);

  // Verify default Wayland Live Widget was attached & open spring started!
  CHECK(wl_win->titlebar_widgets.size() == 1);
  CHECK(wl_win->titlebar_widgets[0].widget_id == "wm-wl-snapshot");
  CHECK(manager.visual_state(10)->opacity.value < 0.1f);
  CHECK(manager.visual_state(10)->scale.value < 0.96f);

  // Tick 1 second -> open animation settles to opacity=1, scale=1
  for (int i = 0; i < 60; ++i) {
    (void)manager.tick(1.0f / 60.0f);
  }
  CHECK(std::abs(manager.visual_state(10)->opacity.value - 1.0f) < 0.02f);
  CHECK(std::abs(manager.visual_state(10)->scale.value - 1.0f) < 0.01f);

  // Add second Mode 2 window
  auto app_doc = std::make_shared<raster::DocumentSurfaceContent>(
      scene.fonts(), &scene.shared_resources());
  app_doc->document().load_document("<h2>Notes</h2>");
  raster::WindowCreateParams ap;
  ap.id = 11;
  ap.role = protocol::SurfaceRole::Toplevel;
  ap.decoration = protocol::DecorationMode::Themed;
  ap.title = "Notes";
  ap.geometry = raster::RectF{500, 180, 420, 300};
  CHECK(scene.create_window(ap, app_doc) != nullptr);
  manager.manage_window(11);

  // (A) Magnetic Edge Snap: drag window 10 by empty titlebar to left screen edge!
  const float tb_x = wl_win->geometry.x + 260.0f;
  const float tb_y = wl_win->geometry.y + 18.0f;
  (void)manager.process_input(input::PointerButtonEvent{
      0, input::ButtonAction::Pressed, tb_x, tb_y, 0, 1});
  (void)manager.process_input(
      input::PointerMoveEvent{6.0f, 360.0f, 0, 2});
  CHECK(manager.active_snap_preview() == wm::SnapZone::LeftHalf);
  CHECK(manager.visual_state(10)->lifted);

  // Render while snap preview + lifted shadow are active
  raster::DisplayList snap_dl;
  manager.render_frame(snap_dl);
  CHECK(snap_dl.command_count() > 15);

  (void)manager.process_input(input::PointerButtonEvent{
      0, input::ButtonAction::Released, 6.0f, 360.0f, 0, 3});
  CHECK(manager.active_snap_preview() == wm::SnapZone::None);
  CHECK(wl_win->geometry.width > 600.0f && wl_win->geometry.width < 640.0f);
  CHECK(wl_win->geometry.height > 690.0f);

  // (B) Toggle Tiling Master-Stack (Super+T) & Overview (Super+O)
  (void)manager.process_input(input::KeyInputEvent{
      input::KeyCode::T, 0, 't', input::KeyAction::Pressed, input::ModSuper, 4});
  CHECK(manager.workspaces().active()->layout_mode ==
        wm::LayoutMode::TilingMasterStack);
  for (int i = 0; i < 60; ++i) {
    (void)manager.tick(1.0f / 60.0f);
  }
  CHECK(scene.find_window(11)->geometry.x >
        scene.find_window(10)->geometry.x + 600.0f);

  (void)manager.process_input(input::KeyInputEvent{
      input::KeyCode::O, 0, 'o', input::KeyAction::Pressed, input::ModSuper, 5});
  CHECK(manager.in_overview());
  (void)manager.process_input(input::KeyInputEvent{
      input::KeyCode::O, 0, 'o', input::KeyAction::Pressed, input::ModSuper, 6});
  CHECK(!manager.in_overview());

  // (C) Drag Wayland default "Snap" Live Widget -> Drag Ghost tilt + Edge-Portal Workspace Switch + Drop Pulse!
  CHECK(scene.begin_drag_from_titlebar_widget(10, "wm-wl-snapshot"));
  (void)manager.process_input(input::PointerMoveEvent{300.0f, 200.0f, 0, 7});
  (void)manager.process_input(input::PointerMoveEvent{350.0f, 200.0f, 0, 8});
  (void)manager.tick(1.0f / 60.0f);
  CHECK(manager.drag_ghost().active);
  CHECK(manager.drag_ghost().tilt_rad.target > 0.05f); // Tilts right with +vx!

  // Dwell at right edge for 0.4s -> Edge Portal automatically slides to Workspace 2!
  CHECK(manager.workspaces().active_id() == 0);
  (void)manager.process_input(input::PointerMoveEvent{1275.0f, 300.0f, 0, 9});
  for (int i = 0; i < 25; ++i) {
    (void)manager.tick(1.0f / 60.0f);
  }
  CHECK(manager.workspaces().active_id() == 1);

  // Drop onto Desktop folder (stationary across workspaces!) -> triggers Drop Confirmation Pulse!
  const auto drop_evs = manager.process_input(input::PointerButtonEvent{
      0, input::ButtonAction::Released, 90.0f, 80.0f, 0, 10});
  CHECK(manager.active_drop_pulse_count() == 1);

  raster::DisplayList pulse_dl;
  manager.render_frame(pulse_dl);
  CHECK(pulse_dl.command_count() > 5);

  // Switch back to workspace 0 via Super+1 and smoothly close window 11
  (void)manager.process_input(input::KeyInputEvent{
      input::KeyCode::Digit1, 0, '1', input::KeyAction::Pressed, input::ModSuper,
      11});
  CHECK(manager.workspaces().active_id() == 0);

  manager.request_close_window(11);
  CHECK(scene.find_window(11) != nullptr); // Still fading out!
  for (int i = 0; i < 80; ++i) {
    (void)manager.tick(1.0f / 60.0f);
  }
  CHECK(scene.find_window(11) == nullptr); // Destroyed cleanly once animation settled!

  std::cout << "   [PASS] Open/close springs, Edge Snap, Tiling, Overview, Drag Ghost, Edge Portal & Drop Pulse\n";
}

void test_window_manager_system_thread() {
  std::cout << "3) Testing WindowManagerThread running on dedicated system thread...\n";

  wm::WindowManagerThread wm_thread(raster::RectF{0, 0, 1280, 720});
  wm_thread.start();

  wm_thread.post_command([](raster::RasterEngine &engine, wm::WindowManager &wm) {
    CHECK(engine.fonts().register_font_file("Roboto", 400, false,
                                            GIRAFFA_TEST_FONT_PATH));
    engine.fonts().set_default_family("Roboto");

    auto doc = std::make_shared<raster::DocumentSurfaceContent>(
        engine.fonts(), &engine.shared_resources());
    doc->document().load_document("<h1>Hello from WM Thread</h1>");

    raster::WindowCreateParams p;
    p.id = 42;
    p.role = protocol::SurfaceRole::Toplevel;
    p.decoration = protocol::DecorationMode::Themed;
    p.title = "Threaded Window";
    p.geometry = raster::RectF{100, 100, 500, 320};
    CHECK(engine.scene().create_window(p, doc) != nullptr);
    wm.manage_window(42);
  });

  // Drive animations + pointer move asynchronously on the WM thread
  wm_thread.post_input(input::PointerMoveEvent{200.0f, 118.0f, 0, 100});
  for (int i = 0; i < 30; ++i) {
    wm_thread.post_tick(1.0f / 60.0f);
  }
  wm_thread.wait_idle();

  auto snap = wm_thread.latest_frame();
  CHECK(snap != nullptr);
  CHECK(snap->frame_id >= 1);
  CHECK(snap->display_list != nullptr && snap->display_list->command_count() > 10);

  wm_thread.stop();
  std::cout << "   [PASS] WindowManagerThread published frame #" << snap->frame_id
            << " (" << snap->display_list->command_count() << " draw commands)\n";
}

} // namespace

int main() {
  test_spring_physics_and_layouts();
  test_wm_animations_snap_workspaces_and_effects();
  test_window_manager_system_thread();
  std::cout << "All WindowManager tests passed.\n";
  return 0;
}
