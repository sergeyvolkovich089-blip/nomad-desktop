#include <giraffa/raster/shell_surface.hxx>

#include <giraffa/input/events.hxx>

#include <algorithm>
#include <cmath>
#include <map>
#include <utility>

namespace giraffa::raster {

namespace {

constexpr float kPi = 3.14159265358979f;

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
    return static_cast<std::uint8_t>(x + (y - x) * t);
  };
  return Color{m(a.r, b.r), m(a.g, b.g), m(a.b, b.b), m(a.a, b.a)};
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
  s.shell_bg = parse_hex_color(t.shell_bg, {0x16, 0x1A, 0x21, 255});
  s.canvas_bg = parse_hex_color(t.canvas_bg, {0x1C, 0x22, 0x2D, 255});
  s.card_bg = parse_hex_color(t.card_bg, {0x23, 0x2A, 0x36, 255});
  s.surface_low_bg = parse_hex_color(t.surface_low_bg, s.card_bg);
  s.fg = parse_hex_color(t.fg, {0xEC, 0xEF, 0xF4, 255});
  s.muted_fg = parse_hex_color(t.muted_fg, {0x96, 0xA3, 0xB8, 255});
  s.border = parse_hex_color(t.border, {0x31, 0x3B, 0x4B, 255});
  s.accent = parse_hex_color(t.accent, {0x77, 0x98, 0xBD, 255});
  s.max_bg = parse_hex_color(t.btn_maximize_bg, {0x7D, 0xC3, 0x99, 255});
  s.max_fg = parse_hex_color(t.btn_maximize_fg, {0x13, 0x2B, 0x1D, 255});
  s.close_bg = parse_hex_color(t.btn_close_bg, {0xDC, 0x83, 0x83, 255});
  s.close_fg = parse_hex_color(t.btn_close_fg, {0xFF, 0xF8, 0xF8, 255});
  s.inner_radius = static_cast<float>(t.inner_corner_radius);
  s.header_height = static_cast<float>(t.default_header_height);
  return s;
}

// ---------------------------------------------------------------------------

struct ShellSurfaceContent::Painter {
  ICanvas2D &c;
  FontEngine &fonts;
  const ShellModel &m;
  const ShellStyle &st;
  std::vector<Hit> &hits;
  objects::PresentationSnapshot &snap;
  const std::string &hover;
  const std::string &pressed;
  std::map<int, FontId> font_cache;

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

  /// Draws text vertically centered on `cy`, left aligned at `x`.
  void text(float x, float cy, std::string_view t, float size, Color col,
            int weight = 400, float max_w = 1e9f) {
    if (t.empty()) return;
    const FontId f = font(size, weight);
    const FontMetrics fm = fonts.get_metrics(f);
    TextDrawParams p;
    p.font_id = f;
    p.font_size = size;
    p.color = col;
    p.text = fit(t, size, max_w, weight);
    p.bounds = RectF{x, cy - fm.height * 0.5f, text_width(p.text, size, weight),
                     fm.height};
    p.baseline_y = cy + (fm.ascent - fm.descent) * 0.5f;
    c.draw_text(p);
  }

  void text_centered(RectF r, std::string_view t, float size, Color col,
                     int weight = 400) {
    const float w = text_width(t, size, weight);
    text(r.x + (r.width - w) * 0.5f, r.y + r.height * 0.5f, t, size, col, weight);
  }

  void add_hit(RectF r, std::string id) { hits.push_back({r, std::move(id)}); }
  bool is_hover(const std::string &id) const { return hover == id; }
  bool is_down(const std::string &id) const { return pressed == id; }

  /// Rotated line segment with round caps (used for native vector icons).
  void line(float x0, float y0, float x1, float y1, float w, Color col) {
    const float dx = x1 - x0, dy = y1 - y0;
    const float len = std::sqrt(dx * dx + dy * dy);
    if (len < 0.01f) return;
    const float cs = dx / len, sn = dy / len;
    c.save();
    c.concat_transform(Transform2D{cs, sn, -sn, cs, x0, y0});
    c.fill_rect(RectF{-w * 0.5f, -w * 0.5f, len + w, w}, Radii{w * .5f, w * .5f, w * .5f, w * .5f}, col);
    c.restore();
  }

