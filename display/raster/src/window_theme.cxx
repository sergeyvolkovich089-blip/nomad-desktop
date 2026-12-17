#include <giraffa/raster/window_theme.hxx>

#include <algorithm>
#include <sstream>

namespace giraffa::raster {

WindowTheme WindowTheme::default_theme() {
  WindowTheme t;
  t.titlebar_height = 36;
  t.client_clip_radius = Radii{0.0f, 0.0f, 10.0f, 10.0f};
  t.app_tokens_css = R"(
    :root {
      --giraffa-bg: #0f172a;
      --giraffa-surface: #1e293b;
      --giraffa-border: #334155;
      --giraffa-fg: #f8fafc;
      --giraffa-accent: #38bdf8;
      --giraffa-radius: 10px;
    }
    .obj-stale { opacity: 0.45; text-decoration: line-through; }
  )";
  return t;
}

WindowTheme WindowTheme::sidebar_theme() {
  WindowTheme t = default_theme();
  t.layout = ChromeLayoutKind::SideBar;
  t.titlebar_height = 0;
  t.sidebar_width = 120.0f;
  t.client_clip_radius = Radii{0.0f, 10.0f, 10.0f, 0.0f};
  return t;
}

WindowTheme WindowTheme::from_theme_pack(const config::ThemePack &pack,
                                         std::uint32_t header_height_override,
                                         std::string_view /*app_id*/) {
  WindowTheme t;
  t.titlebar_height = header_height_override > 0
                          ? header_height_override
                          : pack.tokens.default_header_height;
  t.client_clip_radius = Radii{0.0f, 0.0f, 14.0f, 14.0f};
  t.frame_radius = 14.0f;
  t.tokens = pack.tokens;

  std::ostringstream app_tok;
  app_tok << ":root {\n"
          << "  --giraffa-shell: " << pack.tokens.shell_bg << ";\n"
          << "  --giraffa-bg: " << pack.tokens.canvas_bg << ";\n"
          << "  --giraffa-surface: " << pack.tokens.card_bg << ";\n"
          << "  --giraffa-surface-low: " << pack.tokens.surface_low_bg << ";\n"
          << "  --giraffa-border: " << pack.tokens.border << ";\n"
          << "  --giraffa-fg: " << pack.tokens.fg << ";\n"
          << "  --giraffa-muted: " << pack.tokens.muted_fg << ";\n"
          << "  --giraffa-accent: " << pack.tokens.accent << ";\n"
          << "}\n"
          << ".obj-stale { opacity: 0.45; text-decoration: line-through; }\n";
  t.app_tokens_css = app_tok.str();
  return t;
}

} // namespace giraffa::raster
