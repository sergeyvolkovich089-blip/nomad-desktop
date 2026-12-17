#include <giraffa/config/session_config.hxx>
#include <giraffa/config/theme_pack.hxx>
#include <giraffa/display/connection.hxx>
#include <giraffa/display/surface.hxx>
#include <giraffa/objects/presentations.hxx>
#include <giraffa/vfs/launch_memory.hxx>
#include <giraffa/vfs/trash_policy.hxx>
#include <giraffa/vfs/vfs_backend.hxx>

#if defined(GIRAFFA_HAS_POSIX_IPC)
#include <giraffa/ipc/posix_transport.hxx>
#endif

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace giraffa;

std::filesystem::path resolve_project_path(std::string_view raw) {
  std::filesystem::path p(raw);
  if (p.is_absolute() || std::filesystem::exists(p)) {
    return p;
  }
  return std::filesystem::path(GIRAFFA_PROJECT_ROOT) / p;
}

std::string escape_html(std::string_view s) {
  std::string out;
  out.reserve(s.size() + 8);
  for (char c : s) {
    switch (c) {
    case '&': out += "&amp;"; break;
    case '<': out += "&lt;"; break;
    case '>': out += "&gt;"; break;
    case '"': out += "&quot;"; break;
    default:  out.push_back(c); break;
    }
  }
  return out;
}

std::string format_size(std::uint64_t bytes, vfs::EntryKind kind) {
  if (kind == vfs::EntryKind::Directory) {
    return "DIR";
  }
  if (bytes < 1024) {
    return std::to_string(bytes) + " B";
  }
  return std::to_string(bytes / 1024) + " KB";
}

std::string build_filer_css(const config::ThemeTokens &t) {
  std::ostringstream css;
  css << "* { box-sizing: border-box; }\n"
      << "body { margin: 0; padding: 0; background: " << t.card_bg
      << "; color: " << t.fg
      << "; font-family: Roboto, sans-serif; font-size: 12px; }\n"
      << ".filer-root { display: flex; flex-direction: column; width: 100%; "
         "height: 100%; }\n"
      << ".loc-bar { display: flex; flex-direction: row; align-items: center; "
         "justify-content: space-between; padding: 8px 12px; background: "
      << t.surface_low_bg << "; border-bottom: 1px solid " << t.border
      << "; }\n"
      << ".loc-path { font-weight: 700; color: " << t.fg << "; }\n"
      << ".loc-btn { padding: 3px 9px; border-radius: 10px; background: "
      << t.card_bg << "; border: 1px solid " << t.border << "; color: " << t.fg
      << "; font-size: 11px; }\n"
      << ".grid { display: flex; flex-direction: row; flex-wrap: wrap; "
         "align-content: flex-start; gap: 10px; padding: 12px; flex-grow: 1; "
         "}\n"
      << ".obj-card { display: flex; flex-direction: column; gap: 6px; width: "
         "156px; padding: 10px; border-radius: 12px; background: "
      << t.surface_low_bg << "; border: 1px solid " << t.border << "; }\n"
      << ".obj-card.selected { border-color: " << t.accent << "; }\n"
      << ".obj-head { display: flex; flex-direction: row; justify-content: "
         "space-between; font-size: 10px; color: "
      << t.muted_fg << "; }\n"
      << ".obj-badge { padding: 2px 6px; border-radius: 6px; background: "
      << t.accent << "; color: " << t.fg << "; font-weight: 700; }\n"
      << ".obj-name { font-size: 12px; font-weight: 700; color: " << t.fg
      << "; }\n"
      << ".obj-mime { font-size: 10px; color: " << t.muted_fg << "; }\n"
      << ".footer { display: flex; flex-direction: row; align-items: center; "
         "justify-content: space-between; padding: 8px 12px; background: "
      << t.surface_low_bg << "; border-top: 1px solid " << t.border << "; }\n"
      << ".tools { display: flex; flex-direction: row; gap: 8px; }\n"
      << ".tool-trash { padding: 5px 12px; border-radius: 12px; background: "
      << t.card_bg << "; border: 1px solid " << t.default_app_colors.primary_bg
      << "; color: " << t.fg << "; font-size: 11px; font-weight: 700; }\n"
      << ".tool-shred { padding: 5px 12px; border-radius: 12px; background: "
      << t.card_bg << "; border: 1px solid " << t.btn_close_bg
      << "; color: " << t.fg << "; font-size: 11px; font-weight: 700; }\n"
      << ".tool-restore { padding: 5px 10px; border-radius: 12px; background: "
      << t.btn_maximize_bg << "; color: " << t.btn_maximize_fg
      << "; font-size: 11px; font-weight: 700; }\n"
      << ".meta { font-size: 11px; color: " << t.muted_fg << "; }\n";
  return css.str();
}

