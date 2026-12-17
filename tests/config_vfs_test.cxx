#include <giraffa/config/session_config.hxx>
#include <giraffa/config/theme_pack.hxx>
#include <giraffa/input/events.hxx>
#include <giraffa/raster/document_surface.hxx>
#include <giraffa/raster/scene.hxx>
#include <giraffa/raster/surface_content.hxx>
#include <giraffa/raster/window_theme.hxx>
#include <giraffa/vfs/launch_memory.hxx>
#include <giraffa/vfs/trash_policy.hxx>
#include <giraffa/vfs/vfs_backend.hxx>
#include <giraffa/wm/window_manager.hxx>
#include <giraffa/wm/workspace.hxx>

#include <cassert>
#include <iostream>
#include <span>
#include <string>
#include <vector>

using namespace giraffa;

namespace {

std::vector<std::uint8_t> to_bytes(std::string_view s) {
  return std::vector<std::uint8_t>(s.begin(), s.end());
}

} // namespace

int main() {
  // 1) Load real external config/session.conf and themes/ packs (zero hardcodes!)
  std::cout << "1) Testing SessionConfig & ThemePack loading from disk...\n";
  config::SessionConfig cfg;
  const std::string cfg_path =
      std::string(GIRAFFA_PROJECT_ROOT) + "/config/session.conf";
  assert(config::SessionConfig::load_file(cfg_path, cfg));
  assert(cfg.theme == "material-dark");
  assert(cfg.window_header_height == 30);
  assert(cfg.panel_right_collapsed_width == 32);
  assert(cfg.panel_inner_corner_radius == 24);
  assert(cfg.boards.size() >= 2);
  assert(cfg.boards[0].locked == true); // System board is locked

  // Round-trip serialize -> parse
  const std::string serialized = cfg.to_document().serialize();
  config::ConfigDocument reparsed_doc;
  assert(reparsed_doc.parse(serialized));
  const auto cfg2 = config::SessionConfig::from_document(reparsed_doc);
  assert(cfg2.theme == cfg.theme);
  assert(cfg2.window_header_height == 30);
  assert(cfg2.boards.size() == cfg.boards.size());

  const std::string themes_dir =
      std::string(GIRAFFA_PROJECT_ROOT) + "/" + cfg.themes_dir;
  const auto themes = config::ThemePack::list_available_themes(themes_dir);
  assert(themes.size() >= 4);

  config::ThemePack pack;
  assert(config::ThemePack::load(themes_dir, "material-dark", pack));
  assert(pack.valid());
  const auto wt =
      raster::WindowTheme::from_theme_pack(pack, cfg.window_header_height);
  assert(wt.titlebar_height == 30);
  assert(wt.tokens.colors_for_app("giraffa-filer").primary_bg == "#EAD39C");
  assert(wt.tokens.btn_maximize_bg == "#7DC399");
  std::cout << "   [PASS] SessionConfig + 4 ThemePacks + 30px WindowTheme\n";

  // 2) Test predefined immutable OS boards protection in WorkspaceManager
  std::cout << "2) Testing immutable OS boards (SystemLocked) protection...\n";
  wm::WorkspaceManager wsm;
  wsm.configure_boards(cfg.boards);
  assert(wsm.is_locked(0));
  assert(!wsm.remove_board(0)); // Locked OS board MUST refuse deletion!
  const std::size_t before_cnt = wsm.count();
  const auto extra_id = wsm.add_board("temp", "Temp Lab");
  assert(wsm.count() == before_cnt + 1);
  assert(!wsm.is_locked(extra_id));
  assert(wsm.remove_board(extra_id));
  assert(wsm.count() == before_cnt);
  std::cout << "   [PASS] Locked OS boards cannot be deleted; user boards can\n";

  // 3) Test OS-agnostic VFS + Suffix, Xattr, Vault Trash policies + Shredder
  std::cout << "3) Testing IVfsBackend, ITrashPolicy (suffix/xattr/vault) & Shredder...\n";
  auto mem_vfs = vfs::create_in_memory_vfs();
  assert(mem_vfs->mkdir_p("/projects"));

  // 3a. SuffixTrashPolicy
  assert(mem_vfs->write_bytes("/projects/a.md", to_bytes("# Hello")));
  auto suffix_trash = vfs::make_trash_policy("suffix", *mem_vfs);
  auto t1 = suffix_trash->move_to_trash("/projects/a.md");
  assert(t1.has_value());
  assert(t1->storage_path == "/projects/a.md.trashed");
  assert(!mem_vfs->exists("/projects/a.md"));
  assert(suffix_trash->is_trashed("/projects/a.md.trashed"));
  assert(suffix_trash->list_trashed("/projects").size() == 1);
  assert(suffix_trash->restore(*t1));
  assert(mem_vfs->exists("/projects/a.md"));

  // 3b. XattrTrashPolicy
  assert(mem_vfs->write_bytes("/projects/b.md", to_bytes("# Xattr")));
  auto xattr_trash = vfs::make_trash_policy("xattr", *mem_vfs);
  auto t2 = xattr_trash->move_to_trash("/projects/b.md");
  assert(t2.has_value());
  assert(t2->policy_name == "xattr");
  assert(xattr_trash->is_trashed("/projects/b.md"));
  assert(xattr_trash->list_trashed("/projects").size() == 1);
  assert(xattr_trash->restore(*t2));
  assert(!xattr_trash->is_trashed("/projects/b.md"));

  // 3c. VaultTrashPolicy
  assert(mem_vfs->write_bytes("/projects/c.md", to_bytes("# Vault")));
  auto vault_trash = vfs::make_trash_policy("vault", *mem_vfs, "/vault");
  auto t3 = vault_trash->move_to_trash("/projects/c.md");
  assert(t3.has_value());
  assert(!mem_vfs->exists("/projects/c.md"));
  assert(vault_trash->list_trashed("/projects").size() == 1);
  assert(vault_trash->restore(*t3));
  assert(mem_vfs->exists("/projects/c.md"));

  // 3d. Shredder
  assert(mem_vfs->write_bytes("/projects/secret.key", to_bytes("TOPSECRET")));
  assert(mem_vfs->shred_file("/projects/secret.key", 3));
  assert(!mem_vfs->exists("/projects/secret.key"));
  std::cout << "   [PASS] Suffix, Xattr, Vault trash policies & 3-pass Shredder\n";

  // 4) Test LaunchMemoryStore & Native-only `.giraffa-project` ProjectSnapshot
  std::cout << "4) Testing LaunchMemoryStore & .giraffa-project (native-only)...\n";
  vfs::LaunchMemoryStore lms;
  lms.record_launch("giraffa-filer", "/projects");
  lms.record_launch("giraffa-filer", "/projects/giraffa");
  lms.record_launch("giraffa-notes", "/projects/a.md");
  assert(lms.save(*mem_vfs, "/state/launch_memory.conf"));

  vfs::LaunchMemoryStore lms2;
  assert(lms2.load(*mem_vfs, "/state/launch_memory.conf"));
  auto top = lms2.sorted_by_frequency();
  assert(top.size() == 2);
  assert(top[0].app_id == "giraffa-filer" && top[0].launch_count == 2);

  vfs::ProjectSnapshot snap;
  snap.project_name = "GiraffaOS";
  snap.theme_name = "material-dark";
  snap.board_object_uris = {"file:///projects/a.md"};

  vfs::NativeWindowSnapshot native_win;
  native_win.app_id = "giraffa-filer";
  native_win.title = "Filer";
  native_win.is_native = true;
  native_win.mode = vfs::SavedWindowMode::Widget;
  native_win.tabs = {"Projects:", "Display:"};
  native_win.state_schema = "giraffa.filer.v1";
  native_win.state_payload = "/projects";
  assert(snap.add_window(native_win));

  vfs::NativeWindowSnapshot wayland_win;
  wayland_win.app_id = "firefox";
  wayland_win.title = "Browser";
  wayland_win.is_native = false; // Wayland client -> MUST be skipped!
  assert(!snap.add_window(wayland_win));
  assert(snap.native_windows.size() == 1);

  assert(snap.save_to_vfs(*mem_vfs, "/projects/giraffa.giraffa-project"));
  auto loaded =
      vfs::ProjectSnapshot::load_from_vfs(*mem_vfs, "/projects/giraffa.giraffa-project");
  assert(loaded.has_value());
  assert(loaded->project_name == "GiraffaOS");
  assert(loaded->native_windows.size() == 1);
  assert(loaded->native_windows[0].mode == vfs::SavedWindowMode::Widget);
  assert(loaded->native_windows[0].state_payload == "/projects");
  std::cout << "   [PASS] LaunchMemoryStore & native-only .giraffa-project roundtrip\n";

  // 5) Test Block 1 interactive UX: 30px chrome buttons, app-handle MMB/RMB, morph & scroll
  std::cout << "5) Testing 30px chrome buttons, app-handle gestures, morph & DocumentSurface scroll...\n";
  raster::CompositorScene scene;
  scene.set_window_theme(wt);

  auto content = std::make_shared<raster::DocumentSurfaceContent>(
      scene.fonts(), &scene.shared_resources());
  auto &doc = content->document();
  doc.set_viewport(360, 120, 1.0f);
  std::string tall_html = "<!DOCTYPE html><html><body>";
  for (int i = 0; i < 20; ++i) {
    tall_html += "<div id=\"row-" + std::to_string(i) +
                 "\" style=\"height:30px;\" data-obj-type=\"giraffa/fs.file\" "
                 "data-obj-ref=\"file:///row" +
                 std::to_string(i) + "\">Row " + std::to_string(i) + "</div>";
  }
  tall_html += "</body></html>";
  doc.load_document(tall_html, "body { margin: 0; }");
  (void)doc.layout();
  assert(doc.content_height() > 200.0f);
  const auto snap_before = doc.ensure_presentation_snapshot();
  assert(!snap_before->entries.empty());
  const float row0_y_before = snap_before->entries[0].bounds.y;

  // Scroll down and verify scroll offset + shifted presentation bounds + DisplayList scrollbar
  assert(doc.on_scroll(0.0f, 20.0f, 50.0f, 50.0f));
  assert(doc.scroll_y() > 0.0f);
  const auto snap_after = doc.ensure_presentation_snapshot();
  assert(snap_after->entries[0].bounds.y < row0_y_before);
  const auto &scroll_dl = doc.ensure_display_list();
  assert(!scroll_dl.empty());
  raster::WindowCreateParams wp;
  wp.id = 42;
  wp.title = "Filer";
  wp.app_id = "giraffa-filer";
  wp.decoration = protocol::DecorationMode::Themed;
  wp.geometry = raster::RectF{100.0f, 60.0f, 400.0f, 240.0f};
  auto *win = scene.create_window(wp, content);
  assert(win != nullptr && win->chrome != nullptr);

  wm::WindowManager wm(scene, raster::RectF{0.0f, 34.0f, 960.0f, 686.0f});
  wm.manage_window(42);
  (void)wm.tick(0.016f);

  // 5a. RMB on #wm-app-handle -> CloseTab
  const auto handle_rc = win->chrome->element_rect("wm-app-handle");
  assert(!handle_rc.empty());
  const auto rmb_evs = wm.process_input(input::PointerButtonEvent{
      static_cast<std::uint32_t>(input::MouseButton::Right),
      input::ButtonAction::Pressed,
      win->geometry.x + handle_rc.x + handle_rc.width * 0.5f,
      win->geometry.y + handle_rc.y + handle_rc.height * 0.5f, 0, 1});
  bool got_close_tab = false;
  for (const auto &e : rmb_evs) {
    if (const auto *a = std::get_if<raster::SceneWindowAction>(&e);
        a && a->action == raster::WindowChromeAction::CloseTab) {
      got_close_tab = true;
    }
  }
  assert(got_close_tab);

  // 5b. LMB on #wm-btn-maximize -> ToggleMaximize + maximized=true
  const auto max_rc = win->chrome->element_rect("wm-btn-maximize");
  assert(!max_rc.empty());
  const auto max_evs = wm.process_input(input::PointerButtonEvent{
      static_cast<std::uint32_t>(input::MouseButton::Left),
      input::ButtonAction::Pressed,
      win->geometry.x + max_rc.x + max_rc.width * 0.5f,
      win->geometry.y + max_rc.y + max_rc.height * 0.5f, 0, 2});
  bool got_max = false;
  for (const auto &e : max_evs) {
    if (const auto *a = std::get_if<raster::SceneWindowAction>(&e);
        a && a->action == raster::WindowChromeAction::ToggleMaximize) {
      got_max = true;
    }
  }
  assert(got_max && win->maximized);

  // Unmaximize back to floating so we can drag-morph it to right ┐-panel
  const auto max_rc2 = win->chrome->element_rect("wm-btn-maximize");
  (void)wm.process_input(input::PointerButtonEvent{
      static_cast<std::uint32_t>(input::MouseButton::Left),
      input::ButtonAction::Pressed,
      win->geometry.x + max_rc2.x + max_rc2.width * 0.5f,
      win->geometry.y + max_rc2.y + max_rc2.height * 0.5f, 0, 3});
  assert(!win->maximized);

  // 5c. Drag window past workarea.right (> 960) onto ┐-panel -> MorphToWidget!
  const auto h2 = win->chrome->element_rect("wm-app-handle");
  const float sx = win->geometry.x + h2.x + h2.width * 0.5f;
  const float sy = win->geometry.y + h2.y + h2.height * 0.5f;
  (void)wm.process_input(input::PointerButtonEvent{
      static_cast<std::uint32_t>(input::MouseButton::Left),
      input::ButtonAction::Pressed, sx, sy, 0, 4});
  (void)wm.process_input(input::PointerMoveEvent{1020.0f, sy, 0, 5});
  const auto morph_evs = wm.process_input(input::PointerButtonEvent{
      static_cast<std::uint32_t>(input::MouseButton::Left),
      input::ButtonAction::Released, 1020.0f, sy, 0, 6});
  bool got_morph = false;
  for (const auto &e : morph_evs) {
    if (const auto *a = std::get_if<raster::SceneWindowAction>(&e);
        a && a->action == raster::WindowChromeAction::MorphToWidget) {
      got_morph = true;
    }
  }
  assert(got_morph);

  // 5d. MMB on #wm-app-handle -> Close
  const auto h3 = win->chrome->element_rect("wm-app-handle");
  const auto mmb_evs = wm.process_input(input::PointerButtonEvent{
      static_cast<std::uint32_t>(input::MouseButton::Middle),
      input::ButtonAction::Pressed,
      win->geometry.x + h3.x + h3.width * 0.5f,
      win->geometry.y + h3.y + h3.height * 0.5f, 0, 7});
  bool got_close = false;
  for (const auto &e : mmb_evs) {
    if (const auto *a = std::get_if<raster::SceneWindowAction>(&e);
        a && a->action == raster::WindowChromeAction::Close) {
      got_close = true;
    }
  }
  assert(got_close);
  std::cout << "   [PASS] Scroll+scrollbar, RMB tab-close, Maximize, Drag-morph & MMB close\n";

  std::cout << "All config, theme pack, locked board, VFS, trash & snapshot tests passed.\n";
  return 0;
}
