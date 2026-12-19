#include <giraffa/raster/window_chrome.hxx>

#include <giraffa/raster/shell_surface.hxx> // parse_hex_color / ShellStyle

#include <algorithm>
#include <cmath>

namespace giraffa::raster {

namespace {

Color mix(Color a, Color b, float t) {
  auto m = [t](std::uint8_t x, std::uint8_t y) {
    return static_cast<std::uint8_t>(std::clamp(x + (y - x) * t, 0.0f, 255.0f));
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

bool contains(RectF r, float x, float y) noexcept {
  return x >= r.x && y >= r.y && x < r.x + r.width && y < r.y + r.height;
}

constexpr float kWidgetGap = 4.0f;
constexpr ImageId kSharedImageBit = ImageId{1} << 63;

} // namespace

WindowChrome::WindowChrome(FontEngine &fonts, ResourceStore *shared_resources)
    : m_Fonts(fonts), m_SharedResources(shared_resources) {
  m_Snapshot = std::make_shared<objects::PresentationSnapshot>();
}

void WindowChrome::set_locale(const i18n::LocaleId &locale) {
  m_Translator.set_locale(locale);
  rerun_layout();
}

void WindowChrome::rerun_layout() {
  if (m_W <= 0) return;
  const auto src = m_SrcWidgets;
  const auto tabs = m_SrcTabs;
  const auto theme = m_Theme;
  auto state = m_State;
  state.tabs = tabs;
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

FontId WindowChrome::resolve_cached_font(float size, int weight) const {
  const int key = static_cast<int>(std::lround(size * 10.0f)) * 1000 + weight;
  if (auto it = m_FontCache.find(key); it != m_FontCache.end()) {
    return it->second;
  }
  FontSpec spec;
  spec.family = m_Fonts.default_family();
  spec.size_px = size;
  spec.weight = weight;
  const FontId id = const_cast<FontEngine &>(m_Fonts).resolve_font(spec);
  m_FontCache.emplace(key, id);
  return id;
}

float WindowChrome::text_w(std::string_view t, float size, int weight) const {
  return m_Fonts.measure_text(resolve_cached_font(size, weight), t);
}

void WindowChrome::draw_text(ICanvas2D &c, float x, float cy, std::string_view t,
                             float size, Color col, int weight, float max_w,
                             bool strike) const {
  if (t.empty() || max_w < 4.0f) return;
  const FontId f = resolve_cached_font(size, weight);
  const FontMetrics fm = m_Fonts.get_metrics(f);
  std::string s(t);
  if (m_Fonts.measure_text(f, s) > max_w) {
    while (!s.empty()) {
      s.pop_back();
      while (!s.empty() && (static_cast<unsigned char>(s.back()) & 0xC0) == 0x80) s.pop_back();
      if (m_Fonts.measure_text(f, s + "\xE2\x80\xA6") <= max_w) {
        s += "\xE2\x80\xA6";
        break;
      }
    }
  }
  TextDrawParams p;
  const FontId face = m_Fonts.face_id(f);
  p.font_id = face != 0 ? face : f;
  p.font_size = size;
  p.color = col;
  p.text = s;
  p.line_through = strike;
  p.bounds = RectF{x, cy - fm.height * 0.5f, m_Fonts.measure_text(f, s), fm.height};
  p.baseline_y = cy + (fm.ascent - fm.descent) * 0.5f;
  c.draw_text(p);
}

std::string WindowChrome::hit_test_control(float x, float y) const {
  if (contains(m_Close, x, y)) return "wm-btn-close";
  if (contains(m_Max, x, y)) return "wm-btn-maximize";
  if (contains(m_Min, x, y)) return "wm-btn-minimize";
  if (contains(m_Handle, x, y)) return "wm-app-handle";
  if (m_Tabs.size() > 1) {
    for (std::size_t i = 0; i < m_Tabs.size(); ++i) {
      if (contains(m_Tabs[i].rect, x, y)) return "wm-tab-" + std::to_string(i);
    }
  }
  for (auto it = m_Widgets.rbegin(); it != m_Widgets.rend(); ++it) {
    if (contains(it->rect, x, y)) return "wm-widget-" + it->w.widget_id;
  }
  return {};
}

std::optional<std::pair<std::size_t, std::uint64_t>>
WindowChrome::hit_test_tab(float x, float y) const noexcept {
  for (std::size_t i = 0; i < m_Tabs.size(); ++i) {
    if (contains(m_Tabs[i].rect, x, y)) {
      return std::pair<std::size_t, std::uint64_t>{i, m_Tabs[i].info.surface_id};
    }
  }
  return std::nullopt;
}

bool WindowChrome::on_pointer_move(float x, float y) {
  std::string next = hit_test_control(x, y);
  if (next == m_HoverId) return false;
  m_HoverId = std::move(next);
  return true;
}

bool WindowChrome::on_pointer_button(bool pressed, float x, float y) {
  std::string next_hover = hit_test_control(x, y);
  std::string next_pressed = pressed ? next_hover : std::string{};
  const bool changed = (next_hover != m_HoverId) || (next_pressed != m_PressedId);
  m_HoverId = std::move(next_hover);
  m_PressedId = std::move(next_pressed);
  return changed;
}

bool WindowChrome::on_pointer_leave() {
  if (m_HoverId.empty() && m_PressedId.empty()) return false;
  m_HoverId.clear();
  m_PressedId.clear();
  return true;
}

ChromeLayout WindowChrome::relayout(const WindowTheme &theme,
                                    const WindowFrameState &state,
                                    std::span<const objects::LiveWidget> widgets,
                                    std::uint32_t width, std::uint32_t height) {
  m_SrcWidgets.assign(widgets.begin(), widgets.end());
  m_SrcTabs.assign(state.tabs.begin(), state.tabs.end());
  m_Theme = theme;
  m_W = static_cast<float>(std::max<std::uint32_t>(1, width));
  m_H = static_cast<float>(std::max<std::uint32_t>(1, height));
  m_Title = std::string(state.title);
  m_AppId = std::string(state.app_id);
  m_State = state;
  m_State.title = m_Title;
  m_State.app_id = m_AppId;
  m_State.tabs = m_SrcTabs;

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
  const float bw = max ? 0.0f : 1.0f;
  ChromeLayout out;

  auto widget_w = [&](const WidgetBox &b) {
    float w = text_w(b.text, 11.0f, 700) + 14.0f;
    if (!b.w.badge_text.empty()) w += text_w(b.w.badge_text, 9.0f, 700) + 12.0f;
    return w;
  };

  m_Tabs.clear();
  const bool btns_left =
      (theme.buttons_position == WindowButtonsPosition::Left);

  if (theme.layout == ChromeLayoutKind::SideBar) {
    const float sw = theme.sidebar_width;
    const float b2 = max ? 0.0f : 1.0f;
    m_Titlebar = RectF{b2, b2, sw, m_H - 2 * b2};
    const float bw3 = std::max(12.0f, (sw - 24.0f) / 3.0f);
    if (btns_left) {
      const float by = b2 + 8.0f;
      m_Close = RectF{b2 + 8.0f, by, bw3, 24.0f};
      m_Min = RectF{m_Close.x + bw3 + 4.0f, by, bw3, 24.0f};
      m_Max = RectF{m_Min.x + bw3 + 4.0f, by, bw3, 24.0f};
      m_Handle = RectF{b2 + 8, b2 + 40, 22, 22};
    } else {
      m_Handle = RectF{b2 + 8, b2 + 8, 22, 22};
      const float by = m_H - b2 - 32;
      m_Min = RectF{b2 + 8.0f, by, bw3, 24.0f};
      m_Max = RectF{m_Min.x + bw3 + 4.0f, by, bw3, 24.0f};
      m_Close = RectF{m_Max.x + bw3 + 4.0f, by, bw3, 24.0f};
    }
    m_TitleX = b2 + 10;
    m_TitleMaxW = sw - 20.0f;
    float y = m_Handle.y + m_Handle.height + 32.0f;
    for (auto &b : m_Widgets) {
      b.rect = RectF{b2 + 8, y, sw - 16, 24};
      y += 28;
    }
    m_Client = RectF{b2 + sw, b2, std::max(1.0f, m_W - b2 * 2 - sw),
                     std::max(1.0f, m_H - b2 * 2)};
    out.client_radius = max ? Radii{} : theme.client_clip_radius;
  } else {
    const float th = static_cast<float>(theme.titlebar_height);
    m_Titlebar = RectF{bw, bw, m_W - 2 * bw, th};
    const bool aqua = (theme.tokens.buttons_style == "aqua");
    const float btn_w = aqua ? 21.0f : (th + 4.0f);
    const float btn_pad = aqua ? 7.0f : 0.0f;
    const float cy = bw + th * 0.5f;
    const float hs = std::min(18.0f, th - 10.0f);

    float tabs_start_x = bw;
    float rx = m_W - bw - 6.0f;
    if (btns_left) {
      m_Close = RectF{bw + btn_pad, bw, btn_w, th};
      m_Min = RectF{bw + btn_pad + btn_w, bw, btn_w, th};
      m_Max = RectF{bw + btn_pad + btn_w * 2.0f, bw, btn_w, th};
      tabs_start_x = bw + btn_pad * 2.0f + btn_w * 3.0f + 1.0f;
    } else {
      m_Close = RectF{m_W - bw - btn_pad - btn_w, bw, btn_w, th};
      m_Max = RectF{m_Close.x - btn_w, bw, btn_w, th};
      m_Min = RectF{m_Max.x - btn_w, bw, btn_w, th};
      rx = m_Min.x - btn_pad - 6.0f;
    }

    // Reserve space for slot 2 (right-aligned) widgets first so they stay pinned cleanly.
    const float chip_h = std::max(18.0f, th - 10.0f);
    for (auto it = m_Widgets.rbegin(); it != m_Widgets.rend(); ++it) {
      if (it->w.slot != 2) continue;
      const float w = widget_w(*it);
      rx -= w;
      it->rect = RectF{rx, cy - chip_h * 0.5f, w, chip_h};
      rx -= kWidgetGap;
    }

    // Prepare tab list (single synthetic tab when window is not grouped).
    std::vector<WindowTabInfo> effective_tabs = m_SrcTabs;
    if (effective_tabs.empty()) {
      effective_tabs.push_back(
          WindowTabInfo{0, m_Title, m_AppId, true, m_State.color_override});
    }

    const float slant = th * 0.36f;
    const std::size_t n_tabs = effective_tabs.size();
    const float single_cap = (n_tabs == 1) ? 220.0f : 168.0f;
    const float min_tab_w = (n_tabs == 1) ? 56.0f : 48.0f;
    const float reserve_drag = (n_tabs == 1) ? 16.0f : 28.0f;
    const float avail_tabs =
        std::max(min_tab_w, rx - tabs_start_x - slant - reserve_drag);

    std::vector<float> widths(n_tabs, min_tab_w);
    float total_w = 0.0f;
    for (std::size_t i = 0; i < n_tabs; ++i) {
      const float tw = text_w(effective_tabs[i].title, 11.5f, 700);
      const float nat = 8.0f + hs + 6.0f + tw + 12.0f;
      widths[i] = std::clamp(nat, min_tab_w, single_cap);
      total_w += widths[i];
    }
    if (total_w > avail_tabs && total_w > 0.0f) {
      const float scale = avail_tabs / total_w;
      for (float &w : widths) {
        w = std::max(36.0f, w * scale);
      }
    }

    float tx = tabs_start_x;
    bool set_handle = false;
    for (std::size_t i = 0; i < n_tabs; ++i) {
      TabBox tb;
      tb.info = effective_tabs[i];
      tb.rect = RectF{tx, bw, widths[i], th};
      tb.icon_rect = RectF{tx + 8.0f, cy - hs * 0.5f, hs, hs};
      tb.title_x = tb.icon_rect.x + tb.icon_rect.width + 6.0f;
      tb.title_max_w = std::max(8.0f, (tx + widths[i] - 8.0f) - tb.title_x);
      if (tb.info.active || !set_handle) {
        m_Handle = tb.icon_rect;
        m_TitleX = tb.title_x;
        m_TitleMaxW = tb.title_max_w;
        set_handle = true;
      }
      tx += widths[i];
      m_Tabs.push_back(std::move(tb));
    }
    m_PrimaryW = tx - tabs_start_x;

    // Slot 0 & slot 1 widgets sit quietly in the neutral bar right after the last tab slant.
    float lx = tx + slant + 8.0f;
    for (int slot : {0, 1}) {
      for (auto &b : m_Widgets) {
        if (b.w.slot != slot) continue;
        const float w = widget_w(b);
        if (lx + w <= rx - 2.0f) {
          b.rect = RectF{lx, cy - chip_h * 0.5f, w, chip_h};
          lx += w + kWidgetGap;
        } else {
          b.rect = RectF{};
        }
      }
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
    if (b.rect.empty()) continue;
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
  if (id == "wm-btn-minimize") return m_Min;
  if (id == "wm-btn-maximize") return m_Max;
  if (id == "wm-btn-close") return m_Close;
  if (id == "wm-titlebar") return m_Titlebar;
  if (id == "client-viewport") return m_Client;
  if (id.starts_with("wm-tab-")) {
    const auto num = id.substr(7);
    if (!num.empty()) {
      std::size_t idx = 0;
      bool ok = true;
      for (char ch : num) {
        if (ch < '0' || ch > '9') { ok = false; break; }
        idx = idx * 10 + static_cast<std::size_t>(ch - '0');
      }
      if (ok && idx < m_Tabs.size()) return m_Tabs[idx].rect;
    }
  }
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
  const config::AppHeaderColors &ac = m_State.color_override.has_value()
                                          ? *m_State.color_override
                                          : tk.colors_for_app(m_AppId);
  const bool focus = m_State.focused;
  const bool max = m_State.maximized;
  const bool show_accent = focus || !m_Theme.focus_accent_active_only;

  const Color tab_accent = parse_hex_color(ac.primary_bg, {0xEA, 0xD3, 0x9C, 255});
  const Color tab_accent_fg = parse_hex_color(ac.primary_fg, {0x24, 0x1D, 0x0E, 255});

  const Color bar_bg = focus ? st.card_bg : st.surface_low_bg;
  const Color tab_fg = show_accent ? tab_accent_fg : st.muted_fg;

  const float R = max ? 0.0f : m_Theme.frame_radius;
  const float top_r = max ? 0.0f : std::max(0.0f, R - 1.0f);
  const RectF frame{0, 0, m_W, m_H};

  if (!max) {
    c.draw_box_shadow(BoxShadow{
        frame, rr(R), 0, focus ? 6.0f : 3.0f, focus ? 20.0f : 10.0f, 0,
        Color{0, 0, 0, static_cast<std::uint8_t>(focus ? 92 : 48)}, false});
  }
  c.fill_rect(frame, rr(R), st.card_bg);

  auto draw_line = [&](float x0, float y0, float x1, float y1, float w, Color col) {
    const float dx = x1 - x0, dy = y1 - y0, len = std::sqrt(dx * dx + dy * dy);
    if (len < 0.01f) return;
    c.save();
    c.concat_transform(Transform2D{dx / len, dy / len, -dy / len, dx / len, x0, y0});
    c.fill_rect(RectF{-w * 0.5f, -w * 0.5f, len + w, w}, rr(w * 0.5f), col);
    c.restore();
  };

  // Monochrome ghost window buttons at rest; soft semantic color only on hover/press.
  auto paint_button = [&](RectF r, std::string_view id, Radii rad,
                          Color hover_bg, Color hover_fg) -> Color {
    const bool down = (m_PressedId == id);
    const bool hov = (m_HoverId == id);
    if (down || hov) {
      Color bg = down ? mix(hover_bg, Color{0, 0, 0, 255}, 0.16f) : hover_bg;
      c.fill_rect(r, rad, bg);
      return hover_fg;
    }
    return focus ? st.muted_fg : alpha(st.muted_fg, 0.6f);
  };

  const bool btns_left =
      (m_Theme.buttons_position == WindowButtonsPosition::Left);
  const bool aqua_btns = (tk.buttons_style == "aqua");
  auto buttons = [&](float y, float h, bool sidebar_mode) {
    if (aqua_btns) {
      const bool any_hov = (m_HoverId == "wm-btn-close" ||
                            m_HoverId == "wm-btn-minimize" ||
                            m_HoverId == "wm-btn-maximize");
      auto draw_gem = [&](RectF r, std::string_view id, Color base, Color gfg,
                          int kind) {
        const bool down = (m_PressedId == id);
        const bool hov = (m_HoverId == id);
        const float d = 12.0f;
        const float rad = d * 0.5f;
        const RectF gr{r.x + (r.width - d) * 0.5f, r.y + (r.height - d) * 0.5f, d, d};
        Color col = (focus || any_hov) ? base : Color{0xC4, 0xCB, 0xD4, 255};
        if (down) col = mix(col, Color{0, 0, 0, 255}, 0.22f);
        else if (hov) col = mix(col, Color{255, 255, 255, 255}, 0.10f);
        LinearGradient g;
        g.x0 = gr.x; g.y0 = gr.y; g.x1 = gr.x; g.y1 = gr.y + gr.height;
        g.stops = {
            {0.00f, mix(col, Color{255, 255, 255, 255}, 0.36f)},
            {0.48f, col},
            {1.00f, mix(col, Color{255, 255, 255, 255}, 0.24f)},
        };
        c.fill_linear_gradient(gr, rr(rad), g);
        c.draw_borders(gr, uniform_border(1.0f, mix(col, Color{0, 0, 0, 255}, 0.28f), rr(rad)));
        c.fill_rect(RectF{gr.x + 2.5f, gr.y + 1.4f, d - 5.0f, 3.6f}, rr(1.8f),
                    alpha(Color{255, 255, 255, 255}, 0.70f));
        if (any_hov) {
          const float cx = gr.x + rad, cy = gr.y + rad, gd = 2.6f;
          if (kind == 0) { // close
            draw_line(cx - gd, cy - gd, cx + gd, cy + gd, 1.3f, gfg);
            draw_line(cx - gd, cy + gd, cx + gd, cy - gd, 1.3f, gfg);
          } else if (kind == 1) { // min
            draw_line(cx - gd, cy, cx + gd, cy, 1.3f, gfg);
          } else { // max (+)
            draw_line(cx - gd, cy, cx + gd, cy, 1.3f, gfg);
            draw_line(cx, cy - gd, cx, cy + gd, 1.3f, gfg);
          }
        }
      };
      draw_gem(RectF{m_Close.x, y, m_Close.width, h}, "wm-btn-close", st.close_bg, st.close_fg, 0);
      draw_gem(RectF{m_Min.x, y, m_Min.width, h}, "wm-btn-minimize", st.min_bg, st.min_fg, 1);
      draw_gem(RectF{m_Max.x, y, m_Max.width, h}, "wm-btn-maximize", st.max_bg, st.max_fg, 2);
      return;
    }

    const Radii min_r = sidebar_mode ? rr(3.0f) : Radii{};
    const Radii max_r = sidebar_mode ? rr(3.0f) : Radii{};
    const Radii close_r = sidebar_mode
                              ? rr(3.0f)
                              : (btns_left ? Radii{top_r, 0.0f, 0.0f, 0.0f}
                                           : Radii{0.0f, top_r, 0.0f, 0.0f});

    const Color min_fg = paint_button(
        RectF{m_Min.x, y, m_Min.width, h}, "wm-btn-minimize", min_r,
        alpha(st.fg, 0.10f), st.fg);
    const Color max_fg = paint_button(
        RectF{m_Max.x, y, m_Max.width, h}, "wm-btn-maximize", max_r,
        st.max_bg, st.max_fg);
    const Color close_fg = paint_button(
        RectF{m_Close.x, y, m_Close.width, h}, "wm-btn-close", close_r,
        st.close_bg, st.close_fg);

    const float d = 3.8f;
    const float sw = 1.5f;
    { // minimize —
      const float cx = m_Min.x + m_Min.width * 0.5f, cy = y + h * 0.5f + 1.5f;
      draw_line(cx - d, cy, cx + d, cy, sw, min_fg);
    }
    { // maximize ⤢
      const float cx = m_Max.x + m_Max.width * 0.5f, cy = y + h * 0.5f;
      draw_line(cx - d, cy + d, cx + d, cy - d, sw, max_fg);
      draw_line(cx + d, cy - d, cx + d - 3.6f, cy - d, sw, max_fg);
      draw_line(cx + d, cy - d, cx + d, cy - d + 3.6f, sw, max_fg);
      draw_line(cx - d, cy + d, cx - d + 3.6f, cy + d, sw, max_fg);
      draw_line(cx - d, cy + d, cx - d, cy + d - 3.6f, sw, max_fg);
    }
    { // close ✕
      const float cx = m_Close.x + m_Close.width * 0.5f, cy = y + h * 0.5f;
      draw_line(cx - d, cy - d, cx + d, cy + d, sw, close_fg);
      draw_line(cx - d, cy + d, cx + d, cy - d, sw, close_fg);
    }
  };

  auto handle_icon_for = [&](RectF r, Color fg, const std::string &app_id,
                             bool active_tab) {
    if (active_tab && m_HoverId == "wm-app-handle") {
      c.fill_rect(r, rr(3.0f), alpha(Color{0, 0, 0, 255}, 0.14f));
    }
    if (m_SharedResources != nullptr && !app_id.empty()) {
      const auto sz = static_cast<std::uint32_t>(
          std::max(1.0f, std::round(std::min(r.width, r.height) - 2.0f)));
      const std::string uri = "app://" + app_id + "/icon/" +
                              ((focus && active_tab) ? "active" : "idle") +
                              "?size=" + std::to_string(sz);
      if (const ImageId img_id = m_SharedResources->resolve_image(uri);
          img_id != 0) {
        if (const ImageBitmap *bmp =
                m_SharedResources->acquire_bitmap(img_id, sz, sz);
            bmp != nullptr && bmp->valid()) {
          const ImageId cid = img_id | kSharedImageBit;
          c.upload_image(cid, *bmp);
          const RectF ir{r.x + 1.0f, r.y + 1.0f,
                         std::max(1.0f, r.width - 2.0f),
                         std::max(1.0f, r.height - 2.0f)};
          c.draw_image(cid, ir, rr(2.0f), (focus && active_tab) ? 1.0f : 0.72f);
          return;
        }
      }
    }
    const float x = r.x + r.width * 0.5f - 5.5f, y = r.y + r.height * 0.5f - 4.0f;
    c.fill_rect(RectF{x, y, 4.5f, 2.5f}, Radii{1.0f, 1.0f, 0, 0}, fg);
    c.fill_rect(RectF{x, y + 1.5f, 11.0f, 7.0f}, rr(1.2f), fg);
  };

  auto paint_widgets = [&]() {
    const float ctrl_r = std::max(2.0f, m_Theme.frame_radius - 2.0f);
    for (const auto &b : m_Widgets) {
      if (b.rect.empty()) continue;
      const std::string wid = "wm-widget-" + b.w.widget_id;
      const bool hov = (m_HoverId == wid);
      const bool down = (m_PressedId == wid);
      Color bg = Color{0, 0, 0, 0};
      if (b.w.toggled) {
        bg = show_accent ? alpha(tab_accent, 0.22f) : alpha(st.fg, 0.08f);
      } else if (down) {
        bg = alpha(st.fg, 0.14f);
      } else if (hov) {
        bg = alpha(st.fg, 0.08f);
      }
      if (!b.w.enabled) bg = alpha(bg, 0.4f);
      if (!bg.is_transparent()) {
        c.fill_rect(b.rect, rr(ctrl_r), bg);
      }
      if (hov || b.w.toggled) {
        c.draw_borders(b.rect,
                       uniform_border(1.0f,
                                      b.w.toggled && show_accent
                                          ? alpha(tab_accent, 0.55f)
                                          : st.border,
                                      rr(ctrl_r)));
      }

      Color tc = b.w.enabled ? (focus ? st.fg : st.muted_fg)
                             : alpha(st.muted_fg, 0.5f);
      const float pad = 7.0f;
      float tw = b.rect.width - 2.0f * pad;
      if (!b.w.badge_text.empty()) {
        const float bwid = text_w(b.w.badge_text, 9.0f, 700) + 8.0f;
        const RectF br{b.rect.x + b.rect.width - bwid - 4.0f,
                       b.rect.y + b.rect.height * 0.5f - 6.5f, bwid, 13.0f};
        c.fill_rect(br, rr(2.0f), alpha(st.fg, 0.09f));
        draw_text(c, br.x + 4.0f, br.y + 6.5f, b.w.badge_text, 9.0f,
                  focus ? st.fg : st.muted_fg, 700, bwid - 6.0f);
        tw -= bwid + 4.0f;
      }
      draw_text(c, b.rect.x + pad, b.rect.y + b.rect.height * 0.5f, b.text,
                11.0f, tc, 700, tw, b.stale);
    }
  };

  if (m_Theme.layout == ChromeLayoutKind::SideBar) {
    c.save();
    c.clip_rect(frame, rr(R));
    c.fill_rect(m_Titlebar, {}, bar_bg);
    c.fill_rect(RectF{m_Titlebar.x, m_Titlebar.y, 3.0f, m_Titlebar.height}, {},
                show_accent ? tab_accent : alpha(tab_accent, 0.35f));
    c.fill_rect(RectF{m_Titlebar.x + m_Titlebar.width - 1.0f, m_Titlebar.y,
                      1.0f, m_Titlebar.height},
                {}, st.border);
    handle_icon_for(m_Handle, tab_fg, m_AppId, true);
    draw_text(c, m_TitleX, m_Handle.y + m_Handle.height + 14.0f, m_Title, 11.5f,
              focus ? st.fg : st.muted_fg, 700, m_TitleMaxW);
    paint_widgets();
    buttons(m_Max.y, m_Max.height, true);
    c.restore();
  } else {
    const float th = m_Titlebar.height;
    const float slant = th * 0.36f;
    c.save();
    c.clip_rect(m_Titlebar, Radii{top_r, top_r, 0, 0});

    // Calm neutral titlebar across the full width (+ optional Aqua glossy gradient).
    c.fill_rect(m_Titlebar, Radii{top_r, top_r, 0, 0}, bar_bg);
    auto paint_gloss = [&](RectF r, Radii rad, float strength) {
      if (!tk.glossy_chrome || r.empty()) return;
      LinearGradient g;
      g.x0 = r.x; g.y0 = r.y; g.x1 = r.x; g.y1 = r.y + r.height;
      g.stops = {
          {0.00f, alpha(Color{255, 255, 255, 255}, 0.56f * strength)},
          {0.46f, alpha(Color{255, 255, 255, 255}, 0.20f * strength)},
          {0.50f, alpha(Color{0, 20, 50, 255}, 0.04f * strength)},
          {1.00f, alpha(Color{255, 255, 255, 255}, 0.14f * strength)},
      };
      c.fill_linear_gradient(r, rad, g);
    };
    paint_gloss(m_Titlebar, Radii{top_r, top_r, 0, 0}, focus ? 1.0f : 0.6f);

    // Signature Neo-Haiku slanted accent tab(s), each tinted with its own app color.
    auto para = [&](float left, float w, Color col) {
      if (w <= 0.0f) return;
      c.save();
      c.concat_transform(Transform2D{1, 0, slant / th, 1, left, m_Titlebar.y});
      c.fill_rect(RectF{0, 0, w, th}, {}, col);
      c.restore();
    };

    const bool multi = m_Tabs.size() > 1;
    // Paint inactive tabs first, then active tab on top so slanted edges overlap cleanly.
    auto paint_one_tab = [&](std::size_t i) {
      const auto &tb = m_Tabs[i];
      const config::AppHeaderColors &tac = tb.info.color_override.has_value()
                                               ? *tb.info.color_override
                                               : tk.colors_for_app(tb.info.app_id);
      const Color t_acc = parse_hex_color(tac.primary_bg, {0xEA, 0xD3, 0x9C, 255});
      const Color t_acc_fg = parse_hex_color(tac.primary_fg, {0x24, 0x1D, 0x0E, 255});
      const Color t_slash = tac.slash_bg.empty()
                                ? mix(t_acc, Color{0, 0, 0, 255}, 0.14f)
                                : parse_hex_color(tac.slash_bg, t_acc);
      const bool is_active = tb.info.active || !multi;
      const bool is_hov = multi && (m_HoverId == "wm-tab-" + std::to_string(i));

      Color fill = mix(st.card_bg, st.surface_low_bg, 0.35f);
      Color fg_col = st.muted_fg;
      Color edge_col = st.border;
      if (show_accent) {
        if (is_active) {
          fill = t_acc;
          fg_col = t_acc_fg;
          edge_col = t_slash;
        } else {
          fill = mix(bar_bg, t_acc, is_hov ? 0.58f : 0.36f);
          fg_col = is_hov ? st.fg : mix(st.fg, st.muted_fg, 0.18f);
          edge_col = mix(st.border, t_acc, 0.45f);
        }
      }

      const float lx = tb.rect.x;
      const float tw = tb.rect.width;
      const bool flush_left_corner = (!btns_left && i == 0);
      if (flush_left_corner) {
        const float inner_left = m_Titlebar.x + top_r;
        para(inner_left, std::max(0.0f, tw - top_r) + 1.5f, edge_col);
        para(inner_left, std::max(0.0f, tw - top_r), fill);
        c.fill_rect(RectF{m_Titlebar.x, m_Titlebar.y,
                          std::min(tw, top_r + slant + 2.0f), th},
                    Radii{top_r, 0, 0, 0}, fill);
      } else if (i > 0) {
        para(lx, tw + 1.5f, edge_col);
        para(lx, tw, fill);
      } else {
        para(lx, tw + 1.5f, edge_col);
        para(lx, tw, fill);
        c.fill_rect(RectF{lx, m_Titlebar.y, std::min(tw, slant + 2.0f), th},
                    {}, fill);
      }

      // Crisp top accent stripe on inactive/unfocused tabs so each app's color stays unmistakable.
      if (!is_active || !show_accent) {
        const float stripe_h = is_active ? 2.5f : 3.0f;
        const float sx = (i > 0) ? (lx + 1.0f) : lx;
        c.fill_rect(RectF{sx, m_Titlebar.y, std::max(4.0f, tw - 1.0f), stripe_h},
                    {}, show_accent ? t_acc : alpha(t_acc, 0.72f));
      }
      if (!show_accent && !btns_left && i == 0) {
        c.fill_rect(RectF{m_Titlebar.x, m_Titlebar.y, 3.0f, th}, {},
                    alpha(t_acc, 0.72f));
      }

      paint_gloss(RectF{lx, m_Titlebar.y, tw + slant, th}, {}, is_active ? 0.72f : 0.45f);
      handle_icon_for(tb.icon_rect, fg_col, tb.info.app_id, is_active);
      draw_text(c, tb.title_x, m_Titlebar.y + th * 0.5f, tb.info.title, 11.5f,
                fg_col, is_active ? 700 : 600, tb.title_max_w);
    };

    for (std::size_t i = m_Tabs.size(); i > 0; --i) {
      if (!m_Tabs[i - 1].info.active) {
        paint_one_tab(i - 1);
      }
    }
    for (std::size_t i = 0; i < m_Tabs.size(); ++i) {
      if (m_Tabs[i].info.active) {
        paint_one_tab(i);
      }
    }

    paint_widgets();
    buttons(m_Titlebar.y, th, false);
    if (btns_left) {
      const float div_x = m_Max.x + m_Max.width + (aqua_btns ? 7.0f : 0.0f);
      c.fill_rect(RectF{div_x, m_Titlebar.y + 4.0f, 1.0f,
                        std::max(1.0f, th - 8.0f)},
                  {}, st.border);
    }

    // Crisp 1px hairline separating titlebar from client content.
    c.fill_rect(RectF{m_Titlebar.x, m_Titlebar.y + th - 1.0f, m_Titlebar.width, 1.0f},
                {}, st.border);
    c.restore();
  }
}

void WindowChrome::paint_border(ICanvas2D &c) const {
  if (m_State.maximized || m_W <= 0.0f || m_H <= 0.0f) {
    return;
  }
  const auto &tk = m_Theme.tokens;
  const ShellStyle st = ShellStyle::from_tokens(tk);
  const config::AppHeaderColors &ac = m_State.color_override.has_value()
                                          ? *m_State.color_override
                                          : tk.colors_for_app(m_AppId);
  const Color tab_accent = parse_hex_color(ac.primary_bg, st.accent);
  const float R = m_Theme.frame_radius;
  const RectF frame{0, 0, m_W, m_H};
  if (m_State.focused) {
    const Color outline = alpha(mix(tab_accent, st.accent, 0.35f), 0.86f);
    c.draw_borders(frame, uniform_border(1.5f, outline, rr(R)));
  } else {
    c.draw_borders(frame, uniform_border(1.0f, alpha(st.border, 0.68f), rr(R)));
  }
}

} // namespace giraffa::raster
