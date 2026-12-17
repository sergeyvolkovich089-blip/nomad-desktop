#include <giraffa/config/session_config.hxx>

#include <algorithm>

namespace giraffa::config {

namespace {

AppHeaderColors parse_app_colors(const ConfigDocument &doc,
                                 std::string_view sec,
                                 const AppHeaderColors &fallback) {
  AppHeaderColors c = fallback;
  c.primary_bg = doc.get_string_or(sec, "primary_bg", c.primary_bg);
  c.primary_fg = doc.get_string_or(sec, "primary_fg", c.primary_fg);
  c.slash_bg = doc.get_string_or(sec, "slash_bg", c.slash_bg);
  c.secondary_bg = doc.get_string_or(sec, "secondary_bg", c.secondary_bg);
  c.secondary_fg = doc.get_string_or(sec, "secondary_fg", c.secondary_fg);
  return c;
}

} // namespace

const AppHeaderColors &
ThemeTokens::colors_for_app(std::string_view app_id) const noexcept {
  if (!app_id.empty()) {
    if (auto it = app_colors.find(std::string(app_id)); it != app_colors.end()) {
      return it->second;
    }
  }
  return default_app_colors;
}

ThemeTokens ThemeTokens::from_document(const ConfigDocument &doc) {
  ThemeTokens t;
  t.name = doc.get_string_or("theme", "name", "");
  t.shell_bg = doc.get_string_or("colors", "shell_bg", "");
  t.canvas_bg = doc.get_string_or("colors", "canvas_bg", "");
  t.card_bg = doc.get_string_or("colors", "card_bg", "");
  t.surface_low_bg = doc.get_string_or("colors", "surface_low_bg", t.card_bg);
  t.fg = doc.get_string_or("colors", "fg", "");
  t.muted_fg = doc.get_string_or("colors", "muted_fg", "");
  t.border = doc.get_string_or("colors", "border", "");
  t.accent = doc.get_string_or("colors", "accent", "");
  t.btn_maximize_bg = doc.get_string_or("colors", "btn_maximize_bg", "");
  t.btn_maximize_fg = doc.get_string_or("colors", "btn_maximize_fg", "");
  t.btn_close_bg = doc.get_string_or("colors", "btn_close_bg", "");
  t.btn_close_fg = doc.get_string_or("colors", "btn_close_fg", "");
  t.inner_corner_radius = static_cast<std::uint32_t>(std::clamp<std::int64_t>(
      doc.get_int_or("metrics", "inner_corner_radius", 24), 0, 48));
  t.default_header_height = static_cast<std::uint32_t>(std::clamp<std::int64_t>(
      doc.get_int_or("metrics", "header_height", 30), 22, 56));

  t.default_app_colors = parse_app_colors(doc, "app.default", {});
  for (const auto &sec : doc.sections()) {
    if (sec.starts_with("app.") && sec != "app.default" && sec.size() > 4) {
      const std::string app_id = sec.substr(4);
      t.app_colors[app_id] = parse_app_colors(doc, sec, t.default_app_colors);
    }
  }
  return t;
}

bool ThemeTokens::load_file(std::string_view path, ThemeTokens &out) {
  ConfigDocument doc;
  if (!doc.load_file(path)) {
    return false;
  }
  out = from_document(doc);
  return !out.shell_bg.empty() && !out.card_bg.empty();
}

SessionConfig SessionConfig::from_document(const ConfigDocument &doc) {
  SessionConfig cfg;

  cfg.themes_dir = doc.get_string_or("paths", "themes_dir", "");
  cfg.font_path = doc.get_string_or("paths", "font_path", "");
  cfg.trash_vault_dir = doc.get_string_or("paths", "trash_vault_dir", "");
  cfg.launch_memory_path = doc.get_string_or("paths", "launch_memory_path", "");
  cfg.projects_dir = doc.get_string_or("paths", "projects_dir", "");
  cfg.apps_dir = doc.get_string_or("paths", "apps_dir", "");

  cfg.theme = doc.get_string_or("session", "theme", "");
  cfg.locale = doc.get_string_or("session", "locale", "en-US");
  cfg.live_desktop_memory =
      doc.get_bool_or("session", "live_desktop_memory", true);

  // Load ordered board definitions (`[board.<id>]`)
  for (const auto &sec : doc.sections()) {
    if (sec.starts_with("board.") && sec.size() > 6) {
      BoardConfig b;
      b.id = sec.substr(6);
      b.name = doc.get_string_or(sec, "name", b.id);
      b.locked = doc.get_bool_or(sec, "locked", false);
      b.accent_color = doc.get_string_or(sec, "accent", "");
      b.services = doc.get_string_list(sec, "services");
      cfg.boards.push_back(std::move(b));
    }
  }

  cfg.panel_top_height = static_cast<std::uint32_t>(std::clamp<std::int64_t>(
      doc.get_int_or("panel", "top_height", 34), 26, 64));
  cfg.panel_right_width = static_cast<std::uint32_t>(std::clamp<std::int64_t>(
      doc.get_int_or("panel", "right_width", 236), 140, 420));
  cfg.panel_right_collapsed_width =
      static_cast<std::uint32_t>(std::clamp<std::int64_t>(
          doc.get_int_or("panel", "right_collapsed_width", 32), 16, 72));
  cfg.panel_inner_corner_radius =
      static_cast<std::uint32_t>(std::clamp<std::int64_t>(
          doc.get_int_or("panel", "inner_corner_radius", 24), 0, 48));
  cfg.panel_right_collapsed =
      doc.get_bool_or("panel", "right_collapsed", false);
  cfg.merge_maximized_header =
      doc.get_bool_or("panel", "merge_maximized_header", true);
  cfg.auto_collapse_widgets_on_max =
      doc.get_bool_or("panel", "auto_collapse_widgets_on_max", true);
  cfg.panel_widgets = doc.get_string_list("panel", "widgets");

  cfg.window_header_height =
      static_cast<std::uint32_t>(std::clamp<std::int64_t>(
          doc.get_int_or("window.chrome", "header_height", 30), 22, 56));
  cfg.focus_accent_active_only =
      doc.get_bool_or("window.chrome", "focus_accent_active_only", true);

  cfg.trash_policy = doc.get_string_or("fs.trash", "policy", "suffix");
  cfg.shredder_hold_ms = static_cast<std::uint32_t>(std::clamp<std::int64_t>(
      doc.get_int_or("fs.trash", "shredder_hold_ms", 450), 0, 3000));
  cfg.shredder_passes = static_cast<std::uint32_t>(std::clamp<std::int64_t>(
      doc.get_int_or("fs.trash", "shredder_passes", 3), 1, 7));

  return cfg;
}

ConfigDocument SessionConfig::to_document() const {
  ConfigDocument doc;
  doc.set_string("paths", "themes_dir", themes_dir);
  doc.set_string("paths", "font_path", font_path);
  doc.set_string("paths", "trash_vault_dir", trash_vault_dir);
  doc.set_string("paths", "launch_memory_path", launch_memory_path);
  doc.set_string("paths", "projects_dir", projects_dir);
  if (!apps_dir.empty()) {
    doc.set_string("paths", "apps_dir", apps_dir);
  }

  doc.set_string("session", "theme", theme);
  doc.set_string("session", "locale", locale);
  doc.set_bool("session", "live_desktop_memory", live_desktop_memory);

  for (const auto &b : boards) {
    const std::string sec = "board." + b.id;
    doc.set_string(sec, "name", b.name);
    doc.set_bool(sec, "locked", b.locked);
    if (!b.accent_color.empty()) {
      doc.set_string(sec, "accent", b.accent_color);
    }
    if (!b.services.empty()) {
      doc.set_string_list(sec, "services", b.services);
    }
  }

  doc.set_int("panel", "top_height", panel_top_height);
  doc.set_int("panel", "right_width", panel_right_width);
  doc.set_int("panel", "right_collapsed_width", panel_right_collapsed_width);
  doc.set_int("panel", "inner_corner_radius", panel_inner_corner_radius);
  doc.set_bool("panel", "right_collapsed", panel_right_collapsed);
  doc.set_bool("panel", "merge_maximized_header", merge_maximized_header);
  doc.set_bool("panel", "auto_collapse_widgets_on_max",
               auto_collapse_widgets_on_max);
  doc.set_string_list("panel", "widgets", panel_widgets);

  doc.set_int("window.chrome", "header_height", window_header_height);
  doc.set_bool("window.chrome", "focus_accent_active_only",
               focus_accent_active_only);

  doc.set_string("fs.trash", "policy", trash_policy);
  doc.set_int("fs.trash", "shredder_hold_ms", shredder_hold_ms);
  doc.set_int("fs.trash", "shredder_passes", shredder_passes);
  return doc;
}

bool SessionConfig::load_file(std::string_view path, SessionConfig &out) {
  ConfigDocument doc;
  if (path.empty() || !doc.load_file(path)) {
    return false;
  }
  out = from_document(doc);
  return true;
}

bool SessionConfig::save(std::string_view path) const {
  return to_document().save_file(path);
}

} // namespace giraffa::config
