#include <giraffa/raster/window_chrome.hxx>

#include <giraffa/raster/shell_surface.hxx> // parse_hex_color / ShellStyle

#include <algorithm>
#include <cmath>

namespace giraffa::raster {

namespace {

Color mix(Color a, Color b, float t) {
  auto m = [t](std::uint8_t x, std::uint8_t y) {
    return static_cast<std::uint8_t>(x + (y - x) * t);
  };
  return Color{m(a.r, b.r), m(a.g, b.g), m(a.b, b.b), m(a.a, b.a)};
}

Color alpha(Color c, float a) {
  c.a = static_cast<std::uint8_t>(std::clamp(a, 0.0f, 1.0f) * 255.0f);
  return c;
}

std::string lang_tag(std::string_view uri) {
  if (const auto s = uri.rfind('/'); s != std::string_view::npos) uri = uri.substr(s + 1);
  if (const auto d = uri.find('.'); d != std::string_view::npos) uri = uri.substr(0, d);
  return std::string(uri);
}

Radii rr(float r) { return Radii{r, r, r, r}; }

constexpr float kWidgetGap = 6.0f;

} // namespace

WindowChrome::WindowChrome(FontEngine &fonts) : m_Fonts(fonts) {
  m_Snapshot = std::make_shared<objects::PresentationSnapshot>();
}

void WindowChrome::set_locale(const i18n::LocaleId &locale) {
  m_Translator.set_locale(locale);
  rerun_layout();
}

void WindowChrome::rerun_layout() {
  if (m_W <= 0) return;
  const auto src = m_SrcWidgets;
  const auto theme = m_Theme;
  const auto state = m_State;
  (void)relayout(theme, state, src, static_cast<std::uint32_t>(m_W),
                 static_cast<std::uint32_t>(m_H));
}

bool WindowChrome::register_catalog(std::string_view uri,
                                    std::span<const std::uint8_t> bytes) {
  const bool ok = m_Translator.register_catalog_memory(lang_tag(uri), bytes);
  if (ok) set_locale(m_Translator.locale());
  return ok;
}

bool WindowChrome::update_presentation_state(std::string_view uri, bool stale,
                                             std::string_view new_label) {
  bool hit = false;
  for (auto &w : m_SrcWidgets) {
    if (w.presentation && w.presentation->object_uri == uri) {
      w.presentation->stale = stale;
      if (!new_label.empty()) w.presentation->label = std::string(new_label);
      hit = true;
    }
  }
  if (hit) rerun_layout();
  return hit;
}

float WindowChrome::text_w(std::string_view t, float size, int weight) const {
  FontSpec spec;
  spec.family = m_Fonts.default_family();
  spec.size_px = size;
  spec.weight = weight;
  return m_Fonts.measure_text(const_cast<FontEngine &>(m_Fonts).resolve_font(spec), t);
}

void WindowChrome::draw_text(ICanvas2D &c, float x, float cy, std::string_view t,
                             float size, Color col, int weight, float max_w,
                             bool strike) const {
  if (t.empty() || max_w < 4.0f) return;
  FontSpec spec;
  spec.family = m_Fonts.default_family();
  spec.size_px = size;
  spec.weight = weight;
  auto &fe = const_cast<FontEngine &>(m_Fonts);
  const FontId f = fe.resolve_font(spec);
  const FontMetrics fm = fe.get_metrics(f);
  std::string s(t);
  if (fe.measure_text(f, s) > max_w) {
    while (!s.empty()) {
      s.pop_back();
      while (!s.empty() && (static_cast<unsigned char>(s.back()) & 0xC0) == 0x80) s.pop_back();
      if (fe.measure_text(f, s + "\xE2\x80\xA6") <= max_w) { s += "\xE2\x80\xA6"; break; }
    }
  }
  TextDrawParams p;
  p.font_id = f;
  p.font_size = size;
  p.color = col;
  p.text = s;
  p.line_through = strike;
  p.bounds = RectF{x, cy - fm.height * 0.5f, fe.measure_text(f, s), fm.height};
  p.baseline_y = cy + (fm.ascent - fm.descent) * 0.5f;
  c.draw_text(p);
}

ChromeLayout WindowChrome::relayout(const WindowTheme &theme,
                                    const WindowFrameState &state,
                                    std::span<const objects::LiveWidget> widgets,
                                    std::uint32_t width, std::uint32_t height) {
  m_SrcWidgets.assign(widgets.begin(), widgets.end());
  m_Theme = theme;
  m_W = static_cast<float>(std::max<std::uint32_t>(1, width));
  m_H = static_cast<float>(std::max<std::uint32_t>(1, height));
  m_Title = std::string(state.title);
  m_AppId = std::string(state.app_id);
  m_State = state;
  m_State.title = m_Title;
  m_State.app_id = m_AppId;

  m_Classes = state.focused ? "focused" : "inactive";
  if (state.maximized) m_Classes += " maximized";
  if (state.is_wayland_client) m_Classes += " wayland-client";
  if (!m_AppId.empty()) m_Classes += " app-" + m_AppId;

  m_Widgets.clear();
  for (const auto &w : widgets) {
    WidgetBox b;
    b.w = w;
    b.text = w.label.empty() ? w.widget_id : w.label;
    if (!w.i18n_key.empty()) b.text = m_Translator.translate(w.i18n_key, b.text);
    b.stale = w.presentation && w.presentation->stale;
    m_Widgets.push_back(std::move(b));
  }

  const bool max = state.maximized;
  const float bw = max ? 0.0f : 1.0f; // outer border
  ChromeLayout out;

  auto widget_w = [&](const WidgetBox &b) {
    float w = text_w(b.text, 11.0f, 600) + 16.0f;
    if (!b.w.badge_text.empty()) w += text_w(b.w.badge_text, 9.0f, 700) + 10.0f;
    return w;
  };

  if (theme.layout == ChromeLayoutKind::SideBar) {
    const float sw = theme.sidebar_width;
    const float b2 = max ? 0.0f : 2.0f;
    m_Titlebar = RectF{b2, b2, sw, m_H - 2 * b2};
    m_Handle = RectF{b2 + 8, b2 + 8, 24, 24};
    const float by = m_H - b2 - 34;
    m_Max = RectF{b2 + 8, by, (sw - 24) * 0.5f, 26};
    m_Close = RectF{b2 + 16 + m_Max.width, by, m_Max.width, 26};
    float y = b2 + 44;
    m_TitleX = b2 + 10;
    y += 22; // title row
    for (auto &b : m_Widgets) {
      b.rect = RectF{b2 + 8, y, sw - 16, 26};
      y += 32;
    }
    m_Client = RectF{b2 + sw, b2, std::max(1.0f, m_W - b2 * 2 - sw),
                     std::max(1.0f, m_H - b2 * 2)};
    out.client_radius = max ? Radii{} : theme.client_clip_radius;
  } else {
    const float th = static_cast<float>(theme.titlebar_height);
    m_Titlebar = RectF{bw, bw, m_W - 2 * bw, th};
    const float btn_w = th + 2.0f;
    m_Close = RectF{m_W - bw - btn_w, bw, btn_w, th};
    m_Max = RectF{m_Close.x - btn_w, bw, btn_w, th};
    const float hs = std::min(24.0f, th - 6.0f);
    m_Handle = RectF{bw + 8.0f, bw + (th - hs) * 0.5f, hs, hs};

    const float chip_h = std::max(18.0f, th - 10.0f);
    const float cy = bw + th * 0.5f;
    float x = m_Handle.x + m_Handle.width + 8.0f;
    for (auto &b : m_Widgets) {
      if (b.w.slot != 0) continue;
      const float w = widget_w(b);
      b.rect = RectF{x, cy - chip_h * 0.5f, w, chip_h};
      x += w + kWidgetGap;
    }
    m_PrimaryW = std::max(x + 6.0f, m_Handle.x + m_Handle.width + 20.0f) - bw;
    const float slant = th * 0.45f;
    m_TitleX = bw + m_PrimaryW + slant + 12.0f;
    float tx = m_TitleX + text_w(m_Title, 12.0f, 700) + 12.0f;
    for (auto &b : m_Widgets) {
      if (b.w.slot != 1) continue;
      const float w = widget_w(b);
      b.rect = RectF{tx, cy - chip_h * 0.5f, w, chip_h};
      tx += w + kWidgetGap;
    }
    float rx = m_Max.x - 8.0f;
    for (auto it = m_Widgets.rbegin(); it != m_Widgets.rend(); ++it) {
      if (it->w.slot != 2) continue;
      const float w = widget_w(*it);
      rx -= w;
      it->rect = RectF{rx, cy - chip_h * 0.5f, w, chip_h};
      rx -= kWidgetGap;
    }
    m_Client = RectF{bw, bw + th, std::max(1.0f, m_W - 2 * bw),
                     std::max(1.0f, m_H - 2 * bw - th)};
    out.client_radius = max ? Radii{} : theme.client_clip_radius;
  }

  out.client_viewport = m_Client;
  build_snapshot();
  return out;
}

void WindowChrome::build_snapshot() {
  auto snap = std::make_shared<objects::PresentationSnapshot>();
  snap->generation = ++m_Gen;
  for (const auto &b : m_Widgets) {
    objects::PresentationHitEntry e;
    e.element_id = "wm-widget-" + b.w.widget_id;
    e.titlebar_widget_id = b.w.widget_id;
    e.bounds = objects::BoxF{b.rect.x, b.rect.y, b.rect.width, b.rect.height};
    e.presentation = b.w.presentation;
    e.accepted_drop_types = b.w.accepted_drop_types;
    snap->entries.push_back(std::move(e));
  }
  m_Snapshot = std::move(snap);
}

RectF WindowChrome::element_rect(std::string_view id) const {
  if (!id.empty() && id.front() == '#') id.remove_prefix(1);
  if (id == "wm-app-handle") return m_Handle;
  if (id == "wm-btn-maximize") return m_Max;
  if (id == "wm-btn-close") return m_Close;
  if (id == "wm-titlebar") return m_Titlebar;
  if (id == "client-viewport") return m_Client;
  if (id.starts_with("wm-widget-")) {
    const auto wid = id.substr(10);
    for (const auto &b : m_Widgets)
      if (b.w.widget_id == wid) return b.rect;
  }
  return {};
}

std::string WindowChrome::widget_text(std::string_view widget_id) const {
  for (const auto &b : m_Widgets)
    if (b.w.widget_id == widget_id) return b.text;
  return {};
}

void WindowChrome::paint(ICanvas2D &c) const {
  const auto &tk = m_Theme.tokens;
  const ShellStyle st = ShellStyle::from_tokens(tk);
  const config::AppHeaderColors &ac = tk.colors_for_app(m_AppId);
  const bool focus = m_State.focused;
  const bool max = m_State.maximized;

  auto app_col = [&](const std::string &hex, Color fb) {
    Color col = parse_hex_color(hex, fb);
    // Unfocused: soft muted, not gray — keeps the app recognisable.
    return focus ? col : mix(col, st.card_bg, 0.55f);
  };
  const Color primary_bg = app_col(ac.primary_bg, {0xEA, 0xD3, 0x9C, 255});
  const Color primary_fg = parse_hex_color(ac.primary_fg, {0x2B, 0x23, 0x12, 255});
  const Color slash_bg = app_col(ac.slash_bg, {0xB4, 0xC8, 0xDF, 255});
  const Color sec_bg = app_col(ac.secondary_bg, {0x77, 0x98, 0xBD, 255});
  const Color sec_fg = parse_hex_color(ac.secondary_fg, {0xF6, 0xF9, 0xFC, 255});

  const float R = max ? 0.0f : m_Theme.frame_radius;
  const RectF frame{0, 0, m_W, m_H};

  if (!max)
    c.draw_box_shadow(BoxShadow{frame, rr(R), 0, focus ? 8.0f : 4.0f,
                                focus ? 26.0f : 14.0f, 0, Color{0, 0, 0, static_cast<std::uint8_t>(focus ? 120 : 70)}, false});
  c.fill_rect(frame, rr(R), st.card_bg);

  auto buttons = [&](float y, float h, bool rounded_last) {
    (void)rounded_last;
    const Color mb = focus ? st.max_bg : mix(st.max_bg, st.card_bg, 0.55f);
    const Color cb = focus ? st.close_bg : mix(st.close_bg, st.card_bg, 0.55f);
    c.fill_rect(RectF{m_Max.x, y, m_Max.width, h}, {}, mb);
    c.fill_rect(RectF{m_Close.x, y, m_Close.width, h}, {}, cb);
    auto line = [&](float x0, float y0, float x1, float y1, Color col) {
      const float dx = x1 - x0, dy = y1 - y0, len = std::sqrt(dx * dx + dy * dy);
      if (len < 0.01f) return;
      c.save();
      c.concat_transform(Transform2D{dx / len, dy / len, -dy / len, dx / len, x0, y0});
      c.fill_rect(RectF{-0.9f, -0.9f, len + 1.8f, 1.8f}, rr(0.9f), col);
      c.restore();
    };
    const float d = 4.2f;
    {  // ⤢
      const float cx = m_Max.x + m_Max.width * 0.5f, cy = y + h * 0.5f;
      line(cx - d, cy + d, cx + d, cy - d, st.max_fg);
      line(cx + d, cy - d, cx + d - 4, cy - d, st.max_fg);
      line(cx + d, cy - d, cx + d, cy - d + 4, st.max_fg);
      line(cx - d, cy + d, cx - d + 4, cy + d, st.max_fg);
      line(cx - d, cy + d, cx - d, cy + d - 4, st.max_fg);
    }
    {  // ✕
      const float cx = m_Close.x + m_Close.width * 0.5f, cy = y + h * 0.5f;
      line(cx - d, cy - d, cx + d, cy + d, st.close_fg);
      line(cx - d, cy + d, cx + d, cy - d, st.close_fg);
    }
  };

  auto handle_icon = [&](RectF r, Color fg) {
    c.fill_rect(r, rr(6), alpha(Color{0, 0, 0, 255}, 0.14f));
    const float x = r.x + r.width * 0.5f - 6.5f, y = r.y + r.height * 0.5f - 4.5f;
    c.fill_rect(RectF{x, y, 5.5f, 3.0f}, Radii{1.5f, 1.5f, 0, 0}, fg);
    c.fill_rect(RectF{x, y + 2.0f, 13.0f, 8.0f}, rr(1.8f), fg);
  };

  auto chips = [&](Color fg, Color bg_tint, int only_slot) {
    for (const auto &b : m_Widgets) {
      if (only_slot >= 0 && b.w.slot != only_slot) continue;
      Color bg = b.w.toggled ? alpha(Color{255, 255, 255, 255}, 0.30f) : bg_tint;
      if (!b.w.enabled) bg = alpha(bg, 0.4f);
      c.fill_rect(b.rect, rr(b.rect.height * 0.3f), bg);
      Color tc = b.w.enabled ? fg : alpha(fg, 0.5f);
      const float pad = 8.0f;
      float tw = b.rect.width - 2 * pad;
      float bx = b.rect.x + b.rect.width - pad;
      if (!b.w.badge_text.empty()) {
        const float bwid = text_w(b.w.badge_text, 9.0f, 700) + 8.0f;
        const RectF br{b.rect.x + b.rect.width - bwid - 4.0f,
                       b.rect.y + b.rect.height * 0.5f - 7.0f, bwid, 14.0f};
        c.fill_rect(br, rr(7), st.accent);
        draw_text(c, br.x + 4.0f, br.y + 7.0f, b.w.badge_text, 9.0f, st.fg, 700, bwid);
        tw -= bwid + 2.0f;
        (void)bx;
      }
      draw_text(c, b.rect.x + pad, b.rect.y + b.rect.height * 0.5f, b.text, 11.0f,
                tc, 600, tw, b.stale);
    }
  };

  if (m_Theme.layout == ChromeLayoutKind::SideBar) {
    c.save();
    c.clip_rect(frame, rr(R));
    LinearGradient g;
    g.x0 = 0; g.y0 = 0; g.x1 = 0; g.y1 = m_H;
    g.stops = {{0.0f, mix(sec_bg, st.shell_bg, 0.35f)}, {1.0f, st.shell_bg}};
    c.fill_linear_gradient(m_Titlebar, {}, g);
    c.fill_rect(RectF{m_Titlebar.x + m_Titlebar.width - 1, m_Titlebar.y, 1, m_Titlebar.height}, {}, st.border);
    handle_icon(m_Handle, primary_fg);
    draw_text(c, m_TitleX, m_Handle.y + m_Handle.height + 14.0f, m_Title, 12.0f, sec_fg, 700,
              m_Theme.sidebar_width - 20.0f);
    chips(sec_fg, alpha(Color{0, 0, 0, 255}, 0.22f), -1);
    buttons(m_Max.y, m_Max.height, true);
    c.restore();
  } else {
    const float th = m_Titlebar.height;
    const float slant = th * 0.45f;
    c.save();
    c.clip_rect(m_Titlebar, Radii{max ? 0.0f : R - 1.0f, max ? 0.0f : R - 1.0f, 0, 0});
    c.fill_rect(m_Titlebar, {}, sec_bg);
    auto para = [&](float left, float w, Color col) {
      c.save();
      c.concat_transform(Transform2D{1, 0, slant / th, 1, left, m_Titlebar.y});
      c.fill_rect(RectF{0, 0, w, th}, {}, col);
      c.restore();
    };
    const float pw = m_PrimaryW;
    para(m_Titlebar.x - slant, pw + slant + 8.0f, slash_bg);
    para(m_Titlebar.x - slant, pw + slant, primary_bg);
    handle_icon(m_Handle, primary_fg);
    chips(primary_fg, alpha(Color{0, 0, 0, 255}, 0.12f), 0);
    draw_text(c, m_TitleX, m_Titlebar.y + th * 0.5f, m_Title, 12.0f, sec_fg, 700,
              std::max(10.0f, m_Max.x - m_TitleX - 8.0f));
    // slot 1/2 widgets use secondary colors
    for (const auto &b : m_Widgets) {
      if (b.w.slot == 0) continue;
      c.fill_rect(b.rect, rr(b.rect.height * 0.3f), alpha(Color{0, 0, 0, 255}, 0.18f));
      draw_text(c, b.rect.x + 8.0f, b.rect.y + b.rect.height * 0.5f, b.text, 11.0f,
                b.w.enabled ? sec_fg : alpha(sec_fg, 0.5f), 600, b.rect.width - 16.0f, b.stale);
    }
    buttons(m_Titlebar.y, th, false);
    c.restore();
  }

  // outer border (accent when focused)
  c.draw_borders(frame, [&] {
    Borders b;
    const Color col = focus ? mix(st.border, sec_bg, 0.6f) : st.border;
    for (BorderEdge *e : {&b.top, &b.right, &b.bottom, &b.left}) {
      e->width = max ? 0.0f : (m_Theme.layout == ChromeLayoutKind::SideBar ? 2.0f : 1.0f);
      e->style = max ? BorderStyle::None : BorderStyle::Solid;
      e->color = col;
    }
    b.radius = rr(R);
    return b;
  }());
}

} // namespace giraffa::raster
