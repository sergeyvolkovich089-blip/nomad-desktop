#include <giraffa/raster/shell_surface.hxx>

#include <giraffa/input/events.hxx>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <map>
#include <optional>
#include <string>
#include <utility>

namespace giraffa::raster {

namespace {

constexpr ImageId kSharedImageBit = ImageId{1} << 63;

int hex_val(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

Color with_alpha(Color c, float a) {
  c.a = static_cast<std::uint8_t>(std::clamp(a, 0.0f, 1.0f) * 255.0f);
  return c;
}

Color mix(Color a, Color b, float t) {
  auto m = [t](std::uint8_t x, std::uint8_t y) {
    return static_cast<std::uint8_t>(std::clamp(x + (y - x) * t, 0.0f, 255.0f));
  };
  return Color{m(a.r, b.r), m(a.g, b.g), m(a.b, b.b), m(a.a, b.a)};
}

float color_luma(Color c) noexcept {
  return (0.299f * c.r + 0.587f * c.g + 0.114f * c.b) / 255.0f;
}

Color contrast_ink(Color bg) noexcept {
  return color_luma(bg) > 0.54f ? Color{0x18, 0x15, 0x0C, 255}
                                : Color{0xF6, 0xF8, 0xFB, 255};
}

Borders uniform_border(float w, Color c, Radii r) {
  Borders b;
  for (BorderEdge *e : {&b.top, &b.right, &b.bottom, &b.left}) {
    e->width = w;
    e->style = BorderStyle::Solid;
    e->color = c;
  }
  b.radius = r;
  return b;
}

int compute_slider_pct(const ShellHitInfo &h, float x, bool is_brightness) {
  if (h.rect.width <= 1.0f) return is_brightness ? 85 : 50;
  const float norm = std::clamp((x - h.rect.x) / h.rect.width, 0.0f, 1.0f);
  const int pct = static_cast<int>(std::lround(norm * 100.0f));
  return is_brightness ? std::clamp(pct, 15, 100) : std::clamp(pct, 0, 100);
}

} // namespace

Color parse_hex_color(std::string_view s, Color fallback) {
  if (s.empty() || s.front() != '#') return fallback;
  s.remove_prefix(1);
  int v[8];
  if (s.size() != 3 && s.size() != 6 && s.size() != 8) return fallback;
  for (std::size_t i = 0; i < s.size(); ++i) {
    v[i] = hex_val(s[i]);
    if (v[i] < 0) return fallback;
  }
  Color c;
  if (s.size() == 3) {
    c.r = static_cast<std::uint8_t>(v[0] * 17);
    c.g = static_cast<std::uint8_t>(v[1] * 17);
    c.b = static_cast<std::uint8_t>(v[2] * 17);
  } else {
    c.r = static_cast<std::uint8_t>(v[0] * 16 + v[1]);
    c.g = static_cast<std::uint8_t>(v[2] * 16 + v[3]);
    c.b = static_cast<std::uint8_t>(v[4] * 16 + v[5]);
    if (s.size() == 8) c.a = static_cast<std::uint8_t>(v[6] * 16 + v[7]);
  }
  return c;
}

ShellStyle ShellStyle::from_tokens(const config::ThemeTokens &t) {
  ShellStyle s;
  s.shell_bg = parse_hex_color(t.shell_bg, {0x12, 0x15, 0x1A, 255});
  s.canvas_bg = parse_hex_color(t.canvas_bg, {0x18, 0x1C, 0x23, 255});
  s.card_bg = parse_hex_color(t.card_bg, {0x1E, 0x23, 0x2C, 255});
  s.surface_low_bg = parse_hex_color(t.surface_low_bg, {0x15, 0x19, 0x20, 255});
  s.fg = parse_hex_color(t.fg, {0xEE, 0xF2, 0xF7, 255});
  s.muted_fg = parse_hex_color(t.muted_fg, {0xA6, 0xB3, 0xC6, 255});
  s.border = parse_hex_color(t.border, {0x30, 0x38, 0x46, 255});
  s.accent = parse_hex_color(t.accent, {0xEA, 0xD3, 0x9C, 255});
  s.min_bg = parse_hex_color(t.btn_minimize_bg, {0xFE, 0xBC, 0x2E, 255});
  s.min_fg = parse_hex_color(t.btn_minimize_fg, {0x5C, 0x3D, 0x00, 255});
  s.max_bg = parse_hex_color(t.btn_maximize_bg, {0x7D, 0xC3, 0x99, 255});
  s.max_fg = parse_hex_color(t.btn_maximize_fg, {0x13, 0x2B, 0x1D, 255});
  s.close_bg = parse_hex_color(t.btn_close_bg, {0xDC, 0x83, 0x83, 255});
  s.close_fg = parse_hex_color(t.btn_close_fg, {0xFF, 0xF8, 0xF8, 255});
  s.inner_radius = static_cast<float>(t.inner_corner_radius);
  s.header_height = static_cast<float>(t.default_header_height);
  s.aqua_buttons = (t.buttons_style == "aqua");
  s.glossy_chrome = t.glossy_chrome;
  return s;
}

// ---------------------------------------------------------------------------

struct ShellSurfaceContent::Painter {
  ICanvas2D &c;
  FontEngine &fonts;
  ResourceStore *resources;
  const ShellModel &m;
  const ShellStyle &st;
  std::vector<Hit> &hits;
  objects::PresentationSnapshot *snap;
  const std::string &hover;
  const std::string &pressed;
  std::map<int, FontId> font_cache;
  std::optional<std::pair<RectF, std::string>> active_tooltip;

  Color on_accent() const noexcept { return contrast_ink(st.accent); }
  Color ok_col() const noexcept { return Color{0x4A, 0xB8, 0x7E, 255}; }

  FontId font(float size, int weight = 400) {
    const int key = static_cast<int>(size * 10) * 1000 + weight;
    if (auto it = font_cache.find(key); it != font_cache.end()) return it->second;
    FontSpec spec;
    spec.family = fonts.default_family();
    spec.size_px = size;
    spec.weight = weight;
    const FontId id = fonts.resolve_font(spec);
    font_cache.emplace(key, id);
    return id;
  }

  float text_width(std::string_view t, float size, int weight = 400) {
    return fonts.measure_text(font(size, weight), t);
  }

  std::string fit(std::string_view t, float size, float max_w, int weight = 400) {
    if (max_w <= 4.0f) return {};
    if (text_width(t, size, weight) <= max_w) return std::string(t);
    std::string s(t);
    while (!s.empty()) {
      s.pop_back();
      while (!s.empty() && (static_cast<unsigned char>(s.back()) & 0xC0) == 0x80)
        s.pop_back();
      if (text_width(s + "\xE2\x80\xA6", size, weight) <= max_w)
        return s + "\xE2\x80\xA6";
    }
    return {};
  }

  void text(float x, float cy, std::string_view t, float size, Color col,
            int weight = 400, float max_w = 1e9f) {
    if (t.empty()) return;
    const FontId f = font(size, weight);
    const FontMetrics fm = fonts.get_metrics(f);
    TextDrawParams p;
    const FontId face = fonts.face_id(f);
    p.font_id = face != 0 ? face : f;
    p.font_size = size;
    p.color = col;
    p.text = fit(t, size, max_w, weight);
    if (p.text.empty()) return;
    p.bounds = RectF{x, cy - fm.height * 0.5f, text_width(p.text, size, weight),
                     fm.height};
    p.baseline_y = cy + (fm.ascent - fm.descent) * 0.5f;
    c.draw_text(p);
  }

  void text_centered(RectF r, std::string_view t, float size, Color col,
                     int weight = 400) {
    const std::string fitted = fit(t, size, std::max(0.0f, r.width - 4.0f), weight);
    const float w = text_width(fitted, size, weight);
    text(r.x + (r.width - w) * 0.5f, r.y + r.height * 0.5f, fitted, size, col, weight);
  }

  void add_hit(RectF r, std::string id, std::string aria_label = {},
               bool is_pressed_state = false, bool show_tooltip_on_hover = false) {
    if (show_tooltip_on_hover && !aria_label.empty() && hover == id) {
      active_tooltip = {r, aria_label};
    }
    hits.push_back(Hit{r, std::move(id), std::move(aria_label), is_pressed_state});
  }

  bool is_hover(const std::string &id) const { return hover == id; }
  bool is_down(const std::string &id) const { return pressed == id; }

  void line(float x0, float y0, float x1, float y1, float w, Color col) {
    const float dx = x1 - x0, dy = y1 - y0;
    const float len = std::sqrt(dx * dx + dy * dy);
    if (len < 0.01f) return;
    const float cs = dx / len, sn = dy / len;
    c.save();
    c.concat_transform(Transform2D{cs, sn, -sn, cs, x0, y0});
    c.fill_rect(RectF{-w * 0.5f, -w * 0.5f, len + w, w},
                Radii{w * .5f, w * .5f, w * .5f, w * .5f}, col);
    c.restore();
  }

  // ---- Vector Icon Library ------------------------------------------------

  void icon_close(RectF r, Color col) {
    const float cx = r.x + r.width * 0.5f, cy = r.y + r.height * 0.5f, d = 3.8f;
    line(cx - d, cy - d, cx + d, cy + d, 1.6f, col);
    line(cx - d, cy + d, cx + d, cy - d, 1.6f, col);
  }

  void icon_minimize(RectF r, Color col) {
    const float cx = r.x + r.width * 0.5f, cy = r.y + r.height * 0.5f + 2.0f, d = 4.2f;
    line(cx - d, cy, cx + d, cy, 1.8f, col);
  }

  void icon_maximize(RectF r, Color col) {
    const float cx = r.x + r.width * 0.5f, cy = r.y + r.height * 0.5f, d = 4.4f;
    line(cx - d, cy + d, cx + d, cy - d, 1.8f, col);
    line(cx + d, cy - d, cx + d - 4.0f, cy - d, 1.8f, col);
    line(cx + d, cy - d, cx + d, cy - d + 4.0f, 1.8f, col);
    line(cx - d, cy + d, cx - d + 4.0f, cy + d, 1.8f, col);
    line(cx - d, cy + d, cx - d, cy + d - 4.0f, 1.8f, col);
  }

  void icon_lock(float x, float cy, Color col) {
    c.fill_rect(RectF{x, cy - 1.0f, 9.0f, 7.0f}, Radii{1.5f, 1.5f, 1.5f, 1.5f}, col);
    Borders b;
    for (BorderEdge *e : {&b.top, &b.right, &b.left}) {
      e->width = 1.5f;
      e->style = BorderStyle::Solid;
      e->color = col;
    }
    b.radius = Radii{3.0f, 3.0f, 0, 0};
    c.draw_borders(RectF{x + 1.5f, cy - 6.0f, 6.0f, 6.0f}, b);
  }

  void icon_popout(RectF r, Color col) {
    const float cx = r.x + r.width * 0.5f, cy = r.y + r.height * 0.5f, d = 3.8f;
    line(cx + d, cy + d, cx - d, cy - d, 1.7f, col);
    line(cx - d, cy - d, cx - d + 4.5f, cy - d, 1.7f, col);
    line(cx - d, cy - d, cx - d, cy - d + 4.5f, 1.7f, col);
  }

  void icon_search(float cx, float cy, Color col) {
    c.draw_borders(RectF{cx - 5.0f, cy - 5.0f, 8.2f, 8.2f},
                   uniform_border(1.5f, col, Radii{4.1f, 4.1f, 4.1f, 4.1f}));
    line(cx + 2.2f, cy + 2.2f, cx + 5.2f, cy + 5.2f, 1.6f, col);
  }

  void icon_wifi(RectF r, Color col, bool enabled) {
    const float cx = r.x + r.width * 0.5f, cy = r.y + r.height * 0.5f + 2.5f;
    c.fill_rect(RectF{cx - 1.3f, cy - 1.3f, 2.6f, 2.6f}, Radii{1.3f, 1.3f, 1.3f, 1.3f}, col);
    line(cx - 3.6f, cy - 2.6f, cx, cy - 4.4f, 1.4f, col);
    line(cx, cy - 4.4f, cx + 3.6f, cy - 2.6f, 1.4f, col);
    line(cx - 5.8f, cy - 5.2f, cx, cy - 7.6f, 1.4f, col);
    line(cx, cy - 7.6f, cx + 5.8f, cy - 5.2f, 1.4f, col);
    if (!enabled) {
      line(cx - 5.5f, cy - 7.5f, cx + 5.5f, cy + 1.5f, 1.6f, st.close_bg);
    }
  }

  void icon_bluetooth(RectF r, Color col) {
    const float cx = r.x + r.width * 0.5f, cy = r.y + r.height * 0.5f;
    line(cx, cy - 5.5f, cx, cy + 5.5f, 1.4f, col);
    line(cx, cy - 5.5f, cx + 3.5f, cy - 2.5f, 1.3f, col);
    line(cx + 3.5f, cy - 2.5f, cx - 3.2f, cy + 2.8f, 1.3f, col);
    line(cx, cy + 5.5f, cx + 3.5f, cy + 2.5f, 1.3f, col);
    line(cx + 3.5f, cy + 2.5f, cx - 3.2f, cy - 2.8f, 1.3f, col);
  }