  void icon_close(RectF r, Color col) {
    const float cx = r.x + r.width * 0.5f, cy = r.y + r.height * 0.5f, d = 4.2f;
    line(cx - d, cy - d, cx + d, cy + d, 1.8f, col);
    line(cx - d, cy + d, cx + d, cy - d, 1.8f, col);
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
    // body + shackle (rounded top border)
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

  void icon_chevron(RectF r, bool right, Color col) {
    const float cx = r.x + r.width * 0.5f, cy = r.y + r.height * 0.5f;
    const float s = right ? 1.0f : -1.0f;
    line(cx - 2.0f * s, cy - 4.0f, cx + 2.0f * s, cy, 1.8f, col);
    line(cx + 2.0f * s, cy, cx - 2.0f * s, cy + 4.0f, 1.8f, col);
  }

  /// Pill/chip button with hover + press feedback; registers a hit target.
  RectF chip(float x, float cy, float w, float h, const std::string &id,
             std::string_view label, Color bg, Color fg, bool bordered = true,
             int weight = 700) {
    RectF r{x, cy - h * 0.5f, w, h};
    Color fill = bg;
    if (!id.empty()) {
      if (is_down(id)) fill = mix(bg, st.fg, 0.20f);
      else if (is_hover(id)) fill = mix(bg, st.fg, 0.10f);
      add_hit(r, id);
    }
    const Radii rad{h * .5f, h * .5f, h * .5f, h * .5f};
    c.fill_rect(r, rad, fill);
    if (bordered) c.draw_borders(r, uniform_border(1.0f, st.border, rad));
    text_centered(r, label, 11.0f, fg, weight);
    return r;
  }

  void card_frame(RectF r, Color border_col) {
    const Radii rad{14, 14, 14, 14};
    c.draw_box_shadow(BoxShadow{r, rad, 0, 2, 8, 0, Color{0, 0, 0, 60}, false});
    c.fill_rect(r, rad, st.card_bg);
    c.draw_borders(r, uniform_border(1.0f, border_col, rad));
  }

  // ---- regions ------------------------------------------------------------

  void top_bar(float W, float rail_w) {
    const float cy = m.top_height * 0.5f;
    float x = 12.0f;
    bool seen_locked = false, sep = false;
    for (const auto &b : m.boards) {
      if (b.locked) seen_locked = true;
      else if (seen_locked && !sep) {
        c.fill_rect(RectF{x + 3, cy - 8, 1, 16}, {}, st.border);
        x += 10.0f;
        sep = true;
      }
      const float label_w = text_width(b.name, 12.0f, 700);
      const float w = label_w + 22.0f + (b.locked ? 14.0f : 0.0f);
      const RectF r{x, cy - 13.0f, w, 26.0f};
      const std::string id = "board-" + b.id;
      const Radii rad{13, 13, 13, 13};
      Color bg = b.active ? st.card_bg : Color{0, 0, 0, 0};
      if (!b.active && is_hover(id)) bg = with_alpha(st.card_bg, 0.55f);
      c.fill_rect(r, rad, bg);
      if (b.active || b.locked)
        c.draw_borders(r, uniform_border(1.0f, b.active ? b.accent : st.border, rad));
      if (b.active)  // accent underline glow
        c.fill_rect(RectF{r.x + 14, r.y + r.height - 3, r.width - 28, 2},
                    Radii{1, 1, 1, 1}, b.accent);
      float tx = r.x + 11.0f;
      if (b.locked) {
        icon_lock(tx, cy, b.active ? st.fg : st.muted_fg);
        tx += 14.0f;
      }
      text(tx, cy, b.name, 12.0f, b.active ? st.fg : st.muted_fg, 700);
      add_hit(r, id);
      x += w + 6.0f;
    }

    // right-aligned chips
    float rx = W - 12.0f;
    {
      const float w = 26.0f;
      rx -= w;
      const RectF r = chip(rx, cy, w, 24.0f, "btn-toggle-rail", "", st.card_bg, st.fg);
      icon_chevron(r, !m.rail_collapsed, st.fg);
      rx -= 6.0f;
    }
    {
      const float w = text_width(m.theme_name, 11.0f, 700) + 20.0f;
      rx -= w;
      chip(rx, cy, w, 24.0f, "btn-cycle-theme", m.theme_name, st.card_bg, st.fg);
      rx -= 6.0f;
    }
    {
      const float w = text_width(".project", 11.0f, 700) + 20.0f;
      rx -= w;
      chip(rx, cy, w, 24.0f, "btn-save-project", ".project", st.card_bg, st.fg);
      rx -= 10.0f;
    }

    // center: merged window header or status pill
    const float left_end = x + 8.0f;
    const float avail = std::max(0.0f, rx - left_end);
    if (m.merged.active) merged_header(left_end, avail, cy);
    else if (!m.status_text.empty()) {
      const float w = std::min(avail, text_width(m.status_text, 11.0f) + 26.0f);
      if (w > 40.0f)
        chip(left_end + (avail - w) * 0.5f, cy, w, 22.0f, "",
             fit(m.status_text, 11.0f, w - 22.0f), with_alpha(st.card_bg, 0.7f),
             st.muted_fg, false, 400);
    }
    (void)rail_w;
  }

  /// v4 header: primary | slanted stripe | secondary | max | close — full height.
  void merged_header(float x, float avail, float cy) {
    const auto &mh = m.merged;
    const float h = st.header_height;
    const float y = cy - h * 0.5f;
    const float slant = h * 0.45f;
    const float btn_w = h + 2.0f;
    const float title_w = std::min(text_width(mh.title, 12.0f, 700) + 40.0f,
                                   std::max(60.0f, avail - btn_w * 2 - slant * 2 - 40.0f));
    const float sec_w = 70.0f;
    const float total = title_w + slant + sec_w + btn_w * 2;
    if (total > avail) return;
    x += (avail - total) * 0.5f;
    const float R = 8.0f;

    // primary block with rounded left edge, slanted right edge
    c.save();
    c.clip_rect(RectF{x, y, total, h}, Radii{R, R, R, R});
    c.fill_rect(RectF{x, y, total, h}, {}, mh.secondary_bg);
    // slanted segments: x' = x + (slant/h)*y -> right edges lean like "\\"
    auto para = [&](float left, float w, Color col) {
      c.save();
      c.concat_transform(Transform2D{1, 0, slant / h, 1, left, y});
      c.fill_rect(RectF{0, 0, w, h}, {}, col);
      c.restore();
    };
    para(x - slant, title_w + slant + 8.0f, mh.slash_bg);
    para(x - slant, title_w + slant, mh.primary_bg);
    c.restore();
    text(x + 14.0f, cy, mh.title, 12.0f, mh.primary_fg, 700, title_w - 22.0f);

    // action buttons (full height, soft colors)
    const float bx = x + total - btn_w * 2;
    for (int i = 0; i < 2; ++i) {
      const bool is_max = (i == 0);
      const std::string id = is_max ? "btn-merged-unmax" : "btn-merged-close";
      const RectF r{bx + btn_w * i, y, btn_w, h};
      Color bg = is_max ? st.max_bg : st.close_bg;
      if (is_down(id)) bg = mix(bg, Color{0, 0, 0, 255}, 0.18f);
      else if (is_hover(id)) bg = mix(bg, Color{255, 255, 255, 255}, 0.18f);
      c.save();
      c.clip_rect(RectF{x, y, total, h}, Radii{R, R, R, R});
      c.fill_rect(r, {}, bg);
      c.restore();
      if (is_max) icon_maximize(r, st.max_fg);
      else icon_close(r, st.close_fg);
      add_hit(r, id);
    }
  }

  void info_card(RectF r, const ShellInfoCard &ic) {
    card_frame(r, st.border);
    text(r.x + 12, r.y + 20, ic.title, 13.0f, st.fg, 700, r.width - 100);
    const float bw = text_width("OS LOCKED", 10.0f, 700) + 14.0f;
    const RectF b{r.x + r.width - bw - 10.0f, r.y + 10.0f, bw, 18.0f};
    c.fill_rect(b, Radii{9, 9, 9, 9}, st.max_bg);
    text_centered(b, "OS LOCKED", 10.0f, st.max_fg, 700);
    text(r.x + 12, r.y + 44, ic.kind, 11.0f, st.muted_fg, 400, r.width - 24);
    text(r.x + 12, r.y + 62, ic.detail, 11.0f, st.muted_fg, 400, r.width - 24);
  }

  void stage_body(RectF s) {
    text(s.x + 16, s.y + 22, m.stage_header, 11.0f, st.muted_fg, 400, s.width - 32);
    float x = s.x + 16, y = s.y + 38;
    const float cw = 240, ch = 78, gap = 12;
    for (const auto &ic : m.info_cards) {
      if (x + cw > s.x + s.width - 16 && x > s.x + 16) {
        x = s.x + 16;
        y += ch + gap;
      }
      info_card(RectF{x, y, cw, ch}, ic);
      x += cw + gap;
    }
  }

  void dock(RectF s) {
    float w = 20.0f;
    std::vector<std::pair<std::string, float>> items;
    if (m.dock.empty()) {
      items.emplace_back("No clients connected", text_width("No clients connected", 11.0f, 700) + 20.0f);
    } else {
      for (const auto &d : m.dock) {
        std::string t = d.title.empty() ? "Surface #" + std::to_string(d.surface_id) : d.title;
        items.emplace_back(fit(t, 11.0f, 150.0f, 700), 0.0f);
        items.back().second = text_width(items.back().first, 11.0f, 700) + 20.0f;
      }
    }
    for (const auto &it : items) w += it.second + 8.0f;
    const float h = 44.0f;
    const RectF r{s.x, s.y + s.height - h, std::min(w, s.width), h};
    c.fill_rect(r, Radii{0, 16, 0, 0}, st.shell_bg);
    {
      Borders b;
      for (BorderEdge *e : {&b.top, &b.right}) {
        e->width = 1.0f; e->style = BorderStyle::Solid; e->color = st.border;
      }
      b.radius = Radii{0, 16, 0, 0};
      c.draw_borders(r, b);
    }
    float x = r.x + 14.0f;
    std::size_t i = 0;
    for (const auto &it : items) {
      const std::string id = m.dock.empty() ? "" : "dock-win-" + std::to_string(m.dock[i].surface_id);
      chip(x, r.y + h * 0.5f, it.second, 26.0f, id, it.first, st.card_bg, st.fg, true);
      x += it.second + 8.0f;
      ++i;
    }
  }

  void mini_pill(float cx, float y, const RailCard &rc) {
    const RectF r{cx - 12.0f, y, 24.0f, 26.0f};
    const std::string id = rc.kind == RailCardKind::Morphed ? rc.id : "mini-" + rc.id;
    Color bg = st.card_bg;
    if (is_hover(id)) bg = mix(bg, st.fg, 0.10f);
    c.fill_rect(r, Radii{7, 7, 7, 7}, bg);
    c.draw_borders(r, uniform_border(1.0f, st.border, Radii{7, 7, 7, 7}));
    text_centered(r, rc.mini_tag, 10.0f, st.accent, 700);
    add_hit(r, id);
  }

  void rail_card(RectF r, const RailCard &rc) {
    const bool drop = rc.kind == RailCardKind::Shelf || rc.kind == RailCardKind::Transformer;
    Color bc = st.border;
    if (drop) bc = mix(st.border, st.accent, 0.5f);
    card_frame(r, bc);
    text(r.x + 10, r.y + 20, rc.title, 12.0f, st.fg, 700, r.width - 90);
    if (rc.kind == RailCardKind::Morphed) {
      const float w = 54.0f;
      const RectF b{r.x + r.width - w - 10, r.y + 8, w, 20};
      Color bg = st.accent;
      if (is_hover(rc.id)) bg = mix(bg, st.fg, 0.2f);
      c.fill_rect(b, Radii{6, 6, 6, 6}, bg);
      text_centered(b, "Window", 10.0f, st.fg, 700);
      add_hit(b, rc.id);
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
        c.fill_rect(d, Radii{10, 10, 10, 10}, st.surface_low_bg);
        c.draw_borders(d, [&] {
          Borders b = uniform_border(1.0f, st.border, Radii{10, 10, 10, 10});
          for (BorderEdge *e : {&b.top, &b.right, &b.bottom, &b.left}) e->style = BorderStyle::Dashed;
          return b;
        }());
        text(d.x + 10, d.y + d.height * 0.5f, rc.hint, 11.0f, st.muted_fg, 400, d.width - 20);
      } else {
        for (std::size_t ci = 0; ci < rc.chips.size(); ++ci) {
          const auto &chp = rc.chips[ci];
          const RectF d{r.x + 10, y - 6, r.width - 20, 24};
          // Clickable (added after the card, so it wins the hit test).
          if (rc.kind == RailCardKind::Shelf) {
            add_hit(d, "shelf-item-" + std::to_string(ci));
          }
          c.fill_rect(d, Radii{8, 8, 8, 8}, st.card_bg);
          c.draw_borders(d, uniform_border(1.0f, st.accent, Radii{8, 8, 8, 8}));
          text(d.x + 8, d.y + d.height * 0.5f, chp, 11.0f, st.fg, 600, d.width - 16);
          y += 28;
        }
      }
      objects::PresentationHitEntry e;
      e.element_id = rc.id;
      e.bounds = objects::BoxF{r.x, r.y, r.width, r.height};
      objects::LivePresentation lp;
      lp.object_type = rc.obj_type;
      lp.object_uri = rc.obj_ref;
      lp.label = rc.obj_label;
      e.presentation = std::move(lp);
      e.accepted_drop_types = rc.accepts;
      snap.entries.push_back(std::move(e));
    }
  }

