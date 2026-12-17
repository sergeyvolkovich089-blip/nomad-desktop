#pragma once

#include <giraffa/config/config_document.hxx>

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace giraffa::config {

/// Declarative board definition loaded from `session.conf` (`[board.<id>]`).
/// System boards set `locked = true` so users cannot delete OS service boards.
struct BoardConfig {
  std::string id;
  std::string name;
  bool locked = false;
  std::string accent_color;
  std::vector<std::string> services; // OS service ids when locked == true
};

/// Declarative per-app header color pair loaded from `theme.conf` or `session.conf`.
struct AppHeaderColors {
  std::string primary_bg;
  std::string primary_fg;
  std::string slash_bg;
  std::string secondary_bg;
  std::string secondary_fg;
};

/// Data-driven theme token pack loaded from `themes/<name>/theme.conf`.
struct ThemeTokens {
  std::string name;
  std::string shell_bg;
  std::string canvas_bg;
  std::string card_bg;
  std::string surface_low_bg;
  std::string fg;
  std::string muted_fg;
  std::string border;
  std::string accent;
  std::string btn_maximize_bg;
  std::string btn_maximize_fg;
  std::string btn_close_bg;
  std::string btn_close_fg;
  std::uint32_t inner_corner_radius = 24;
  std::uint32_t default_header_height = 30;

  AppHeaderColors default_app_colors;
  std::unordered_map<std::string, AppHeaderColors> app_colors;

  [[nodiscard]] const AppHeaderColors &
  colors_for_app(std::string_view app_id) const noexcept;

  [[nodiscard]] static ThemeTokens from_document(const ConfigDocument &doc);
  [[nodiscard]] static bool load_file(std::string_view path, ThemeTokens &out);
};

/// Fully data-driven GiraffaOS desktop session configuration (`session.conf`).
struct SessionConfig {
  // [paths]
  std::string themes_dir;
  std::string font_path;
  std::string trash_vault_dir;
  std::string launch_memory_path;
  std::string projects_dir;
  /// Trusted `.giraffa-app` manifest directory (empty = build/install default).
  std::string apps_dir;

  // [session]
  std::string theme;
  std::string locale;
  bool live_desktop_memory = true;
  std::vector<BoardConfig> boards;

  // [panel] — Monolithic mirrored-L (┐) panel
  std::uint32_t panel_top_height = 34;
  std::uint32_t panel_right_width = 236;
  std::uint32_t panel_right_collapsed_width = 32;
  std::uint32_t panel_inner_corner_radius = 24;
  bool panel_right_collapsed = false;
  bool merge_maximized_header = true;
  bool auto_collapse_widgets_on_max = true;
  std::vector<std::string> panel_widgets;

  // [window.chrome]
  std::uint32_t window_header_height = 30;
  bool focus_accent_active_only = true;

  // [fs.trash]
  std::string trash_policy; // suffix | xattr | vault
  std::uint32_t shredder_hold_ms = 450;
  std::uint32_t shredder_passes = 3;

  [[nodiscard]] static SessionConfig from_document(const ConfigDocument &doc);
  [[nodiscard]] ConfigDocument to_document() const;

  [[nodiscard]] static bool load_file(std::string_view path,
                                      SessionConfig &out);
  bool save(std::string_view path) const;
};

} // namespace giraffa::config