  void icon_moon(RectF r, Color col) {
    const float cx = r.x + r.width * 0.5f, cy = r.y + r.height * 0.5f;
    c.draw_borders(RectF{cx - 4.5f, cy - 4.5f, 9.0f, 9.0f},
                   uniform_border(1.5f, col, Radii{4.5f, 4.5f, 4.5f, 4.5f}));
    c.fill_rect(RectF{cx - 1.0f, cy - 5.0f, 5.5f, 5.5f}, Radii{2.8f, 2.8f, 2.8f, 2.8f},
                st.card_bg);
  }

  void icon_sun(RectF r, Color col) {
    const float cx = r.x + r.width * 0.5f, cy = r.y + r.height * 0.5f;
    c.draw_borders(RectF{cx - 3.2f, cy - 3.2f, 6.4f, 6.4f},
                   uniform_border(1.4f, col, Radii{3.2f, 3.2f, 3.2f, 3.2f}));
    line(cx, cy - 6.0f, cx, cy - 4.6f, 1.3f, col);
    line(cx, cy + 4.6f, cx, cy + 6.0f, 1.3f, col);
    line(cx - 6.0f, cy, cx - 4.6f, cy, 1.3f, col);
    line(cx + 4.6f, cy, cx + 6.0f, cy, 1.3f, col);
  }

  /// Three slider tracks with knobs (the Settings app).
  void icon_settings(RectF r, Color col) {
    const float cx = r.x + r.width * 0.5f, cy = r.y + r.height * 0.5f;
    const float knob[3] = {-2.5f, 2.5f, -0.5f};
    for (int i = 0; i < 3; ++i) {
      const float y = cy - 4.0f + 4.0f * static_cast<float>(i);
      line(cx - 5.5f, y, cx + 5.5f, y, 1.2f, col);
      c.fill_rect(RectF{cx + knob[i] - 1.7f, y - 1.7f, 3.4f, 3.4f},
                  Radii{1.7f, 1.7f, 1.7f, 1.7f}, col);
    }
  }

  void icon_volume(RectF r, Color col, int pct, bool muted) {
    const float cx = r.x + r.width * 0.5f, cy = r.y + r.height * 0.5f;
    c.fill_rect(RectF{cx - 5.5f, cy - 2.2f, 3.0f, 4.4f}, Radii{0.8f, 0, 0, 0.8f}, col);
    line(cx - 2.8f, cy - 2.2f, cx + 0.5f, cy - 4.8f, 1.5f, col);
    line(cx - 2.8f, cy + 2.2f, cx + 0.5f, cy + 4.8f, 1.5f, col);
    line(cx + 0.5f, cy - 4.8f, cx + 0.5f, cy + 4.8f, 1.5f, col);
    if (muted || pct == 0) {
      line(cx + 2.4f, cy - 2.4f, cx + 5.6f, cy + 2.4f, 1.4f, st.close_bg);
      line(cx + 2.4f, cy + 2.4f, cx + 5.6f, cy - 2.4f, 1.4f, st.close_bg);
    } else {
      line(cx + 2.8f, cy - 2.2f, cx + 3.6f, cy, 1.3f, col);
      line(cx + 3.6f, cy, cx + 2.8f, cy + 2.2f, 1.3f, col);
      if (pct >= 50) {
        line(cx + 4.8f, cy - 3.8f, cx + 5.8f, cy, 1.3f, col);
        line(cx + 5.8f, cy, cx + 4.8f, cy + 3.8f, 1.3f, col);
      }
    }
  }

  void icon_battery(float x, float cy, int pct, Color col) {
    const RectF body{x, cy - 4.5f, 15.0f, 9.0f};
    c.draw_borders(body, uniform_border(1.2f, col, Radii{2.0f, 2.0f, 2.0f, 2.0f}));
    c.fill_rect(RectF{x + 15.5f, cy - 2.0f, 1.8f, 4.0f}, Radii{0, 1, 1, 0}, col);
    const float fill_w = std::clamp(static_cast<float>(pct) / 100.0f, 0.08f, 1.0f) * 11.0f;
    const Color fill_c = pct <= 20 ? st.close_bg : (pct >= 80 ? ok_col() : col);
    c.fill_rect(RectF{x + 2.0f, cy - 2.5f, fill_w, 5.0f}, Radii{1, 1, 1, 1}, fill_c);
  }

  void icon_bell(RectF r, Color col, std::size_t unread, bool focus_mode) {
    const float cx = r.x + r.width * 0.5f, cy = r.y + r.height * 0.5f;
    Borders b;
    for (BorderEdge *e : {&b.top, &b.right, &b.left}) {
      e->width = 1.4f;
      e->style = BorderStyle::Solid;
      e->color = col;
    }
    b.radius = Radii{3.8f, 3.8f, 0, 0};
    c.draw_borders(RectF{cx - 3.8f, cy - 4.8f, 7.6f, 7.2f}, b);
    line(cx - 5.2f, cy + 2.4f, cx + 5.2f, cy + 2.4f, 1.4f, col);
    c.fill_rect(RectF{cx - 1.3f, cy + 3.6f, 2.6f, 1.8f}, Radii{1, 1, 1, 1}, col);
    if (unread > 0 && !focus_mode) {
      c.fill_rect(RectF{cx + 2.0f, cy - 5.8f, 5.5f, 5.5f},
                  Radii{2.8f, 2.8f, 2.8f, 2.8f}, st.accent);
    }
  }

  void icon_overview(RectF r, Color col) {
    const float cx = r.x + r.width * 0.5f, cy = r.y + r.height * 0.5f;
    c.draw_borders(RectF{cx - 5.5f, cy - 4.5f, 5.0f, 4.0f},
                   uniform_border(1.2f, col, Radii{1.2f, 1.2f, 1.2f, 1.2f}));
    c.draw_borders(RectF{cx + 0.8f, cy - 4.5f, 4.8f, 4.0f},
                   uniform_border(1.2f, col, Radii{1.2f, 1.2f, 1.2f, 1.2f}));
    c.draw_borders(RectF{cx - 5.5f, cy + 0.8f, 11.1f, 3.8f},
                   uniform_border(1.2f, col, Radii{1.2f, 1.2f, 1.2f, 1.2f}));
  }

  void icon_tiling(RectF r, Color col) {
    const float cx = r.x + r.width * 0.5f, cy = r.y + r.height * 0.5f;
    c.draw_borders(RectF{cx - 5.5f, cy - 4.5f, 5.2f, 9.0f},
                   uniform_border(1.2f, col, Radii{1.2f, 1.2f, 1.2f, 1.2f}));
    c.draw_borders(RectF{cx + 0.9f, cy - 4.5f, 4.6f, 4.0f},
                   uniform_border(1.2f, col, Radii{1.2f, 1.2f, 1.2f, 1.2f}));
    c.draw_borders(RectF{cx + 0.9f, cy + 0.5f, 4.6f, 4.0f},
                   uniform_border(1.2f, col, Radii{1.2f, 1.2f, 1.2f, 1.2f}));
  }

  void icon_sync(float cx, float cy, Color col) {
    c.draw_borders(RectF{cx - 4.2f, cy - 4.2f, 8.4f, 8.4f},
                   uniform_border(1.4f, col, Radii{4.2f, 4.2f, 4.2f, 4.2f}));
    line(cx + 1.8f, cy - 4.4f, cx + 4.4f, cy - 2.2f, 1.3f, col);
  }

  /// Icon by name for app-published items; unknown names draw the label's
  /// first letter, so every item still has a recognisable mark.
  void icon_named(RectF r, std::string_view name, std::string_view label,
                  Color col, bool active) {
    if (name == "wifi" || name == "network") icon_wifi(r, col, active);
    else if (name == "bluetooth") icon_bluetooth(r, col);
    else if (name == "moon" || name == "focus") icon_moon(r, col);
    else if (name == "sun" || name == "brightness") icon_sun(r, col);
    else if (name == "bell") icon_bell(r, col, 0, false);
    else if (name == "settings") icon_settings(r, col);
    else if (name == "sync" || name == "build") {
      icon_sync(r.x + r.width * 0.5f, r.y + r.height * 0.5f, col);
    } else if (name == "folder") icon_folder_mini(r, col);
    else if (name == "file") icon_file_mini(r, col);
    else {
      std::string letter = "?";
      if (!label.empty()) {
        // First UTF-8 sequence of the label.
        std::size_t n = 1;
        const auto b = static_cast<unsigned char>(label.front());
        if (b >= 0xF0U) n = 4;
        else if (b >= 0xE0U) n = 3;
        else if (b >= 0xC0U) n = 2;
        letter = std::string(label.substr(0, std::min(n, label.size())));
        if (letter.size() == 1) {
          letter[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(letter[0])));
        }
      }
      const float w = text_width(letter, 11.0f, 800);
      text(r.x + (r.width - w) * 0.5f, r.y + r.height * 0.5f, letter, 11.0f, col, 800);
    }
  }

  ImageId load_app_icon(const std::string &app_id, std::uint32_t px = 16,
                        bool active = true) {
    if (resources == nullptr || app_id.empty()) {
      return 0;
    }
    const std::string uri = "app://" + app_id + "/icon/" +
                            (active ? "active" : "idle") +
                            "?size=" + std::to_string(px);
    if (const ImageId img_id = resources->resolve_image(uri); img_id != 0) {
      if (const ImageBitmap *bmp = resources->acquire_bitmap(img_id, px, px);
          bmp != nullptr && bmp->valid()) {
        const ImageId cid = img_id | kSharedImageBit;
        c.upload_image(cid, *bmp);
        return cid;
      }
    }
    return 0;
  }

  void icon_apps_grid(float x, float cy, Color col) {
    const float sz = 4.5f;
    const float gap = 2.0f;
    const float y0 = cy - sz - gap * 0.5f;
    const Radii r{1.2f, 1.2f, 1.2f, 1.2f};
    c.fill_rect(RectF{x, y0, sz, sz}, r, col);
    c.fill_rect(RectF{x + sz + gap, y0, sz, sz}, r, col);
    c.fill_rect(RectF{x, y0 + sz + gap, sz, sz}, r, col);
    c.fill_rect(RectF{x + sz + gap, y0 + sz + gap, sz, sz}, r, col);
  }

  void icon_wallpaper(RectF r, Color col) {
    const float cx = r.x + r.width * 0.5f, cy = r.y + r.height * 0.5f;
    c.draw_borders(RectF{cx - 6.0f, cy - 4.5f, 12.0f, 9.0f},
                   uniform_border(1.2f, col, Radii{2.0f, 2.0f, 2.0f, 2.0f}));
    line(cx - 4.0f, cy + 2.5f, cx - 1.0f, cy - 1.0f, 1.3f, col);
    line(cx - 1.0f, cy - 1.0f, cx + 1.5f, cy + 1.5f, 1.3f, col);
    line(cx + 0.5f, cy + 0.5f, cx + 2.5f, cy - 1.2f, 1.3f, col);
    line(cx + 2.5f, cy - 1.2f, cx + 4.5f, cy + 2.5f, 1.3f, col);
  }

  void icon_chevron(RectF r, bool right, Color col) {
    const float cx = r.x + r.width * 0.5f, cy = r.y + r.height * 0.5f;
    const float s = right ? 1.0f : -1.0f;
    line(cx - 2.0f * s, cy - 4.0f, cx + 2.0f * s, cy, 1.8f, col);
    line(cx + 2.0f * s, cy, cx - 2.0f * s, cy + 4.0f, 1.8f, col);
  }

  void icon_folder_mini(RectF r, Color col) {
    const float cx = r.x + r.width * 0.5f, cy = r.y + r.height * 0.5f;
    c.fill_rect(RectF{cx - 6.0f, cy - 5.0f, 5.5f, 2.5f}, Radii{1.0f, 1.0f, 0, 0}, col);
    c.fill_rect(RectF{cx - 6.0f, cy - 3.0f, 12.0f, 8.0f}, Radii{1.5f, 1.5f, 1.5f, 1.5f}, col);
  }

  void icon_file_mini(RectF r, Color col) {
    const float cx = r.x + r.width * 0.5f, cy = r.y + r.height * 0.5f;
    c.draw_borders(RectF{cx - 4.5f, cy - 5.5f, 9.0f, 11.0f},
                   uniform_border(1.3f, col, Radii{1.2f, 1.2f, 1.2f, 1.2f}));
    line(cx - 2.5f, cy - 1.5f, cx + 2.5f, cy - 1.5f, 1.1f, col);
    line(cx - 2.5f, cy + 1.5f, cx + 1.5f, cy + 1.5f, 1.1f, col);
  }

