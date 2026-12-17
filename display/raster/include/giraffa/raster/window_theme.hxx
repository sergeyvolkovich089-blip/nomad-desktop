#pragma once

#include <giraffa/config/theme_pack.hxx>
#include <giraffa/objects/presentations.hxx>
#include <giraffa/raster/canvas.hxx>
#include <giraffa/raster/document_surface.hxx>

#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace giraffa::raster {

/// Visual/WM state flags exposed as CSS classes on `#wm-window` in HTML+CSS themes.
struct WindowFrameState {
  std::string_view title;
  std::string_view app_id;
  bool focused = true;
  bool maximized = false;
  bool is_wayland_client = false;
};

/// Resolved geometry computed by laying out the full-window HTML+CSS theme.
/// Any ISurfaceContent (Wayland wl_surface, Giraffa Mode 1, or Mode 2) is clipped
/// and composited directly inside `client_viewport`.
struct ChromeLayout {
  RectF client_viewport;
  Radii client_radius;
};

enum class ChromeLayoutKind : std::uint8_t {
  TopBar = 0,  // horizontal titlebar above the client viewport
  SideBar = 1, // vertical titlebar on the left
};

/// Theme of the WM-drawn window frame (DecorationMode::Themed). The frame is
/// drawn natively (see WindowChrome); a theme only supplies tokens/metrics:
/// colors (per-app header pairs), titlebar height, corner radius and layout kind.
/// `app_tokens_css` is the only CSS left: tokens injected into Mode 2 app documents.
struct WindowTheme {
  std::uint32_t titlebar_height = 36;
  Radii client_clip_radius{0.0f, 0.0f, 10.0f, 10.0f};
  float frame_radius = 12.0f;
  float sidebar_width = 120.0f;
  ChromeLayoutKind layout = ChromeLayoutKind::TopBar;

  /// Colors / per-app header pairs (empty fields fall back to the dark palette).
  config::ThemeTokens tokens;
  /// Shared CSS custom properties / theme tokens injected into Mode 2 app documents.
  std::string app_tokens_css;

  [[nodiscard]] static WindowTheme default_theme();
  [[nodiscard]] static WindowTheme sidebar_theme();

  /// Builds a WindowTheme from an external `ThemePack` (`themes/<name>/theme.conf`).
  [[nodiscard]] static WindowTheme
  from_theme_pack(const config::ThemePack &pack,
                  std::uint32_t header_height_override = 0,
                  std::string_view app_id = {});
};

} // namespace giraffa::raster