std::string build_filer_html(const std::string &current_dir,
                             const std::vector<vfs::DirEntry> &visible_entries,
                             const std::vector<vfs::TrashedItem> &trashed_items,
                             const std::string &selected_path,
                             std::string_view policy_name,
                             std::string_view status_note) {
  std::ostringstream h;
  h << "<!DOCTYPE html><html><body><div class=\"filer-root\">"
    << "<div class=\"loc-bar\">"
    << "<span class=\"loc-path\">" << escape_html(current_dir) << "</span>"
    << "<div id=\"btn-up\" class=\"loc-btn\">Up</div>"
    << "</div>"
    << "<div class=\"grid\">";

  std::size_t idx = 0;
  for (const auto &e : visible_entries) {
    const bool sel = (e.full_path == selected_path);
    h << "<div id=\"entry-" << idx << "\" class=\"obj-card"
      << (sel ? " selected" : "") << "\" "
      << "data-obj-type=\"" << escape_html(e.mime_type) << "\" "
      << "data-obj-ref=\"file://" << escape_html(e.full_path) << "\" "
      << "data-obj-label=\"" << escape_html(e.name) << "\" "
      << "data-obj-offers=\"" << escape_html(e.mime_type) << ", text/plain\">"
      << "<div class=\"obj-head\">"
      << "<span class=\"obj-badge\">"
      << (e.kind == vfs::EntryKind::Directory ? "DIR" : "FILE") << "</span>"
      << "<span>" << format_size(e.size_bytes, e.kind) << "</span>"
      << "</div>"
      << "<div class=\"obj-name\">" << escape_html(e.name) << "</div>"
      << "<div class=\"obj-mime\">" << escape_html(e.mime_type) << "</div>"
      << "</div>";
    ++idx;
  }

  h << "</div>"
    << "<div class=\"footer\">"
    << "<div class=\"tools\">"
    << "<div id=\"btn-trash\" class=\"tool-trash\">Trash (" << policy_name
    << ": " << trashed_items.size() << ")</div>"
    << "<div id=\"btn-shred\" class=\"tool-shred\">Shred</div>";
  if (!trashed_items.empty()) {
    h << "<div id=\"btn-restore\" class=\"tool-restore\">Restore last</div>";
  }
  h << "</div>"
    << "<span class=\"meta\">"
    << (status_note.empty()
            ? (std::to_string(visible_entries.size()) + " objects")
            : escape_html(status_note))
    << "</span>"
    << "</div></div></body></html>";
  return h.str();
}

} // namespace

int main(int argc, char **argv) {
  std::string socket_path = "/tmp/giraffa-display.sock";
  std::string config_path = "config/session.conf";
  std::string root_dir = std::filesystem::current_path().string();
  bool run_once = false;

  if (const char *env_sock = std::getenv("GIRAFFA_DISPLAY");
      env_sock != nullptr && env_sock[0] != '\0') {
    socket_path = env_sock;
  }
  if (const char *env_cfg = std::getenv("GIRAFFA_CONFIG");
      env_cfg != nullptr && env_cfg[0] != '\0') {
    config_path = env_cfg;
  }

  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "--socket" && i + 1 < argc) {
      socket_path = argv[++i];
    } else if (arg == "--config" && i + 1 < argc) {
      config_path = argv[++i];
    } else if (arg == "--root" && i + 1 < argc) {
      root_dir = argv[++i];
    } else if (arg == "--once") {
      run_once = true;
    }
  }

#if !defined(GIRAFFA_HAS_POSIX_IPC)
  std::cerr << "[giraffa_filer] Built without POSIX IPC support.\n";
  return 1;