  void icon_theme_swatch(RectF r, Color col, Color acc) {
    const float cx = r.x + r.width * 0.5f, cy = r.y + r.height * 0.5f;
    c.fill_rect(RectF{cx - 5.5f, cy - 3.5f, 7.0f, 7.0f}, Radii{3.5f, 3.5f, 3.5f, 3.5f}, acc);
    c.fill_rect(RectF{cx - 1.5f, cy - 3.5f, 7.0f, 7.0f}, Radii{3.5f, 3.5f, 3.5f, 3.5f}, st.card_bg);
    c.draw_borders(RectF{cx - 1.5f, cy - 3.5f, 7.0f, 7.0f},
                   uniform_border(1.2f, col, Radii{3.5f, 3.5f, 3.5f, 3.5f}));
  }

  void paint_gloss_overlay(RectF r, Radii rad, float strength = 1.0f) {
    if (!st.glossy_chrome || r.empty()) return;
    LinearGradient g;
    g.x0 = r.x; g.y0 = r.y; g.x1 = r.x; g.y1 = r.y + r.height;
    g.stops = {
        {0.00f, with_alpha(Color{255, 255, 255, 255}, 0.52f * strength)},
        {0.46f, with_alpha(Color{255, 255, 255, 255}, 0.18f * strength)},
        {0.50f, with_alpha(Color{0, 20, 50, 255}, 0.04f * strength)},
        {1.00f, with_alpha(Color{255, 255, 255, 255}, 0.12f * strength)},
    };
    c.fill_linear_gradient(r, rad, g);
  }

  void paint_aqua_gem(RectF r, Color base, bool is_pressed, bool hovered, bool active) {
    const float d = 11.5f;
    const float rad = d * 0.5f;
    const RectF gr{r.x + (r.width - d) * 0.5f, r.y + (r.height - d) * 0.5f, d, d};
    Color col = (active || hovered) ? base : Color{0xC4, 0xCB, 0xD4, 255};
    if (is_pressed) col = mix(col, Color{0, 0, 0, 255}, 0.22f);
    else if (hovered) col = mix(col, Color{255, 255, 255, 255}, 0.10f);
    LinearGradient g;
    g.x0 = gr.x; g.y0 = gr.y; g.x1 = gr.x; g.y1 = gr.y + gr.height;
    g.stops = {
        {0.00f, mix(col, Color{255, 255, 255, 255}, 0.35f)},
        {0.48f, col},
        {1.00f, mix(col, Color{255, 255, 255, 255}, 0.22f)},
    };
    c.fill_linear_gradient(gr, Radii{rad, rad, rad, rad}, g);
    c.draw_borders(gr, uniform_border(1.0f, mix(col, Color{0, 0, 0, 255}, 0.28f),
                                      Radii{rad, rad, rad, rad}));
    c.fill_rect(RectF{gr.x + 2.4f, gr.y + 1.4f, d - 4.8f, 3.4f},
                Radii{1.7f, 1.7f, 1.7f, 1.7f},
                with_alpha(Color{255, 255, 255, 255}, 0.68f));
  }

  /// Unified button/chip primitive with aria_label, pressed highlight, and hover tooltip.
  RectF chip(float x, float cy, float w, float h, const std::string &id,
             std::string_view label, Color bg, Color fg, bool bordered = true,
             int weight = 700, std::string aria_label = {},
             bool is_pressed_state = false, bool tooltip_on_hover = false) {
    RectF r{x, cy - h * 0.5f, w, h};
    Color fill = is_pressed_state ? mix(bg, st.accent, 0.20f) : bg;
    Color border_col = is_pressed_state ? with_alpha(st.accent, 0.80f) : st.border;
    if (!id.empty()) {
      if (is_down(id)) fill = mix(fill, st.fg, 0.16f);
      else if (is_hover(id)) fill = mix(fill, st.fg, 0.08f);
      add_hit(r, id, std::move(aria_label), is_pressed_state, tooltip_on_hover);
    }
    const Radii rad{5.0f, 5.0f, 5.0f, 5.0f};
    if (!fill.is_transparent()) c.fill_rect(r, rad, fill);
    if (bordered || is_pressed_state) {
      c.draw_borders(r, uniform_border(1.0f, border_col, rad));
    }
    if (!label.empty()) {
      text_centered(r, label, 11.0f, fg, weight);
    }
    return r;
  }

  void kbd_pill(float x, float cy, std::string_view label) {
    const float w = text_width(label, 9.5f, 700) + 10.0f;
    const RectF r{x, cy - 8.5f, w, 17.0f};
    const Radii rad{3.5f, 3.5f, 3.5f, 3.5f};
    c.fill_rect(r, rad, st.surface_low_bg);
    c.draw_borders(r, uniform_border(1.0f, st.border, rad));
    text_centered(r, label, 9.5f, st.muted_fg, 700);
  }

  void card_frame(RectF r, Color border_col) {
    const Radii rad{6.0f, 6.0f, 6.0f, 6.0f};
    c.draw_box_shadow(BoxShadow{r, rad, 0, 1, 5, 0, Color{0, 0, 0, 38}, false});
    c.fill_rect(r, rad, st.card_bg);
    c.draw_borders(r, uniform_border(1.0f, border_col, rad));
  }

  void paint_pending_tooltip(float W) {
    if (!active_tooltip.has_value()) return;
    const auto &[anchor, tip] = *active_tooltip;
    const float tw = text_width(tip, 10.5f, 700) + 14.0f;
    const float th = 21.0f;
    const float tx = std::clamp(anchor.x + (anchor.width - tw) * 0.5f, 6.0f,
                                std::max(6.0f, W - tw - 6.0f));
    const float ty = (anchor.y > 48.0f) ? (anchor.y - th - 5.0f)
                                        : (anchor.y + anchor.height + 5.0f);
    const RectF tr{tx, ty, tw, th};
    const Radii trad{4.0f, 4.0f, 4.0f, 4.0f};
    c.draw_box_shadow(BoxShadow{tr, trad, 0, 2, 8, 0, Color{0, 0, 0, 90}, false});
    c.fill_rect(tr, trad, st.shell_bg);
    c.draw_borders(tr, uniform_border(1.0f, st.border, trad));
    text_centered(tr, tip, 10.5f, st.fg, 700);
  }

  // ---- Top Bar ------------------------------------------------------------

  void top_bar(float W) {
    const float cy = m.top_height * 0.5f;
    paint_gloss_overlay(RectF{0.0f, 0.0f, W, m.top_height}, {}, 0.85f);

    // 1) Right-aligned System Tray & Side-Panel Arrow
    float rx = W - 10.0f;
    {
      const float w = 26.0f;
      rx -= w;
      const std::string lbl =
          m.rail_collapsed ? "Open side panel" : "Close side panel";
      const RectF r =
          chip(rx, cy, w, 24.0f, "btn-toggle-rail", "", st.card_bg, st.fg, true,
               700, lbl, !m.rail_collapsed, true);
      icon_chevron(r, !m.rail_collapsed, !m.rail_collapsed ? st.accent : st.fg);
      rx -= 8.0f;
    }

    // Clock with date
    {
      const auto now = std::chrono::system_clock::now();
      const std::time_t tt = std::chrono::system_clock::to_time_t(now);
      std::tm local_tm{};
      localtime_r(&tt, &local_tm);
      char date_buf[32], clock_buf[16];
      std::strftime(date_buf, sizeof(date_buf), "%a %d %b", &local_tm);
      std::snprintf(clock_buf, sizeof(clock_buf), "%02d:%02d",
                    local_tm.tm_hour, local_tm.tm_min);
      const float tw_time = text_width(clock_buf, 12.0f, 700);
      const float tw_date = text_width(date_buf, 11.0f, 600);
      const float pill_w = tw_date + tw_time + 22.0f;
      rx -= pill_w;
      const RectF cr{rx, cy - 12.0f, pill_w, 24.0f};
      c.fill_rect(cr, Radii{5, 5, 5, 5}, st.surface_low_bg);
      c.draw_borders(cr, uniform_border(1.0f, st.border, Radii{5, 5, 5, 5}));
      text(cr.x + 8.0f, cy, date_buf, 11.0f, st.muted_fg, 600);
      text(cr.x + 14.0f + tw_date, cy, clock_buf, 12.0f, st.fg, 700);
      rx -= 6.0f;
    }

    // System tray: notifications. Device status (battery, sound, network)
    // comes from providers publishing tray items, not from placeholders.
    {
      const std::size_t n_unread = m.notifications.size();
      const std::string bell_lbl =
          n_unread == 0 ? "Notifications: Empty"
                        : ("Notifications (" + std::to_string(n_unread) + ")");
      rx -= 26.0f;
      const RectF br = chip(rx, cy, 26.0f, 24.0f, "tray-notifications", "",
                            st.card_bg, st.fg, true, 700, bell_lbl,
                            n_unread > 0 && !m.quick.focus_mode, true);
      icon_bell(br, n_unread > 0 ? st.fg : st.muted_fg, n_unread,
                m.quick.focus_mode);
      rx -= 5.0f;
    }
    rx -= 2.0f;

    // App-published tray items (PublishShellItem), capped so they never
    // push the workspace header off the bar.
    {
      constexpr std::size_t kMaxTrayItems = 4;
      constexpr float kMaxValueW = 90.0f;
      std::size_t shown = 0;
      for (const auto &it : m.tray_items) {
        if (shown++ >= kMaxTrayItems) break;
        const std::string val = fit(it.value, 10.5f, kMaxValueW, 700);
        const float w = 26.0f + (val.empty() ? 0.0f : text_width(val, 10.5f, 700) + 6.0f);
        rx -= w;
        const std::string aria =
            it.value.empty() ? it.label : (it.label + ": " + it.value);
        const RectF r = chip(rx, cy, w, 24.0f, it.hit_id, "", st.card_bg, st.fg,
                             true, 700, aria, it.active, true);
        icon_named(RectF{r.x + 3.0f, r.y + 2.0f, 20.0f, 20.0f}, it.icon, it.label,
                   it.active ? st.accent : st.fg, it.active);
        if (!val.empty()) {
          text(r.x + 24.0f, cy, val, 10.5f, st.muted_fg, 700);
        }
        rx -= 5.0f;
      }
    }

    if (m.has_wallpaper_picker) {
      rx -= 25.0f;
      const RectF r =
          chip(rx, cy, 25.0f, 24.0f, "btn-cycle-wallpaper", "", st.card_bg,
               st.fg, true, 700, "Cycle wallpaper", !m.wallpaper_uri.empty(),
               true);
      icon_wallpaper(r, m.wallpaper_uri.empty() ? st.muted_fg : st.fg);
      rx -= 5.0f;
    }
    {
      rx -= 25.0f;
      const RectF r = chip(rx, cy, 25.0f, 24.0f, "btn-open-settings", "", st.card_bg,
                           st.fg, true, 700, "Settings", false, true);
      icon_settings(r, st.fg);
      rx -= 5.0f;
    }
    if (m.has_theme_picker) {
      rx -= 25.0f;
      const RectF r =
          chip(rx, cy, 25.0f, 24.0f, "btn-cycle-theme", "", st.card_bg, st.fg,
               true, 700, "Switch theme (" + m.theme_name + ")", false, true);
      icon_theme_swatch(r, st.muted_fg, st.accent);
      rx -= 7.0f;
    }

    // 2) Left-aligned Merged Header + Named Workspaces with Window Counters
    float x = 10.0f;
    if (m.merged.active && m.merged.align_left) {
      const float mh_w = merged_header(x, std::max(0.0f, rx - x - 12.0f), cy);
      if (mh_w > 0.0f) {
        x += mh_w + 8.0f;
        if (x + 12.0f < rx) {
          c.fill_rect(RectF{x, cy - 9.0f, 1.0f, 18.0f}, {}, st.border);
          x += 10.0f;
        }
      }
    }

    bool seen_locked = false, sep = false;
    for (const auto &b : m.boards) {
      if (b.locked) seen_locked = true;
      else if (seen_locked && !sep) {
        c.fill_rect(RectF{x + 3, cy - 8, 1, 16}, {}, st.border);
        x += 10.0f;
        sep = true;
      }
      const std::string display_label =
          b.editing ? (b.edit_text + "|") : b.name;
      const std::string cnt_str = std::to_string(b.window_count);
      const float cnt_w = b.editing ? 0.0f : (text_width(cnt_str, 9.5f, 700) + 10.0f);
      const float label_w = std::max(
          b.editing ? 48.0f : 16.0f, text_width(display_label, 11.5f, 700));
      const float dot_slot = b.locked ? 13.0f : 11.0f;
      const float w = label_w + 18.0f + dot_slot + (cnt_w > 0.0f ? cnt_w + 5.0f : 0.0f);
      if (x + w + 4.0f > rx) break;

      const RectF r{x, cy - 13.0f, w, 26.0f};
      const std::string id = "board-" + b.id;
      const Radii rad{5.0f, 5.0f, 5.0f, 5.0f};
      Color bg = b.active ? st.card_bg : Color{0, 0, 0, 0};
      if (b.editing) bg = mix(st.card_bg, b.accent, 0.16f);
      else if (!b.active && is_hover(id)) bg = with_alpha(st.card_bg, 0.68f);
      if (!bg.is_transparent()) c.fill_rect(r, rad, bg);
      if (b.editing) {
        c.draw_borders(r, uniform_border(1.2f, b.accent, rad));
      } else if (b.active || b.locked) {
        c.draw_borders(r, uniform_border(1.0f, b.active ? with_alpha(b.accent, 0.55f) : st.border, rad));
      }
      if (b.active && !b.editing) {
        c.fill_rect(RectF{r.x + 8.0f, r.y + r.height - 2.2f, r.width - 16.0f, 2.2f},
                    Radii{1.0f, 1.0f, 0.0f, 0.0f}, b.accent);
      }
      float tx = r.x + 9.0f;
      if (b.locked) {
        icon_lock(tx, cy, b.active ? st.fg : st.muted_fg);
        tx += 13.0f;
      } else {
        c.fill_rect(RectF{tx, cy - 3.0f, 6.0f, 6.0f}, Radii{3, 3, 3, 3},
                    b.active ? b.accent : with_alpha(b.accent, 0.72f));
        tx += 11.0f;
      }
      text(tx, cy, display_label, 11.5f, b.active ? st.fg : st.muted_fg, 700);
      tx += label_w + 5.0f;
      if (cnt_w > 0.0f) {
        const RectF cr{tx, cy - 7.5f, cnt_w, 15.0f};
        const Color cbg = (b.window_count > 0 && b.active)
                              ? with_alpha(b.accent, 0.22f)
                              : st.surface_low_bg;
        c.fill_rect(cr, Radii{7.5f, 7.5f, 7.5f, 7.5f}, cbg);
        text_centered(cr, cnt_str, 9.5f,
                      b.window_count > 0 ? st.fg : st.muted_fg, 700);
      }
      add_hit(r, id,
              b.name + " (" + cnt_str + (b.window_count == 1 ? " window)" : " windows)"),
              b.active);
      x += w + 5.0f;
    }

    if (x + 26.0f <= rx) {
      chip(x, cy, 24.0f, 24.0f, "btn-add-board", "+", st.card_bg, st.muted_fg,
           true, 700, "New workspace", false, true);
      x += 29.0f;
    }
    if (x + 26.0f <= rx) {
      const RectF or_r =
          chip(x, cy, 25.0f, 24.0f, "btn-overview", "", st.card_bg, st.fg, true,
               700, "Workspace Overview (Super+O)", m.overview_active, true);
      icon_overview(or_r, m.overview_active ? st.accent : st.muted_fg);
      x += 30.0f;
    }
    if (x + 26.0f <= rx) {
      const RectF tr_r =
          chip(x, cy, 25.0f, 24.0f, "btn-tiling", "", st.card_bg, st.fg, true,
               700, "Tiling Layout (Super+T)", m.tiling_active, true);
      icon_tiling(tr_r, m.tiling_active ? st.accent : st.muted_fg);
      x += 30.0f;
    }

    // 3) Center: Global Search & Launcher Trigger (Ctrl+K)
    const float left_end = x + 6.0f;
    const float avail = std::max(0.0f, rx - left_end - 6.0f);
    if (m.merged.active && !m.merged.align_left) {
      (void)merged_header(left_end, avail, cy);
    } else if (avail >= 128.0f) {
      const float sw = std::clamp(avail - 8.0f, 128.0f, 286.0f);
      const float sx = left_end + (avail - sw) * 0.5f;
      const RectF sr{sx, cy - 13.0f, sw, 26.0f};
      const std::string sid = "btn-global-search";
      const Radii srad{6.0f, 6.0f, 6.0f, 6.0f};
      Color sbg = m.search_open ? st.card_bg : st.surface_low_bg;
      if (is_hover(sid)) sbg = mix(sbg, st.fg, 0.07f);
      c.fill_rect(sr, srad, sbg);
      c.draw_borders(sr, uniform_border(1.0f,
                                        m.search_open ? st.accent : st.border,
                                        srad));
      icon_search(sr.x + 13.0f, cy, m.search_open ? st.accent : st.muted_fg);
      const float kbd_w = text_width("Ctrl K", 9.5f, 700) + 12.0f;
      const std::string prompt =
          m.search_query.empty() ? "Search apps, actions…" : m.search_query;
      text(sr.x + 25.0f, cy, prompt, 11.0f,
           m.search_query.empty() ? st.muted_fg : st.fg,
           m.search_query.empty() ? 500 : 700,
           std::max(24.0f, sr.width - 36.0f - kbd_w));
      if (sr.width >= 150.0f) {
        kbd_pill(sr.x + sr.width - kbd_w - 4.0f, cy, "Ctrl K");
      }
      add_hit(sr, sid, "Global Search and Launcher (Ctrl+K)", m.search_open);
    }
  }