  static float card_height(const RailCard &rc) {
    float h = 42.0f + 16.0f * rc.lines.size();
    const bool drop = rc.kind == RailCardKind::Shelf || rc.kind == RailCardKind::Transformer;
    if (drop) h += rc.chips.empty() ? 34.0f : 28.0f * rc.chips.size();
    return h + 6.0f;
  }

  void rail(RectF r) {
    if (m.rail_collapsed) {
      float y = r.y + 8.0f;
      for (const auto &rc : m.rail) {
        mini_pill(r.x + r.width * 0.5f, y, rc);
        y += 32.0f;
      }
      return;
    }
    float y = r.y + 10.0f;
    for (const auto &rc : m.rail) {
      const float h = card_height(rc);
      if (y + h > r.y + r.height) break;
      rail_card(RectF{r.x + 10.0f, y, r.width - 20.0f, h}, rc);
      y += h + 10.0f;
    }
  }
};

// ---------------------------------------------------------------------------

ShellSurfaceContent::ShellSurfaceContent(FontEngine &fonts) : m_Fonts(fonts) {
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
  m_Hits.clear();
  auto snap = std::make_shared<objects::PresentationSnapshot>();
  snap->generation = ++m_SnapGen;

  const ShellModel &m = *model;
  const float rail_w = m.rail_width;
  Painter p{canvas, m_Fonts, m, m.style, m_Hits, *snap, m_Hover, m_Pressed, {}};

  canvas.save();
  canvas.clip_rect(dst);
  canvas.concat_transform(Transform2D{1, 0, 0, 1, dst.x, dst.y});

  // 1) Monolithic frame: whole surface is the shell color…
  canvas.fill_rect(RectF{0, 0, m_W, m_H}, {}, m.style.shell_bg);

  // 2) …and the board stage is carved out with the inner (concave) corner.
  const RectF stage{0, m.top_height, m_W - rail_w, m_H - m.top_height};
  const float R = m.style.inner_radius;
  const Radii stage_r{0, R, 0, 0};
  canvas.fill_rect(stage, stage_r, m.style.canvas_bg);
  {
    Borders b;
    for (BorderEdge *e : {&b.top, &b.right}) {
      e->width = 1.0f; e->style = BorderStyle::Solid; e->color = m.style.border;
    }
    b.radius = stage_r;
    canvas.draw_borders(stage, b);
  }

  canvas.save();
  canvas.clip_rect(stage, stage_r);
  p.stage_body(stage);
  canvas.restore();
  p.dock(stage);

  p.top_bar(m_W, rail_w);
  p.rail(RectF{m_W - rail_w, m.top_height, rail_w, m_H - m.top_height});

  canvas.restore();
  m_Snapshot = std::move(snap);
}