#else
  config::SessionConfig cfg;
  const auto resolved_cfg = resolve_project_path(config_path);
  if (!config::SessionConfig::load_file(resolved_cfg.string(), cfg)) {
    std::cerr << "[giraffa_filer] Failed to load config: " << resolved_cfg
              << "\n";
    return 1;
  }

  config::ThemePack theme_pack;
  const auto themes_dir = resolve_project_path(cfg.themes_dir);
  if (!config::ThemePack::load(themes_dir.string(), cfg.theme, theme_pack)) {
    std::cerr << "[giraffa_filer] Failed to load theme: " << cfg.theme << "\n";
    return 1;
  }

  auto vfs_backend = vfs::create_local_fs_vfs();
  const auto vault_dir = resolve_project_path(cfg.trash_vault_dir);
  auto trash_policy =
      vfs::make_trash_policy(cfg.trash_policy, *vfs_backend, vault_dir.string());

  vfs::LaunchMemoryStore launch_memory;
  const auto mem_path = resolve_project_path(cfg.launch_memory_path);
  (void)launch_memory.load(*vfs_backend, mem_path.string());
  launch_memory.record_launch("giraffa-filer", root_dir);
  launch_memory.update_tabs("giraffa-filer", {root_dir});
  (void)launch_memory.save(*vfs_backend, mem_path.string());

  auto channel = ipc::posix::connect_unix_socket(socket_path);
  if (!channel) {
    std::cerr << "[giraffa_filer] Failed to connect to compositor at "
              << socket_path << "\n";
    return 1;
  }

  auto shm = ipc::posix::create_posix_shm_allocator();
  display::Connection conn(std::move(channel), shm);
  auto welcome = conn.handshake("giraffa-filer");
  if (!welcome) {
    std::cerr << "[giraffa_filer] Handshake failed.\n";
    return 1;
  }

  display::SurfaceCreateDesc desc;
  desc.mode = protocol::SurfaceMode::Document;
  desc.role = protocol::SurfaceRole::Toplevel;
  desc.decoration = protocol::DecorationMode::Themed;
  desc.width = 560;
  desc.height = 420;
  desc.title = "Filer";
  desc.app_id = "giraffa-filer";
  // Opt into project restore (geometry + state); without snapshot callbacks
  // libdisplay answers Unsupported, so the WM saves layout only.
  desc.state_persistence = true;

  auto surf_opt = conn.create_surface(desc);
  if (!surf_opt) {
    std::cerr << "[giraffa_filer] create_surface failed.\n";
    return 1;
  }
  display::Surface surface = std::move(*surf_opt);
  (void)surface.set_geometry(protocol::Rect(60, 56, 560, 420));

  // Action icons inside the 30px titlebar (left primary segment!)
  std::vector<objects::LiveWidget> titlebar_actions;
  {
    objects::LiveWidget new_dir;
    new_dir.widget_id = "filer-new-dir";
    new_dir.slot = 0; // Left
    new_dir.label = "+Dir";
    titlebar_actions.push_back(std::move(new_dir));

    objects::LiveWidget refresh;
    refresh.widget_id = "filer-refresh";
    refresh.slot = 0;
    refresh.label = "Sync";
    titlebar_actions.push_back(std::move(refresh));
  }
  (void)surface.set_titlebar_widgets(titlebar_actions);

  std::string current_dir = std::filesystem::absolute(root_dir).string();
  std::string selected_path;
  std::string status_note;
  std::vector<vfs::DirEntry> visible_entries;
  std::vector<vfs::TrashedItem> trashed_items;
  std::uint64_t frame_token = 1;
  bool got_frame_done = false;
  bool running = true;

  const std::string filer_css = build_filer_css(theme_pack.tokens);

  auto reload_and_commit = [&]() {
    visible_entries.clear();
    for (auto &e : vfs_backend->list_dir(current_dir)) {
      if (!trash_policy->is_trashed(e.full_path)) {
        visible_entries.push_back(std::move(e));
      }
    }
    trashed_items = trash_policy->list_trashed(current_dir);
    const std::string html = build_filer_html(
        current_dir, visible_entries, trashed_items, selected_path,
        trash_policy->policy_name(), status_note);
    (void)surface.load_document(html, filer_css);
    (void)surface.commit(frame_token++);
  };

  display::EventCallbacks cb;
  cb.on_frame_done = [&](const display::FrameDoneInfo &fd) {
    if (fd.surface_id == surface.id()) {
      got_frame_done = true;
    }
  };
  cb.on_configure = [&](const display::ConfigureInfo &ci) {
    if (ci.surface_id == surface.id()) {
      (void)surface.ack_configure(ci.serial);
      (void)surface.commit(frame_token++);
    }
  };
  cb.on_surface_closed = [&](display::SurfaceId sid) {
    if (sid == surface.id()) {
      running = false;
    }
  };
  cb.on_titlebar_widget_activated =
      [&](const display::TitlebarWidgetActivatedInfo &ev) {
        if (ev.widget_id == "wm-close-tab") {
          const auto parent = std::filesystem::path(current_dir).parent_path();
          if (!parent.empty() && parent.string() != current_dir) {
            current_dir = parent.string();
            status_note = "Closed tab -> parent";
            reload_and_commit();
          } else {
            running = false;
          }
        } else if (ev.widget_id == "filer-refresh") {
          status_note = "Refreshed";
          reload_and_commit();
        } else if (ev.widget_id == "filer-new-dir") {
          const auto new_path =
              std::filesystem::path(current_dir) /
              ("Drawer_" + std::to_string(visible_entries.size() + 1));
          if (vfs_backend->mkdir_p(new_path.string())) {
            status_note = "Created " + new_path.filename().string();
            reload_and_commit();
          }
        }
      };
  cb.on_ui_event = [&](const display::UiEventInfo &ev) {
    if (ev.kind != protocol::UiEventKind::Click) {
      return;
    }
    if (ev.target_id == "btn-up") {
      const auto parent = std::filesystem::path(current_dir).parent_path();
      if (!parent.empty()) {
        current_dir = parent.string();
        selected_path.clear();
        status_note.clear();
        reload_and_commit();
      }
    } else if (ev.target_id.starts_with("entry-")) {
      const std::size_t idx =
          static_cast<std::size_t>(std::stoul(ev.target_id.substr(6)));
      if (idx < visible_entries.size()) {
        const auto &e = visible_entries[idx];
        if (e.kind == vfs::EntryKind::Directory &&
            selected_path == e.full_path) {
          current_dir = e.full_path;
          selected_path.clear();
        } else {
          selected_path = e.full_path;
          status_note = "Selected " + e.name;
        }
        reload_and_commit();
      }
    } else if (ev.target_id == "btn-trash" && !selected_path.empty()) {
      if (auto item = trash_policy->move_to_trash(selected_path)) {
        status_note = "Trashed " + item->display_name;
        selected_path.clear();
        reload_and_commit();
      }
    } else if (ev.target_id == "btn-shred" && !selected_path.empty()) {
      if (vfs_backend->shred_file(selected_path, cfg.shredder_passes)) {
        status_note = "Shredded permanently";
        selected_path.clear();
        reload_and_commit();
      }
    } else if (ev.target_id == "btn-restore" && !trashed_items.empty()) {
      if (trash_policy->restore(trashed_items.back())) {
        status_note = "Restored " + trashed_items.back().display_name;
        reload_and_commit();
      }
    }
  };
  conn.set_callbacks(std::move(cb));

  reload_and_commit();
  const auto start_tp = std::chrono::steady_clock::now();

  while (running && conn.is_open()) {
    const auto st = conn.poll_once(16);
    if (st == ipc::TransportStatus::Closed ||
        st == ipc::TransportStatus::Error) {
      break;
    }
    (void)conn.dispatch_pending();

    if (run_once) {
      if (got_frame_done) {
        std::cout << "[giraffa_filer] --once completed ("
                  << visible_entries.size() << " entries, policy="
                  << trash_policy->policy_name() << ").\n";
        break;
      }
      if (std::chrono::steady_clock::now() - start_tp >
          std::chrono::seconds(5)) {
        std::cerr << "[giraffa_filer] Timed out waiting for FrameDone.\n";
        return 2;
      }
    }
  }

  surface.destroy();
  conn.close();
  return 0;
#endif
}