  float merged_header(float x, float avail, float cy) {
    const auto &mh = m.merged;
    const float h = std::min(st.header_height, std::max(24.0f, m.top_height - 10.0f));
    const float y = cy - h * 0.5f;
    const float slant = h * 0.36f;
    const bool aqua = st.aqua_buttons;
    const float btn_w = aqua ? 20.0f : (h + 4.0f);
    const float btn_pad = aqua ? 6.0f : 0.0f;
    const float btns_total = btn_w * 3.0f + btn_pad * 2.0f;
    const float pad_w = 18.0f;
    const float title_w = std::min(text_width(mh.title, 11.5f, 700) + 24.0f,
                                   std::max(60.0f, avail - btns_total - slant - pad_w));
    const float total = title_w + slant + pad_w + btns_total;
    if (total > avail) return 0.0f;
    if (!mh.align_left) {
      x += (avail - total) * 0.5f;
    }
    const float R = aqua ? 7.0f : 5.0f;
    const RectF pill{x, y, total, h};
    const Radii pill_r{R, R, R, R};

    const float bx = mh.buttons_left ? (x + btn_pad) : (x + total - btn_w * 3.0f - btn_pad);
    const float tab_x = mh.buttons_left ? (x + btns_total + 1.0f) : x;

    c.save();
    c.clip_rect(pill, pill_r);
    c.fill_rect(pill, pill_r, st.card_bg);
    auto para = [&](float left, float w, Color col) {
      if (w <= 0.0f) return;
      c.save();
      c.concat_transform(Transform2D{1, 0, slant / h, 1, left, y});
      c.fill_rect(RectF{0, 0, w, h}, {}, col);
      c.restore();
    };
    const Color s_col = mh.slash_bg.is_transparent()
                            ? mix(mh.primary_bg, Color{0, 0, 0, 255}, 0.14f)
                            : mh.slash_bg;
    if (mh.buttons_left) {
      para(tab_x, title_w + 1.5f, s_col);
      para(tab_x, title_w, mh.primary_bg);
      c.fill_rect(RectF{tab_x, y, std::min(title_w, slant + 2.0f), h}, {},
                  mh.primary_bg);
    } else {
      const float inner_left = x + R;
      para(inner_left, std::max(0.0f, title_w - R) + 1.5f, s_col);
      para(inner_left, std::max(0.0f, title_w - R), mh.primary_bg);
      c.fill_rect(RectF{x, y, std::min(title_w, R + slant + 2.0f), h},
                  Radii{R, 0.0f, 0.0f, R}, mh.primary_bg);
    }
    paint_gloss_overlay(pill, pill_r, 0.9f);
    c.restore();
    text(tab_x + 11.0f, cy, mh.title, 11.5f, mh.primary_fg, 700, title_w - 18.0f);

    const bool any_btn_hov = is_hover("btn-merged-close") ||
                             is_hover("btn-merged-min") ||
                             is_hover("btn-merged-unmax");
    for (int i = 0; i < 3; ++i) {
      const bool is_close = mh.buttons_left ? (i == 0) : (i == 2);
      const bool is_min = mh.buttons_left ? (i == 1) : (i == 0);
      const bool is_max = !is_close && !is_min;
      const std::string id = is_min ? "btn-merged-min"
                                    : (is_max ? "btn-merged-unmax" : "btn-merged-close");
      const std::string aria =
          is_min ? "Minimize window"
                 : (is_max ? "Restore window" : "Close window");
      const RectF r{bx + btn_w * i, y, btn_w, h};
      const bool down = is_down(id);
      const bool hov = is_hover(id);
      if (aqua) {
        const Color base = is_close ? st.close_bg : (is_min ? st.min_bg : st.max_bg);
        paint_aqua_gem(r, base, down, hov, true);
        if (any_btn_hov) {
          const Color gfg = is_close ? st.close_fg : (is_min ? st.min_fg : st.max_fg);
          const float cx = r.x + r.width * 0.5f, gcy = r.y + r.height * 0.5f, d = 2.5f;
          if (is_min) line(cx - d, gcy, cx + d, gcy, 1.3f, gfg);
          else if (is_max) {
            line(cx - d, gcy, cx + d, gcy, 1.3f, gfg);
            line(cx, gcy - d, cx, gcy + d, 1.3f, gfg);
          } else {
            line(cx - d, gcy - d, cx + d, gcy + d, 1.3f, gfg);
            line(cx - d, gcy + d, cx + d, gcy - d, 1.3f, gfg);
          }
        }
      } else {
        const Radii btn_r = is_close
                                ? (mh.buttons_left ? Radii{R, 0.0f, 0.0f, R}
                                                   : Radii{0.0f, R, R, 0.0f})
                                : Radii{};
        Color fg_col = st.muted_fg;
        if (down || hov) {
          Color bg = is_min ? with_alpha(st.fg, 0.10f)
                            : (is_max ? st.max_bg : st.close_bg);
          if (down) bg = mix(bg, Color{0, 0, 0, 255}, 0.16f);
          c.fill_rect(r, btn_r, bg);
          fg_col = is_min ? st.fg : (is_max ? st.max_fg : st.close_fg);
        }
        if (is_min) icon_minimize(r, fg_col);
        else if (is_max) icon_maximize(r, fg_col);
        else icon_close(r, fg_col);
      }
      add_hit(r, id, aria, false);
    }
    if (mh.buttons_left) {
      c.fill_rect(RectF{x + btns_total, y + 3.0f, 1.0f, std::max(1.0f, h - 6.0f)},
                  {}, st.border);
    }
    c.draw_borders(pill, uniform_border(1.0f, st.border, pill_r));
    return total;
  }

  // ---- Desktop Stage & Desktop Widgets (Clock + Filer Sync + Pins) --------

  void info_card(RectF r, const ShellInfoCard &ic) {
    card_frame(r, st.border);
    text(r.x + 12, r.y + 20, ic.title, 13.0f, st.fg, 700, r.width - 100);
    const float bw = text_width("SYSTEM", 9.0f, 700) + 12.0f;
    const RectF b{r.x + r.width - bw - 10.0f, r.y + 11.0f, bw, 17.0f};
    c.fill_rect(b, Radii{3, 3, 3, 3}, st.surface_low_bg);
    c.draw_borders(b, uniform_border(1.0f, st.border, Radii{3, 3, 3, 3}));
    text_centered(b, "SYSTEM", 9.0f, st.muted_fg, 700);
    text(r.x + 12, r.y + 42, ic.kind, 11.0f, st.muted_fg, 400, r.width - 24);
    text(r.x + 12, r.y + 60, ic.detail, 11.0f, st.muted_fg, 400, r.width - 24);
    if (!ic.action_id.empty() && !ic.action_label.empty()) {
      const float aw = text_width(ic.action_label, 10.0f, 700) + 18.0f;
      chip(r.x + r.width - aw - 10.0f, r.y + r.height - 17.0f, aw, 20.0f,
           ic.action_id, ic.action_label, st.surface_low_bg, st.fg, true, 700,
           ic.action_label);
    }
  }

  void desktop_filer_sync_widget(RectF r) {
    card_frame(r, st.border);
    c.fill_rect(RectF{r.x, r.y, 3.0f, r.height}, Radii{6, 0, 0, 6}, ok_col());

    icon_folder_mini(RectF{r.x + 12.0f, r.y + 11.0f, 16.0f, 16.0f}, st.accent);
    text(r.x + 32.0f, r.y + 19.0f, "Filer Sync", 12.0f, st.fg, 700, r.width - 105.0f);

    const RectF status_dot{r.x + r.width - 68.0f, r.y + 12.0f, 56.0f, 16.0f};
    c.fill_rect(status_dot, Radii{8, 8, 8, 8}, with_alpha(ok_col(), 0.16f));
    c.draw_borders(status_dot, uniform_border(1.0f, with_alpha(ok_col(), 0.65f),
                                              Radii{8, 8, 8, 8}));
    text_centered(status_dot, "READY", 8.5f, ok_col(), 700);

    text(r.x + 14.0f, r.y + 40.0f, m.filer_sync.folder_label, 11.5f, st.fg, 700,
         r.width - 28.0f);
    text(r.x + 14.0f, r.y + 56.0f,
         m.filer_sync.status_line + " · " + m.filer_sync.last_sync_time, 10.0f,
         st.muted_fg, 500, r.width - 28.0f);

    // Action buttons: Open Filer + primary yellow Sync button
    chip(r.x + 14.0f, r.y + r.height - 17.0f, 64.0f, 22.0f,
         "btn-desktop-open-filer", "Open", st.surface_low_bg, st.fg, true, 700,
         "Open Filer");

    const float sw = 74.0f;
    const RectF sync_r{r.x + r.width - sw - 12.0f, r.y + r.height - 28.0f, sw, 22.0f};
    const std::string sid = "btn-desktop-filer-sync";
    Color sfill = st.accent;
    if (is_down(sid)) sfill = mix(sfill, Color{0, 0, 0, 255}, 0.18f);
    else if (is_hover(sid)) sfill = mix(sfill, Color{255, 255, 255, 255}, 0.10f);
    c.fill_rect(sync_r, Radii{5, 5, 5, 5}, sfill);
    icon_sync(sync_r.x + 16.0f, sync_r.y + 11.0f, on_accent());
    text(sync_r.x + 27.0f, sync_r.y + 11.0f, "Sync", 11.0f, on_accent(), 700);
    add_hit(sync_r, sid, "Sync workspace files", false);
  }