const ShellSurfaceContent::Hit *ShellSurfaceContent::hit_at(float x, float y) const {
  for (auto it = m_Hits.rbegin(); it != m_Hits.rend(); ++it) {
    const auto &r = it->rect;
    if (x >= r.x && y >= r.y && x < r.x + r.width && y < r.y + r.height) return &*it;
  }
  return nullptr;
}

std::vector<SemanticUiEvent>
ShellSurfaceContent::on_pointer_move(float x, float y, std::uint32_t) {
  const Hit *h = hit_at(x, y);
  m_Hover = h ? h->id : std::string{};
  return {};
}

std::vector<SemanticUiEvent>
ShellSurfaceContent::on_pointer_button(std::uint32_t button, bool pressed,
                                       float x, float y, std::uint32_t mods) {
  std::vector<SemanticUiEvent> out;
  if (button != static_cast<std::uint32_t>(input::MouseButton::Left)) return out;
  const Hit *h = hit_at(x, y);
  if (pressed) {
    m_Pressed = h ? h->id : std::string{};
  } else {
    if (h && !m_Pressed.empty() && h->id == m_Pressed) {
      SemanticUiEvent ev;
      ev.kind = protocol::UiEventKind::Click;
      ev.target_id = h->id;
      ev.local_x = x;
      ev.local_y = y;
      ev.modifiers = mods;
      out.push_back(std::move(ev));
    }
    m_Pressed.clear();
  }
  return out;
}

std::vector<SemanticUiEvent> ShellSurfaceContent::on_pointer_leave() {
  m_Hover.clear();
  m_Pressed.clear();
  return {};
}

} // namespace giraffa::raster