  void stage_body(RectF s) {
    if (!m.info_cards.empty()) {
      text(s.x + 16, s.y + 22, m.stage_header, 11.0f, st.muted_fg, 500, s.width - 32);
      float x = s.x + 16, y = s.y + 38;
      const float cw = 248, ch = 96, gap = 12;
      for (const auto &ic : m.info_cards) {
        if (x + cw > s.x + s.width - 16 && x > s.x + 16) {
          x = s.x + 16;
          y += ch + gap;
        }
        info_card(RectF{x, y, cw, ch}, ic);
        x += cw + gap;
      }
      return;
    }

    // Desktop stage widgets column (top-right of stage, clear of concave corner)
    const float w_card = 228.0f;
    const float wx = std::max(s.x + 16.0f, s.x + s.width - w_card - 18.0f);
    float wy = s.y + 18.0f;

    // Built-in widget providers, in the order the session placed them.
    for (const auto &wid : m.desktop_widgets) {
      if (wid == "shell.filer-sync" && wy + 104.0f < s.y + s.height - 64.0f) {
        desktop_filer_sync_widget(RectF{wx, wy, w_card, 100.0f});
        wy += 112.0f;
      }
    }

    // Pinned desktop app/widget shortcuts
    for (std::size_t i = 0; i < m.desktop_pins.size(); ++i) {
      if (wy + 46.0f > s.y + s.height - 64.0f) break;
      const auto &dp = m.desktop_pins[i];
      const RectF pr{wx, wy, w_card, 42.0f};
      const std::string pid = "desktop-pin-" + std::to_string(i);
      const std::string uid = "unpin-desktop-" + std::to_string(i);
      Color bg = st.card_bg;
      if (is_hover(pid)) bg = mix(bg, st.fg, 0.08f);
      c.draw_box_shadow(BoxShadow{pr, Radii{6, 6, 6, 6}, 0, 1, 5, 0, Color{0, 0, 0, 38}, false});
      c.fill_rect(pr, Radii{6, 6, 6, 6}, bg);
      c.draw_borders(pr, uniform_border(1.0f, dp.running ? with_alpha(ok_col(), 0.65f) : st.border,
                                        Radii{6, 6, 6, 6}));
      add_hit(RectF{pr.x, pr.y, pr.width - 26.0f, pr.height}, pid,
              "Launch " + dp.name, dp.running);

      float tx = pr.x + 11.0f;
      if (const ImageId ic = load_app_icon(dp.app_id, 18); ic != 0) {
        c.draw_image(ic, RectF{tx, pr.y + 12.0f, 18.0f, 18.0f},
                     Radii{3, 3, 3, 3}, 1.0f);
        tx += 25.0f;
      }
      text(tx, pr.y + 16.0f, dp.name, 11.5f, st.fg, 700, pr.width - 68.0f);
      text(tx, pr.y + 30.0f, dp.running ? "Running" : "On desktop", 9.5f,
           dp.running ? ok_col() : st.muted_fg, 600);

      const RectF ur{pr.x + pr.width - 24.0f, pr.y + 11.0f, 18.0f, 20.0f};
      if (is_hover(uid)) c.fill_rect(ur, Radii{3, 3, 3, 3}, st.close_bg);
      icon_close(ur, is_hover(uid) ? st.close_fg : st.muted_fg);
      add_hit(ur, uid, "Remove " + dp.name + " from desktop", false);
      wy += 50.0f;
    }
  }

  // ---- Floating Taskbar (Apps + Icons with Running Dots) ------------------

  void dock(RectF s) {
    if (m.merged.active) {
      return;
    }
    struct DockEntry {
      std::string id;
      std::string label;
      std::string aria;
      std::string drag_ref;
      std::string app_id;
      ImageId icon_cid = 0;
      float width = 34.0f;
      bool is_pin = false;
      std::size_t pin_index = 0;
      bool is_file_pin = false;
      bool is_dir = false;
      bool running = false;
      bool focused = false;
      bool minimized = false;
    };
    constexpr std::uint32_t kIconPx = 18;

    std::vector<bool> dock_claimed(m.dock.size(), false);
    std::vector<DockEntry> entries;

    for (std::size_t li = 0; li < m.launchers.size(); ++li) {
      const auto &l = m.launchers[li];
      DockEntry e;
      e.is_pin = true;
      e.pin_index = li;
      e.is_dir = l.is_dir;
      e.is_file_pin = !l.uri.empty();
      e.app_id = l.app_id;
      e.drag_ref = l.uri.empty() ? ("app://" + l.app_id) : l.uri;
      e.aria = l.name.empty() ? l.app_id : l.name;
      e.icon_cid = load_app_icon(l.app_id, kIconPx, true);

      // Match running window(s) for this pinned app so it shows a running dot
      if (!e.is_file_pin && !l.app_id.empty()) {
        for (std::size_t di = 0; di < m.dock.size(); ++di) {
          if (m.dock[di].app_id == l.app_id) {
            dock_claimed[di] = true;
            if (!e.running || m.dock[di].focused) {
              e.id = "dock-win-" + std::to_string(m.dock[di].surface_id);
              e.focused = m.dock[di].focused;
              e.minimized = m.dock[di].minimized;
            }
            e.running = true;
          }
        }
      }
      if (e.id.empty()) {
        e.id = l.uri.empty() ? ("launch-" + l.app_id)
                             : ("launch-pin-" + std::to_string(li));
      }
      if (e.running) {
        e.aria += e.focused ? " (Active)" : (e.minimized ? " (Minimized)" : " (Running)");
      }
      if (e.icon_cid != 0 || e.is_file_pin) {
        e.width = 34.0f;
      } else {
        e.label = fit(e.aria, 11.0f, 76.0f, 700);
        e.width = text_width(e.label, 11.0f, 700) + 18.0f;
      }
      entries.push_back(std::move(e));
    }

    // Append running windows whose app is not pinned
    for (std::size_t di = 0; di < m.dock.size(); ++di) {
      if (dock_claimed[di]) continue;
      const auto &d = m.dock[di];
      DockEntry e;
      e.id = "dock-win-" + std::to_string(d.surface_id);
      e.app_id = d.app_id;
      e.running = true;
      e.focused = d.focused;
      e.minimized = d.minimized;
      e.icon_cid = load_app_icon(d.app_id, kIconPx, true);
      const std::string raw =
          d.title.empty() ? ("Window #" + std::to_string(d.surface_id)) : d.title;
      e.aria = raw + (d.focused ? " (Active)" : " (Running)");
      if (e.icon_cid != 0) {
        e.label = fit(raw, 11.0f, 112.0f, 700);
        e.width = 28.0f + text_width(e.label, 11.0f, 700) + 12.0f;
      } else {
        e.label = fit(raw, 11.0f, 128.0f, 700);
        e.width = text_width(e.label, 11.0f, 700) + 18.0f;
      }
      entries.push_back(std::move(e));
    }

    const float apps_btn_w = text_width("Apps", 11.0f, 700) + 34.0f;
    float total_w = 18.0f + apps_btn_w;
    if (!entries.empty()) {
      total_w += 12.0f;
      for (const auto &e : entries) {
        total_w += e.width + 6.0f;
      }
    }

    const float h = 44.0f;
    const float pill_w = std::min(total_w, std::max(120.0f, s.width - 24.0f));
    const float pill_x = s.x + (s.width - pill_w) * 0.5f;
    const float pill_y = s.y + s.height - h - 8.0f;
    const RectF r{pill_x, pill_y, pill_w, h};
    const Radii dock_r{11.0f, 11.0f, 11.0f, 11.0f};

    c.draw_box_shadow(
        BoxShadow{r, dock_r, 0, 6, 18, 0, Color{0, 0, 0, 110}, false});
    c.fill_rect(r, dock_r, with_alpha(st.shell_bg, 0.96f));
    paint_gloss_overlay(r, dock_r, 0.7f);
    c.draw_borders(r, uniform_border(1.0f, st.border, dock_r));

    if (snap != nullptr) {
      objects::PresentationHitEntry de;
      de.element_id = "dock-drop";
      de.bounds = objects::BoxF{r.x - 24.0f, r.y - 4.0f, r.width + 48.0f, h + 8.0f};
      de.accepted_drop_types = {"giraffa/dock-pin", "giraffa/app",
                                "giraffa/widget", "giraffa/fs.dir",
                                "giraffa/fs.file", "giraffa/project.snapshot",
                                "text/*", "image/*", "application/*"};
      snap->entries.push_back(std::move(de));
    }

    float x = r.x + 9.0f;
    const float cy = r.y + h * 0.5f - 1.0f;
    {
      const std::string apps_id = "btn-apps-menu";
      const RectF ar{x, cy - 14.0f, apps_btn_w, 28.0f};
      Color fill = st.card_bg;
      if (is_down(apps_id)) fill = mix(fill, st.fg, 0.16f);
      else if (is_hover(apps_id)) fill = mix(fill, st.fg, 0.08f);
      const Radii rad{7.0f, 7.0f, 7.0f, 7.0f};
      c.fill_rect(ar, rad, fill);
      c.draw_borders(ar, uniform_border(1.0f, st.border, rad));
      icon_apps_grid(ar.x + 10.0f, cy, st.accent);
      text(ar.x + 25.0f, cy, "Apps", 11.0f, st.fg, 700);
      add_hit(ar, apps_id, "Open Apps", false, true);
      x += apps_btn_w + 6.0f;
    }

    if (!entries.empty()) {
      c.fill_rect(RectF{x + 2.0f, cy - 10.0f, 1.0f, 20.0f}, {}, st.border);
      x += 9.0f;
    }

    for (const auto &e : entries) {
      if (x + e.width > r.x + r.width - 6.0f) break;
      const RectF cr{x, cy - 14.0f, e.width, 28.0f};
      Color fill = e.focused ? mix(st.card_bg, st.accent, 0.14f)
                             : (e.running ? st.card_bg : st.surface_low_bg);
      if (is_down(e.id)) fill = mix(fill, st.fg, 0.18f);
      else if (is_hover(e.id)) fill = mix(fill, st.fg, 0.10f);
      const Color bcol =
          e.focused ? with_alpha(st.accent, 0.75f) : st.border;
      const Radii rad{7.0f, 7.0f, 7.0f, 7.0f};
      c.fill_rect(cr, rad, fill);
      c.draw_borders(cr, uniform_border(1.0f, bcol, rad));

      if ((e.icon_cid != 0 || e.is_file_pin) && e.label.empty()) {
        const RectF ir{cr.x + (cr.width - 18.0f) * 0.5f, cy - 9.0f, 18.0f, 18.0f};
        if (e.icon_cid != 0) {
          c.draw_image(e.icon_cid, ir, Radii{3, 3, 3, 3},
                       e.minimized ? 0.58f : 1.0f);
        } else if (e.is_dir) {
          icon_folder_mini(ir, st.accent);
        } else {
          icon_file_mini(ir, st.fg);
        }
      } else if (e.icon_cid != 0) {
        const RectF ir{cr.x + 7.0f, cy - 9.0f, 18.0f, 18.0f};
        c.draw_image(e.icon_cid, ir, Radii{3, 3, 3, 3},
                     e.minimized ? 0.58f : 1.0f);
        text(cr.x + 29.0f, cy, e.label, 11.0f,
             e.minimized ? st.muted_fg : st.fg, 700, cr.width - 35.0f);
      } else {
        text_centered(cr, e.label, 11.0f, e.minimized ? st.muted_fg : st.fg, 700);
      }

      // Running indicator dot underneath icon
      if (e.running) {
        const float dot_w = e.focused ? 12.0f : 5.0f;
        const float dot_h = 3.5f;
        const Color dot_c =
            e.focused ? st.accent : (e.minimized ? st.muted_fg : ok_col());
        c.fill_rect(RectF{cr.x + (cr.width - dot_w) * 0.5f, cr.y + cr.height + 2.0f,
                          dot_w, dot_h},
                    Radii{2.0f, 2.0f, 2.0f, 2.0f}, dot_c);
      }

      add_hit(cr, e.id, e.aria, e.focused, true);

      if (e.is_pin && snap != nullptr) {
        objects::PresentationHitEntry pe;
        pe.element_id = "dock-pin-" + std::to_string(e.pin_index);
        pe.bounds = objects::BoxF{cr.x, cr.y, cr.width, cr.height};
        objects::LivePresentation lp;
        lp.object_type = "giraffa/dock-pin";
        lp.object_uri = e.drag_ref;
        lp.label = e.aria;
        pe.presentation = std::move(lp);
        snap->entries.push_back(std::move(pe));
      }
      x += e.width + 6.0f;
    }
  }

  // ---- Side Panel (Quick Settings, Sliders, Notifications, Clock) ---------

  void mini_pill(float cx, float y, const RailCard &rc) {
    const RectF r{cx - 12.0f, y, 24.0f, 26.0f};
    const std::string id =
        rc.kind == RailCardKind::Morphed ? rc.id : "mini-" + rc.id;
    Color bg = st.card_bg;
    if (is_hover(id)) bg = mix(bg, st.fg, 0.10f);
    c.fill_rect(r, Radii{4, 4, 4, 4}, bg);
    c.draw_borders(r, uniform_border(1.0f, st.border, Radii{4, 4, 4, 4}));
    text_centered(r, rc.mini_tag, 10.0f, st.accent, 700);
    add_hit(r, id, rc.title);
  }

  void rail_card(RectF r, const RailCard &rc) {
    if (rc.kind == RailCardKind::Morphed) {
      const Radii card_r{6, 6, 6, 6};
      const float hdr_h = 30.0f;
      c.draw_box_shadow(
          BoxShadow{r, card_r, 0, 1, 4, 0, Color{0, 0, 0, 32}, false});
      c.fill_rect(r, card_r, st.card_bg);

      const Color accent_bar =
          rc.header_bg.is_transparent() ? st.accent : rc.header_bg;
      const RectF hdr{r.x, r.y, r.width, hdr_h};
      c.fill_rect(hdr, Radii{6, 6, 0, 0}, st.surface_low_bg);
      c.fill_rect(RectF{r.x, r.y, 3.0f, hdr_h}, Radii{6, 0, 0, 0}, accent_bar);
      c.fill_rect(RectF{r.x, r.y + hdr_h - 1.0f, r.width, 1.0f}, {}, st.border);

      float tx = r.x + 10.0f;
      const float hcy = r.y + hdr_h * 0.5f;
      if (const ImageId icon_cid = load_app_icon(rc.app_id, 14); icon_cid != 0) {
        c.draw_image(icon_cid, RectF{tx, hcy - 7.0f, 14.0f, 14.0f},
                     Radii{2, 2, 2, 2}, 1.0f);
        tx += 19.0f;
      }

      float controls_w = 32.0f;
      if (rc.is_native_widget && rc.surface_id != 0) {
        controls_w = 72.0f;
        const float cw = 20.0f;
        const RectF cb{r.x + r.width - cw - 4.0f, hcy - 10.0f, cw, 20.0f};
        const std::string cid = "close-widget-" + std::to_string(rc.surface_id);
        const bool chov = is_hover(cid);
        if (chov) c.fill_rect(cb, Radii{3, 3, 3, 3}, st.close_bg);
        icon_close(cb, chov ? st.close_fg : st.muted_fg);
        add_hit(cb, cid, "Close widget");

        const float bw = 38.0f;
        const RectF bb{cb.x - bw - 4.0f, hcy - 10.0f, bw, 20.0f};
        const std::string bid = "pin-board-" + std::to_string(rc.surface_id);
        const bool bhov = is_hover(bid);
        if (bhov) c.fill_rect(bb, Radii{3, 3, 3, 3}, with_alpha(st.fg, 0.10f));
        text_centered(bb, "Pin", 10.0f, bhov ? st.fg : st.muted_fg, 700);
        add_hit(bb, bid, "Pin widget to desktop");
      } else {
        const float bw = 20.0f;
        const RectF b{r.x + r.width - bw - 4.0f, hcy - 10.0f, bw, 20.0f};
        const bool hov = is_hover(rc.id);
        if (hov) c.fill_rect(b, Radii{3, 3, 3, 3}, with_alpha(st.fg, 0.10f));
        icon_popout(b, hov ? st.fg : st.muted_fg);
        add_hit(b, rc.id, "Restore to floating window");
      }

      text(tx, hcy, rc.title, 11.5f, st.fg, 700,
           std::max(24.0f, r.width - (tx - r.x) - controls_w));

      if (rc.surface_id != 0 && snap != nullptr) {
        objects::PresentationHitEntry pe;
        pe.element_id = "rail-widget-" + std::to_string(rc.surface_id);
        pe.bounds = objects::BoxF{r.x, r.y,
                                  std::max(24.0f, r.width - controls_w), hdr_h};
        objects::LivePresentation lp;
        lp.object_type = "giraffa/rail-widget";
        lp.object_uri = "widget-surface://" + std::to_string(rc.surface_id);
        lp.label = rc.title;
        pe.presentation = std::move(lp);
        snap->entries.push_back(std::move(pe));
      }

      c.draw_borders(r, uniform_border(1.0f, st.border, card_r));
      return;
    }

    const bool drop =
        rc.kind == RailCardKind::Shelf || rc.kind == RailCardKind::Transformer;
    Color bc = st.border;
    if (drop) bc = mix(st.border, st.accent, 0.5f);
    card_frame(r, bc);
    text(r.x + 10, r.y + 20, rc.title, 12.0f, st.fg, 700, r.width - 90);
    if (rc.kind == RailCardKind::Shelf) {
      const float sw = text_width("+ Save", 10.0f, 700) + 14.0f;
      chip(r.x + r.width - sw - 10.0f, r.y + 18.0f, sw, 20.0f,
           "btn-save-project", "+ Save", st.surface_low_bg, st.fg, true, 700,
           "Save project snapshot");
    } else if (!rc.badge.empty()) {
      const float w = text_width(rc.badge, 11.0f, 700);
      text(r.x + r.width - w - 10, r.y + 20, rc.badge, 11.0f, st.muted_fg, 700);
    }
    float y = r.y + 42;
    for (const auto &l : rc.lines) {
      text(r.x + 10, y, l, 11.0f, st.muted_fg, 400, r.width - 20);
      y += 16;
    }
    if (drop) {
      if (rc.chips.empty()) {
        const RectF d{r.x + 10, y - 6, r.width - 20, 34};
        c.fill_rect(d, Radii{4, 4, 4, 4}, st.surface_low_bg);
        c.draw_borders(d, [&] {
          Borders b = uniform_border(1.0f, st.border, Radii{4, 4, 4, 4});
          for (BorderEdge *e : {&b.top, &b.right, &b.bottom, &b.left})
            e->style = BorderStyle::Dashed;
          return b;
        }());
        text(d.x + 10, d.y + d.height * 0.5f, rc.hint, 11.0f, st.muted_fg, 400,
             d.width - 20);
      } else {
        for (std::size_t ci = 0; ci < rc.chips.size(); ++ci) {
          const auto &chp = rc.chips[ci];
          const RectF d{r.x + 10, y - 6, r.width - 20, 24};
          if (rc.kind == RailCardKind::Shelf) {
            add_hit(d, "shelf-item-" + std::to_string(ci), "Open " + chp);
          }
          c.fill_rect(d, Radii{4, 4, 4, 4}, st.surface_low_bg);
          c.draw_borders(d, uniform_border(1.0f, st.border, Radii{4, 4, 4, 4}));
          text(d.x + 8, d.y + d.height * 0.5f, chp, 11.0f, st.fg, 600,
               d.width - 16);
          y += 28;
        }
      }
      if (snap != nullptr) {
        objects::PresentationHitEntry e;
        e.element_id = rc.id;
        e.bounds = objects::BoxF{r.x, r.y, r.width, r.height};
        objects::LivePresentation lp;
        lp.object_type = rc.obj_type;
        lp.object_uri = rc.obj_ref;
        lp.label = rc.obj_label;
        e.presentation = std::move(lp);
        e.accepted_drop_types = rc.accepts;
        snap->entries.push_back(std::move(e));
      }
    }
  }

  static float card_height(const RailCard &rc) {
    if (rc.kind == RailCardKind::Morphed && rc.live_body_height > 0.0f) {
      return 30.0f + rc.live_body_height + 2.0f;
    }
    float h = 42.0f + 16.0f * rc.lines.size();
    const bool drop =
        rc.kind == RailCardKind::Shelf || rc.kind == RailCardKind::Transformer;
    if (drop) h += rc.chips.empty() ? 34.0f : 28.0f * rc.chips.size();
    return h + 6.0f;
  }

  void quick_tile(RectF r, const std::string &id, std::string_view title,
                  std::string_view state_lbl, bool active, int icon_kind,
                  std::string_view icon_name = {}) {
    const Radii rad{6.0f, 6.0f, 6.0f, 6.0f};
    Color bg = active ? mix(st.card_bg, st.accent, 0.20f) : st.card_bg;
    if (is_down(id)) bg = mix(bg, st.fg, 0.16f);
    else if (is_hover(id)) bg = mix(bg, st.fg, 0.08f);
    const Color bcol = active ? with_alpha(st.accent, 0.80f) : st.border;
    c.fill_rect(r, rad, bg);
    c.draw_borders(r, uniform_border(1.0f, bcol, rad));

    const RectF ir{r.x + 8.0f, r.y + (r.height - 20.0f) * 0.5f, 20.0f, 20.0f};
    const Color icol = active ? st.accent : st.muted_fg;
    if (icon_kind < 0) icon_named(ir, icon_name, title, icol, active);
    else if (icon_kind == 0) icon_wifi(ir, icol, active);
    else if (icon_kind == 1) icon_bluetooth(ir, icol);
    else if (icon_kind == 2) icon_moon(ir, icol);
    else icon_sun(ir, icol);

    text(r.x + 32.0f, r.y + 15.0f, title, 11.0f, st.fg, 700, r.width - 38.0f);
    text(r.x + 32.0f, r.y + 29.0f, state_lbl, 9.5f,
         active ? st.accent : st.muted_fg, 600, r.width - 38.0f);
    add_hit(r, id, std::string(title) + ": " + std::string(state_lbl), active);
  }

  void slider_row(float x, float cy, float w, const std::string &slider_id,
                  int pct, bool muted, bool is_volume) {
    const RectF icon_r{x, cy - 11.0f, 22.0f, 22.0f};
    if (is_volume) {
      if (is_hover("btn-mute-volume")) {
        c.fill_rect(icon_r, Radii{4, 4, 4, 4}, with_alpha(st.fg, 0.08f));
      }
      icon_volume(icon_r, muted ? st.muted_fg : st.fg, pct, muted);
      add_hit(icon_r, "btn-mute-volume",
              muted ? "Unmute audio" : "Mute audio", muted);
    } else {
      icon_sun(icon_r, st.fg);
    }

    const std::string val_str =
        (is_volume && muted) ? "Mute" : (std::to_string(pct) + "%");
    const float val_w = 34.0f;
    const float track_x = x + 26.0f;
    const float track_w = std::max(40.0f, w - 26.0f - val_w);
    const RectF track{track_x, cy - 3.0f, track_w, 6.0f};
    const Radii tr_rad{3.0f, 3.0f, 3.0f, 3.0f};
    c.fill_rect(track, tr_rad, st.surface_low_bg);
    c.draw_borders(track, uniform_border(1.0f, st.border, tr_rad));

    const float frac =
        (is_volume && muted) ? 0.0f : std::clamp(pct / 100.0f, 0.0f, 1.0f);
    if (frac > 0.01f) {
      c.fill_rect(RectF{track.x, track.y, track.width * frac, track.height},
                  tr_rad, st.accent);
    }
    const float knob_x = track.x + track.width * frac;
    const RectF knob{knob_x - 5.5f, cy - 5.5f, 11.0f, 11.0f};
    c.fill_rect(knob, Radii{5.5f, 5.5f, 5.5f, 5.5f}, st.fg);
    c.draw_borders(knob, uniform_border(1.2f, st.shell_bg,
                                        Radii{5.5f, 5.5f, 5.5f, 5.5f}));

    add_hit(RectF{track.x - 4.0f, cy - 11.0f, track.width + 8.0f, 22.0f},
            slider_id,
            (is_volume ? "Volume slider (" : "Brightness slider (") + val_str + ")");
    text(track.x + track.width + 6.0f, cy, val_str, 10.0f, st.muted_fg, 700);
  }

  void rail(RectF r) {
    if (m.rail_collapsed) {
      float y = r.y + 8.0f;
      for (const auto &rc : m.rail) {
        if (rc.kind == RailCardKind::Morphed) {
          const float sw = std::max(18.0f, r.width - 8.0f);
          const RectF slot{r.x + (r.width - sw) * 0.5f, y, sw, 28.0f};
          c.fill_rect(slot, Radii{4, 4, 4, 4}, st.surface_low_bg);
          c.draw_borders(slot, uniform_border(1.0f, st.border, Radii{4, 4, 4, 4}));
          y += 34.0f;
        } else {
          mini_pill(r.x + r.width * 0.5f, y, rc);
          y += 32.0f;
        }
      }
      // Mini clock indicator at bottom of collapsed rail
      const auto now = std::chrono::system_clock::now();
      const std::time_t tt = std::chrono::system_clock::to_time_t(now);
      std::tm tm{};
      localtime_r(&tt, &tm);
      char hh[8], mm[8];
      std::snprintf(hh, sizeof(hh), "%02d", tm.tm_hour);
      std::snprintf(mm, sizeof(mm), "%02d", tm.tm_min);
      const RectF cr{r.x + 4.0f, r.y + r.height - 38.0f, r.width - 8.0f, 30.0f};
      c.fill_rect(cr, Radii{4, 4, 4, 4}, st.card_bg);
      c.draw_borders(cr, uniform_border(1.0f, st.border, Radii{4, 4, 4, 4}));
      text_centered(RectF{cr.x, cr.y + 2.0f, cr.width, 13.0f}, hh, 9.5f, st.fg, 700);
      text_centered(RectF{cr.x, cr.y + 15.0f, cr.width, 13.0f}, mm, 9.5f, st.muted_fg, 700);
      return;
    }

    const float pad_x = r.x + 10.0f;
    const float inner_w = r.width - 20.0f;
    const float footer_reserve = m.widget_catalog.empty() ? 0.0f : 36.0f;

    if (snap != nullptr) {
      objects::PresentationHitEntry re;
      re.element_id = "rail-drop";
      re.bounds = objects::BoxF{r.x, r.y, r.width,
                                std::max(40.0f, r.height - footer_reserve)};
      re.accepted_drop_types = {"giraffa/widget", "giraffa/app",
                                "giraffa/rail-widget"};
      snap->entries.push_back(std::move(re));
    }

    float y = r.y + 10.0f;

    // 1) Morphed live client surfaces first (preserves exact slot coords)
    for (const auto &rc : m.rail) {
      if (rc.kind != RailCardKind::Morphed) continue;
      const float h = card_height(rc);
      if (y + h > r.y + r.height - footer_reserve) break;
      rail_card(RectF{pad_x, y, inner_w, h}, rc);
      y += h + 10.0f;
    }

    // 2) Quick Settings: the shell's own working toggles (Focus hides the
    //    notification badge, Night Light / brightness are screen overlays),
    //    then tiles published by apps and system providers.
    const float tile_gap = 6.0f;
    const float tile_w = (inner_w - tile_gap) * 0.5f;
    const float tile_h = 44.0f;
    if (y + tile_h < r.y + r.height - footer_reserve) {
      quick_tile(RectF{pad_x, y, tile_w, tile_h}, "qs-focus", "Focus",
                 m.quick.focus_mode ? "Do Not Disturb" : "Off",
                 m.quick.focus_mode, 2);
      quick_tile(RectF{pad_x + tile_w + tile_gap, y, tile_w, tile_h},
                 "qs-night-light", "Night Light",
                 m.quick.night_light ? "Warm" : "Off",
                 m.quick.night_light, 3);
      y += tile_h + tile_gap;
      // App-published tiles, two per row, while they fit above the footer.
      constexpr std::size_t kMaxQuickItems = 4;
      for (std::size_t i = 0; i < m.quick_items.size() && i < kMaxQuickItems; i += 2) {
        if (y + tile_h >= r.y + r.height - footer_reserve) break;
        for (std::size_t k = i; k < i + 2 && k < m.quick_items.size(); ++k) {
          const auto &it = m.quick_items[k];
          const float tx = pad_x + (k == i ? 0.0f : tile_w + tile_gap);
          quick_tile(RectF{tx, y, tile_w, tile_h}, it.hit_id, it.label,
                     it.value.empty() ? (it.active ? "On" : "Off") : it.value,
                     it.active, -1, it.icon);
        }
        y += tile_h + tile_gap;
      }
      y += 10.0f - tile_gap;
    }

    // 3) Brightness (software dimming overlay)
    if (y + 40.0f < r.y + r.height - footer_reserve) {
      const RectF sc{pad_x, y, inner_w, 36.0f};
      card_frame(sc, st.border);
      slider_row(sc.x + 8.0f, sc.y + 18.0f, sc.width - 16.0f,
                 "slider-brightness", m.quick.brightness_percent, false, false);
      y += 46.0f;
    }

    // 4) Optional configured shelf/transformer cards
    for (const auto &rc : m.rail) {
      if (rc.kind == RailCardKind::Morphed) continue;
      const float h = card_height(rc);
      if (y + h > r.y + r.height - footer_reserve) break;
      rail_card(RectF{pad_x, y, inner_w, h}, rc);
      y += h + 10.0f;
    }

    // 5) Notification Center with "Clear all"
    const float max_notif_bottom = r.y + r.height - footer_reserve - 6.0f;
    if (y + 48.0f <= max_notif_bottom) {
      text(pad_x + 2.0f, y + 8.0f, "NOTIFICATIONS", 9.5f, st.muted_fg, 700);
      if (!m.notifications.empty()) {
        const float cw = text_width("Clear all", 10.0f, 700) + 14.0f;
        chip(pad_x + inner_w - cw, y + 8.0f, cw, 19.0f,
             "btn-clear-notifications", "Clear all", st.surface_low_bg, st.fg,
             true, 700, "Clear all notifications");
      }
      y += 22.0f;

      if (m.notifications.empty()) {
        const RectF empty_r{pad_x, y, inner_w, 44.0f};
        c.fill_rect(empty_r, Radii{6, 6, 6, 6},
                    with_alpha(st.surface_low_bg, 0.8f));
        c.draw_borders(empty_r,
                       uniform_border(1.0f, st.border, Radii{6, 6, 6, 6}));
        text_centered(empty_r, "No new notifications", 10.5f, st.muted_fg, 500);
        y += 50.0f;
      } else {
        for (const auto &n : m.notifications) {
          const float nh = 48.0f;
          if (y + nh > max_notif_bottom) break;
          const RectF nr{pad_x, y, inner_w, nh};
          card_frame(nr, st.border);
          c.fill_rect(RectF{nr.x, nr.y, 2.5f, nr.height}, Radii{6, 0, 0, 6},
                      st.accent);
          float tx = nr.x + 10.0f;
          if (const ImageId ic = load_app_icon(n.app_id, 14); ic != 0) {
            c.draw_image(ic, RectF{tx, nr.y + 9.0f, 14.0f, 14.0f},
                         Radii{2, 2, 2, 2}, 1.0f);
            tx += 18.0f;
          }
          text(tx, nr.y + 15.0f, n.title, 10.5f, st.fg, 700,
               nr.width - (tx - nr.x) - 54.0f);
          text(nr.x + nr.width - 50.0f, nr.y + 15.0f, n.time_label, 9.0f,
               st.muted_fg, 600);
          text(nr.x + 10.0f, nr.y + 33.0f, n.body, 10.5f, st.muted_fg, 500,
               nr.width - 28.0f);

          const std::string did = "dismiss-notif-" + std::to_string(n.id);
          const RectF dr{nr.x + nr.width - 20.0f, nr.y + 6.0f, 16.0f, 16.0f};
          if (is_hover(did)) c.fill_rect(dr, Radii{3, 3, 3, 3}, st.close_bg);
          icon_close(dr, is_hover(did) ? st.close_fg : st.muted_fg);
          add_hit(dr, did, "Dismiss notification");
          y += nh + 6.0f;
        }
      }
    }

    // 6) Bottom Clock Widget & Optional + Widget Picker
    float bottom_y = r.y + r.height - 10.0f;
    if (!m.widget_catalog.empty()) {
      const float btn_cy = bottom_y - 13.0f;
      if (m.widget_picker_open) {
        const float ph =
            36.0f + 32.0f * static_cast<float>(m.widget_catalog.size());
        const RectF pr{pad_x, std::max(r.y + 10.0f, btn_cy - 18.0f - ph),
                       inner_w, ph};
        card_frame(pr, st.accent);
        text(pr.x + 10.0f, pr.y + 18.0f, "Add Widget", 12.0f, st.fg, 700);
        float iy = pr.y + 34.0f;
        for (const auto &wc : m.widget_catalog) {
          if (wc.added) {
            chip(pr.x + 10.0f, iy + 12.0f, pr.width - 20.0f, 26.0f, "",
                 "✓ " + wc.name, st.surface_low_bg, st.muted_fg, false, 600);
          } else {
            const std::string wid = "add-widget-" + wc.app_id;
            chip(pr.x + 10.0f, iy + 12.0f, pr.width - 20.0f, 26.0f, wid,
                 "+ " + wc.name, st.surface_low_bg, st.fg, true, 700,
                 "Add " + wc.name);
          }
          iy += 30.0f;
        }
      }
      chip(pad_x, btn_cy, inner_w, 26.0f, "btn-toggle-widget-picker",
           m.widget_picker_open ? "Close Picker" : "+ Widget",
           m.widget_picker_open ? st.accent : st.card_bg,
           m.widget_picker_open ? on_accent() : st.fg, true, 700,
           "Toggle widget catalog", m.widget_picker_open);
    }

  }

  // ---- Topmost Global Search & Launcher Overlay (Ctrl+K) ------------------

  void search_overlay(float W, float H) {
    // Translucent dark backdrop scrim (click outside closes)
    const RectF full{0.0f, 0.0f, W, H};
    c.fill_rect(full, {}, Color{6, 9, 14, 150});
    add_hit(full, "search-scrim", "Close search");

    const float mw = std::min(540.0f, std::max(300.0f, W - 40.0f));
    const std::size_t n_res = m.search_results.size();
    const float row_h = 42.0f;
    const float body_h =
        n_res == 0 ? 64.0f : (static_cast<float>(n_res) * row_h + 10.0f);
    const float mh = 54.0f + body_h + 32.0f;
    const float mx = (W - mw) * 0.5f;
    const float my = std::max(52.0f, H * 0.16f);
    const RectF modal{mx, my, mw, mh};
    const Radii mrad{12.0f, 12.0f, 12.0f, 12.0f};

    c.draw_box_shadow(
        BoxShadow{modal, mrad, 0, 14, 38, 0, Color{0, 0, 0, 175}, false});
    c.fill_rect(modal, mrad, st.shell_bg);
    c.draw_borders(modal, uniform_border(1.5f, with_alpha(st.accent, 0.75f), mrad));
    // Block scrim clicks inside modal card
    add_hit(modal, "search-modal-card", "Global Search");

    // Input header
    const float icy = modal.y + 27.0f;
    icon_search(modal.x + 22.0f, icy, st.accent);
    const std::string q_display =
        m.search_query.empty() ? "Type an app, widget, workspace, or action…"
                               : (m.search_query + "|");
    text(modal.x + 40.0f, icy, q_display, 13.0f,
         m.search_query.empty() ? st.muted_fg : st.fg,
         m.search_query.empty() ? 500 : 700, modal.width - 110.0f);

    if (!m.search_query.empty()) {
      chip(modal.x + modal.width - 78.0f, icy, 22.0f, 20.0f, "search-clear",
           "x", st.card_bg, st.muted_fg, true, 700, "Clear query");
    }
    kbd_pill(modal.x + modal.width - 46.0f, icy, "Esc");
    c.fill_rect(RectF{modal.x, modal.y + 53.0f, modal.width, 1.0f}, {}, st.border);

    // Results list
    float ry = modal.y + 59.0f;
    if (m.search_results.empty()) {
      text_centered(RectF{modal.x, ry, modal.width, 54.0f},
                    "No matching apps or commands", 12.0f, st.muted_fg, 600);
    } else {
      for (std::size_t i = 0; i < n_res; ++i) {
        const auto &res = m.search_results[i];
        const bool sel = (i == m.search_selected);
        const std::string hid = "search-hit-" + std::to_string(i);
        const RectF rr{modal.x + 8.0f, ry, modal.width - 16.0f, row_h - 3.0f};
        const Radii rrad{7.0f, 7.0f, 7.0f, 7.0f};
        Color rbg = sel ? mix(st.card_bg, st.accent, 0.16f)
                        : (is_hover(hid) ? st.card_bg : Color{0, 0, 0, 0});
        if (!rbg.is_transparent()) c.fill_rect(rr, rrad, rbg);
        if (sel) {
          c.draw_borders(rr, uniform_border(1.0f, with_alpha(st.accent, 0.7f), rrad));
        }

        float tx = rr.x + 12.0f;
        const float rcy = rr.y + rr.height * 0.5f;
        if (const ImageId ic = load_app_icon(res.app_id, 18); ic != 0) {
          c.draw_image(ic, RectF{tx, rcy - 9.0f, 18.0f, 18.0f},
                       Radii{3, 3, 3, 3}, 1.0f);
          tx += 26.0f;
        } else {
          c.fill_rect(RectF{tx + 3.0f, rcy - 3.5f, 7.0f, 7.0f},
                      Radii{3.5f, 3.5f, 3.5f, 3.5f},
                      sel ? st.accent : st.muted_fg);
          tx += 20.0f;
        }

        text(tx, rr.y + 13.0f, res.title, 12.0f, st.fg, 700, rr.width - 160.0f);
        text(tx, rr.y + 27.0f, res.subtitle, 10.0f, st.muted_fg, 500,
             rr.width - 160.0f);

        float bx = rr.x + rr.width - 10.0f;
        {
          const float bw = text_width(res.badge, 9.0f, 700) + 12.0f;
          bx -= bw;
          const RectF br{bx, rcy - 8.5f, bw, 17.0f};
          c.fill_rect(br, Radii{3.5f, 3.5f, 3.5f, 3.5f}, st.surface_low_bg);
          c.draw_borders(br, uniform_border(1.0f, st.border,
                                            Radii{3.5f, 3.5f, 3.5f, 3.5f}));
          text_centered(br, res.badge, 9.0f, st.muted_fg, 700);
          bx -= 6.0f;
        }
        if (res.running || res.on_desktop) {
          const std::string st_lbl = res.running ? "Running" : "On desktop";
          const Color scol = res.running ? ok_col() : st.accent;
          const float sw = text_width(st_lbl, 9.0f, 700) + 12.0f;
          bx -= sw;
          const RectF sr{bx, rcy - 8.5f, sw, 17.0f};
          c.fill_rect(sr, Radii{8.5f, 8.5f, 8.5f, 8.5f}, with_alpha(scol, 0.16f));
          text_centered(sr, st_lbl, 9.0f, scol, 700);
        }

        add_hit(rr, hid, res.title, sel);
        ry += row_h;
      }
    }

    // Shortcut footer
    const float fy = modal.y + modal.height - 30.0f;
    c.fill_rect(RectF{modal.x, fy, modal.width, 1.0f}, {}, st.border);
    const float fcy = fy + 15.0f;
    float fx = modal.x + 14.0f;
    kbd_pill(fx, fcy, "↑↓");
    fx += text_width("↑↓", 9.5f, 700) + 15.0f;
    text(fx, fcy, "Select", 10.0f, st.muted_fg, 600);
    fx += text_width("Select", 10.0f, 600) + 14.0f;

    kbd_pill(fx, fcy, "Enter");
    fx += text_width("Enter", 9.5f, 700) + 15.0f;
    text(fx, fcy, "Open", 10.0f, st.muted_fg, 600);
    fx += text_width("Open", 10.0f, 600) + 14.0f;

    kbd_pill(fx, fcy, "Alt+Enter");
    fx += text_width("Alt+Enter", 9.5f, 700) + 15.0f;
    text(fx, fcy, "Pin to desktop", 10.0f, st.muted_fg, 600);
  }
};

// ---------------------------------------------------------------------------

ShellSurfaceContent::ShellSurfaceContent(FontEngine &fonts,
                                         ResourceStore *shared_resources)
    : m_Fonts(fonts), m_SharedResources(shared_resources) {
  m_Snapshot = std::make_shared<objects::PresentationSnapshot>();
}

void ShellSurfaceContent::set_model(std::shared_ptr<const ShellModel> model) {
  std::lock_guard lock(m_ModelMutex);
  m_Model = std::move(model);
}

void ShellSurfaceContent::set_viewport(std::uint32_t w, std::uint32_t h, float) {
  m_W = static_cast<float>(w);
  m_H = static_cast<float>(h);
}

bool ShellSurfaceContent::has_modal_overlay() const {
  std::lock_guard lock(m_ModelMutex);
  return m_Model && m_Model->search_open;
}

std::vector<ShellHitInfo> ShellSurfaceContent::hits() const {
  return m_Hits;
}

std::shared_ptr<const objects::PresentationSnapshot>
ShellSurfaceContent::presentation_snapshot() {
  return m_Snapshot;
}

void ShellSurfaceContent::paint(ICanvas2D &canvas, RectF dst, Radii) {
  std::shared_ptr<const ShellModel> model;
  {
    std::lock_guard lock(m_ModelMutex);
    model = m_Model;
  }
  if (!model || dst.empty()) return;

  m_W = dst.width;
  m_H = dst.height;
  m_BaseHits.clear();
  auto snap = std::make_shared<objects::PresentationSnapshot>();
  snap->generation = ++m_SnapGen;

  const ShellModel &m = *model;
  const float rail_w = m.rail_width;
  Painter p{canvas, m_Fonts, m_SharedResources, m, m.style, m_BaseHits,
            snap.get(), m_Hover, m_Pressed, {}, std::nullopt};

  canvas.save();
  canvas.clip_rect(dst);
  canvas.concat_transform(Transform2D{1, 0, 0, 1, dst.x, dst.y});

  // 1) Monolithic `┐` shell frame
  canvas.fill_rect(RectF{0, 0, m_W, m_H}, {}, m.style.shell_bg);

  // 2) Carved desktop stage with smooth concave inner corner
  const RectF stage{0, m.top_height, m_W - rail_w, m_H - m.top_height};
  const float R = m.style.inner_radius;
  const Radii stage_r{0, R, 0, 0};
  canvas.fill_rect(stage, stage_r, m.style.canvas_bg);

  // 2a) Optional desktop wallpaper
  if (!m.wallpaper_uri.empty() && m_SharedResources != nullptr) {
    if (const ImageId img_id = m_SharedResources->resolve_image(m.wallpaper_uri);
        img_id != 0) {
      const auto sw = static_cast<std::uint32_t>(
          std::max(1.0f, std::round(stage.width)));
      const auto sh = static_cast<std::uint32_t>(
          std::max(1.0f, std::round(stage.height)));
      if (const ImageBitmap *bmp =
              m_SharedResources->acquire_bitmap(img_id, sw, sh);
          bmp != nullptr && bmp->valid()) {
        const ImageId cid = img_id | kSharedImageBit;
        canvas.upload_image(cid, *bmp);
        RectF img_dst = stage;
        const float iw = static_cast<float>(bmp->width);
        const float ih = static_cast<float>(bmp->height);
        if (m.wallpaper_fit == "contain" && iw > 0.0f && ih > 0.0f) {
          const float scale = std::min(stage.width / iw, stage.height / ih);
          const float dw = iw * scale;
          const float dh = ih * scale;
          img_dst = RectF{stage.x + (stage.width - dw) * 0.5f,
                          stage.y + (stage.height - dh) * 0.5f, dw, dh};
        } else if (m.wallpaper_fit != "stretch" && iw > 0.0f && ih > 0.0f) {
          const float scale = std::max(stage.width / iw, stage.height / ih);
          const float dw = iw * scale;
          const float dh = ih * scale;
          img_dst = RectF{stage.x + (stage.width - dw) * 0.5f,
                          stage.y + (stage.height - dh) * 0.5f, dw, dh};
        }
        canvas.save();
        canvas.clip_rect(stage, stage_r);
        canvas.draw_image(cid, img_dst, Radii{}, 1.0f);
        canvas.restore();
        if (R > 0.0f) {
          const float cr =
              std::min({R, stage.width * 0.5f, stage.height * 0.5f});
          canvas.fill_inverted_corner(
              RectF{stage.x + stage.width - cr, stage.y, cr, cr},
              Corner::TopRight, m.style.shell_bg);
        }
      }
    }
  }

  {
    objects::PresentationHitEntry de;
    de.element_id = "stage-wallpaper";
    de.bounds = objects::BoxF{stage.x, stage.y, stage.width, stage.height};
    de.accepted_drop_types = {"image/png", "image/jpeg", "image/svg+xml",
                              "giraffa/fs.file", "giraffa/dock-pin",
                              "giraffa/rail-widget"};
    snap->entries.push_back(std::move(de));
  }

  canvas.save();
  canvas.clip_rect(stage);
  {
    const RectF sr{stage.x - 1.0f, stage.y, stage.width + 1.0f,
                   stage.height + 1.0f};
    canvas.draw_borders(sr, uniform_border(1.0f, m.style.border, stage_r));
  }
  canvas.restore();

  canvas.save();
  canvas.clip_rect(stage, stage_r);
  p.stage_body(stage);
  canvas.restore();
  p.dock(stage);

  p.top_bar(m_W);
  p.rail(RectF{m_W - rail_w, m.top_height, rail_w, m_H - m.top_height});
  p.paint_pending_tooltip(m_W);

  canvas.restore();
  m_Hits = m_BaseHits;
  for (const auto &oh : m_OverlayHits) {
    m_Hits.push_back(oh);
  }
  m_Snapshot = std::move(snap);
}

void ShellSurfaceContent::paint_topmost_overlay(ICanvas2D &canvas) {
  std::shared_ptr<const ShellModel> model;
  {
    std::lock_guard lock(m_ModelMutex);
    model = m_Model;
  }
  m_OverlayHits.clear();
  if (!model || m_W <= 0.0f || m_H <= 0.0f) {
    m_Hits = m_BaseHits;
    return;
  }

  const ShellModel &m = *model;
  const RectF screen{0.0f, 0.0f, m_W, m_H};

  // Night Light warm amber filter
  if (m.quick.night_light) {
    canvas.fill_rect(screen, {}, Color{255, 168, 72, 24});
  }
  // Brightness dim overlay (100% = no dim, 15% = max comfortable dim)
  if (m.quick.brightness_percent < 99) {
    const float dim =
        std::clamp((100.0f - static_cast<float>(m.quick.brightness_percent)) /
                       100.0f,
                   0.0f, 0.85f) *
        0.58f;
    canvas.fill_rect(screen, {}, with_alpha(Color{0, 0, 0, 255}, dim));
  }

  if (m.search_open) {
    Painter p{canvas, m_Fonts, m_SharedResources, m, m.style, m_OverlayHits,
              nullptr, m_Hover, m_Pressed, {}, std::nullopt};
    p.search_overlay(m_W, m_H);
  }

  m_Hits = m_BaseHits;
  for (const auto &oh : m_OverlayHits) {
    m_Hits.push_back(oh);
  }
}

const ShellSurfaceContent::Hit *
ShellSurfaceContent::hit_at(float x, float y) const {
  for (auto it = m_Hits.rbegin(); it != m_Hits.rend(); ++it) {
    const auto &r = it->rect;
    if (x >= r.x && y >= r.y && x < r.x + r.width && y < r.y + r.height)
      return &*it;
  }
  return nullptr;
}

std::vector<SemanticUiEvent>
ShellSurfaceContent::on_pointer_move(float x, float y, std::uint32_t mods) {
  std::vector<SemanticUiEvent> out;
  const Hit *h = hit_at(x, y);
  m_Hover = h ? h->id : std::string{};

  // Live slider dragging (brightness)
  if (m_Pressed == "slider-brightness") {
    for (auto it = m_Hits.rbegin(); it != m_Hits.rend(); ++it) {
      if (it->id == m_Pressed) {
        const int pct = compute_slider_pct(*it, x, true);
        if (pct != m_LastSliderPct) {
          m_LastSliderPct = pct;
          SemanticUiEvent ev;
          ev.kind = protocol::UiEventKind::Click;
          ev.target_id = std::string("set-brightness-") +
                         std::to_string(pct);
          ev.local_x = x;
          ev.local_y = y;
          ev.modifiers = mods;
          out.push_back(std::move(ev));
        }
        break;
      }
    }
  }
  return out;
}

std::vector<SemanticUiEvent>
ShellSurfaceContent::on_pointer_button(std::uint32_t button, bool pressed_btn,
                                       float x, float y, std::uint32_t mods) {
  std::vector<SemanticUiEvent> out;
  const bool is_left =
      (button == static_cast<std::uint32_t>(input::MouseButton::Left));
  const bool is_right =
      (button == static_cast<std::uint32_t>(input::MouseButton::Right));
  if (!is_left && !is_right) return out;
  const Hit *h = hit_at(x, y);
  if (is_right) {
    if (!pressed_btn && h && h->id.starts_with("launch-")) {
      SemanticUiEvent ev;
      ev.kind = protocol::UiEventKind::Click;
      ev.target_id = "unpin-" + h->id.substr(7);
      ev.local_x = x;
      ev.local_y = y;
      ev.modifiers = mods;
      out.push_back(std::move(ev));
    }
    return out;
  }
  if (pressed_btn) {
    m_Pressed = h ? h->id : std::string{};
    m_LastSliderPct = -1;
    if (h && h->id == "slider-brightness") {
      const int pct = compute_slider_pct(*h, x, true);
      m_LastSliderPct = pct;
      SemanticUiEvent ev;
      ev.kind = protocol::UiEventKind::Click;
      ev.target_id = "set-brightness-" + std::to_string(pct);
      ev.local_x = x;
      ev.local_y = y;
      ev.modifiers = mods;
      out.push_back(std::move(ev));
    }
  } else {
    if (h && !m_Pressed.empty() && h->id == m_Pressed &&
        h->id != "slider-brightness" &&
        h->id != "search-modal-card") {
      SemanticUiEvent ev;
      ev.kind = protocol::UiEventKind::Click;
      ev.target_id = h->id;
      ev.local_x = x;
      ev.local_y = y;
      ev.modifiers = mods;
      out.push_back(std::move(ev));
    }
    m_Pressed.clear();
    m_LastSliderPct = -1;
  }
  return out;
}

std::vector<SemanticUiEvent> ShellSurfaceContent::on_pointer_leave() {
  m_Hover.clear();
  m_Pressed.clear();
  m_LastSliderPct = -1;
  return {};
}

} // namespace giraffa::raster
