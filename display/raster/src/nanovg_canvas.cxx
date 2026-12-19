#include <giraffa/raster/nanovg_canvas.hxx>

#include <algorithm>
#include <cmath>

namespace giraffa::raster {

namespace {

NVGcolor to_nvg_color(Color c) noexcept {
  return nvgRGBA(c.r, c.g, c.b, c.a);
}

} // namespace

NanoVGCanvas::NanoVGCanvas(NVGcontext *ctx) noexcept : m_Ctx(ctx) {}

NanoVGCanvas::~NanoVGCanvas() { clear_cached_images(); }

bool NanoVGCanvas::register_font(FontId font_id, std::string_view name,
                                 std::span<const std::uint8_t> font_bytes) {
  if (m_Ctx == nullptr || font_bytes.empty()) {
    return false;
  }

  CachedFont entry;
  entry.data.assign(font_bytes.begin(), font_bytes.end());
  std::string nvg_name =
      name.empty() ? ("font_" + std::to_string(font_id)) : std::string(name);
  entry.nvg_font = nvgCreateFontMem(
      m_Ctx, nvg_name.c_str(), entry.data.data(),
      static_cast<int>(entry.data.size()), /*freeData=*/0);
  if (entry.nvg_font < 0) {
    return false;
  }

  if (m_DefaultNvgFont < 0) {
    m_DefaultNvgFont = entry.nvg_font;
  }
  m_Fonts[font_id] = std::move(entry);
  return true;
}

void NanoVGCanvas::clear_cached_images() noexcept {
  if (m_Ctx != nullptr) {
    for (auto &[id, img] : m_Images) {
      if (img.nvg_handle != 0) {
        nvgDeleteImage(m_Ctx, img.nvg_handle);
      }
    }
  }
  m_Images.clear();
}

void NanoVGCanvas::add_rounded_rect_path(RectF rect, Radii r) {
  if (r.is_zero()) {
    nvgRect(m_Ctx, rect.x, rect.y, rect.width, rect.height);
  } else {
    nvgRoundedRectVarying(m_Ctx, rect.x, rect.y, rect.width, rect.height,
                          r.top_left, r.top_right, r.bottom_right,
                          r.bottom_left);
  }
}

void NanoVGCanvas::save() {
  if (m_Ctx == nullptr) {
    return;
  }
  nvgSave(m_Ctx);
  m_OpacityStack.push_back(m_OpacityStack.back());
}

void NanoVGCanvas::restore() {
  if (m_Ctx == nullptr) {
    return;
  }
  nvgRestore(m_Ctx);
  if (m_OpacityStack.size() > 1) {
    m_OpacityStack.pop_back();
  }
}

void NanoVGCanvas::clip_rect(RectF rect, Radii /*radius*/) {
  if (m_Ctx == nullptr) {
    return;
  }
  nvgIntersectScissor(m_Ctx, rect.x, rect.y, std::max(0.0f, rect.width),
                      std::max(0.0f, rect.height));
}

void NanoVGCanvas::concat_transform(Transform2D m) {
  if (m_Ctx == nullptr) {
    return;
  }
  // NanoVG affine order: (a, b, c, d, e, f) where
  // x' = a*x + c*y + e, y' = b*x + d*y + f
  nvgTransform(m_Ctx, m.xx, m.yx, m.xy, m.yy, m.x0, m.y0);
}

void NanoVGCanvas::multiply_opacity(float alpha) {
  if (m_Ctx == nullptr) {
    return;
  }
  const float clamped = std::clamp(alpha, 0.0f, 1.0f);
  m_OpacityStack.back() *= clamped;
  nvgGlobalAlpha(m_Ctx, m_OpacityStack.back());
}

void NanoVGCanvas::fill_rect(RectF rect, Radii radius, Color color) {
  if (m_Ctx == nullptr || rect.empty() || color.is_transparent()) {
    return;
  }
  nvgBeginPath(m_Ctx);
  add_rounded_rect_path(rect, radius);
  nvgFillColor(m_Ctx, to_nvg_color(color));
  nvgFill(m_Ctx);
}

void NanoVGCanvas::fill_linear_gradient(RectF rect, Radii radius,
                                        const LinearGradient &gradient) {
  if (m_Ctx == nullptr || rect.empty() || gradient.stops.empty()) {
    return;
  }
  if (gradient.stops.size() == 1) {
    fill_rect(rect, radius, gradient.stops.front().color);
    return;
  }

  const Color c0 = gradient.stops.front().color;
  const Color c1 = gradient.stops.back().color;
  NVGpaint paint =
      nvgLinearGradient(m_Ctx, gradient.x0, gradient.y0, gradient.x1,
                        gradient.y1, to_nvg_color(c0), to_nvg_color(c1));
  nvgBeginPath(m_Ctx);
  add_rounded_rect_path(rect, radius);
  nvgFillPaint(m_Ctx, paint);
  nvgFill(m_Ctx);
}

void NanoVGCanvas::fill_radial_gradient(RectF rect, Radii radius,
                                        const RadialGradient &gradient) {
  if (m_Ctx == nullptr || rect.empty() || gradient.stops.empty()) {
    return;
  }
  if (gradient.stops.size() == 1) {
    fill_rect(rect, radius, gradient.stops.front().color);
    return;
  }

  const Color c0 = gradient.stops.front().color;
  const Color c1 = gradient.stops.back().color;
  NVGpaint paint = nvgRadialGradient(
      m_Ctx, gradient.cx, gradient.cy, 0.0f, std::max(1.0f, gradient.radius),
      to_nvg_color(c0), to_nvg_color(c1));
  nvgBeginPath(m_Ctx);
  add_rounded_rect_path(rect, radius);
  nvgFillPaint(m_Ctx, paint);
  nvgFill(m_Ctx);
}

void NanoVGCanvas::draw_borders(RectF rect, const Borders &borders) {
  if (m_Ctx == nullptr || rect.empty()) {
    return;
  }

  const auto same_edge = [](const BorderEdge &a, const BorderEdge &b) {
    return a.style == b.style && std::abs(a.width - b.width) < 0.01f &&
           a.color.r == b.color.r && a.color.g == b.color.g &&
           a.color.b == b.color.b && a.color.a == b.color.a;
  };

  // Fast path: uniform border around all 4 sides (supports border-radius cleanly)
  if (borders.top.style != BorderStyle::None && borders.top.width > 0.0f &&
      same_edge(borders.top, borders.right) &&
      same_edge(borders.top, borders.bottom) &&
      same_edge(borders.top, borders.left)) {
    const float w = borders.top.width;
    const float half = w * 0.5f;
    RectF inset{rect.x + half, rect.y + half, std::max(0.0f, rect.width - w),
                std::max(0.0f, rect.height - w)};
    Radii r{std::max(0.0f, borders.radius.top_left - half),
            std::max(0.0f, borders.radius.top_right - half),
            std::max(0.0f, borders.radius.bottom_right - half),
            std::max(0.0f, borders.radius.bottom_left - half)};
    nvgBeginPath(m_Ctx);
    add_rounded_rect_path(inset, r);
    nvgStrokeWidth(m_Ctx, w);
    nvgStrokeColor(m_Ctx, to_nvg_color(borders.top.color));
    nvgStroke(m_Ctx);
    return;
  }

  // Per-edge path for asymmetric borders
  auto stroke_line = [this](const BorderEdge &edge, float x0, float y0,
                            float x1, float y1) {
    if (edge.style == BorderStyle::None || edge.width <= 0.0f ||
        edge.color.is_transparent()) {
      return;
    }
    nvgBeginPath(m_Ctx);
    nvgMoveTo(m_Ctx, x0, y0);
    nvgLineTo(m_Ctx, x1, y1);
    nvgStrokeWidth(m_Ctx, edge.width);
    nvgStrokeColor(m_Ctx, to_nvg_color(edge.color));
    nvgStroke(m_Ctx);
  };

  stroke_line(borders.top, rect.x, rect.y + borders.top.width * 0.5f,
              rect.x + rect.width, rect.y + borders.top.width * 0.5f);
  stroke_line(borders.bottom, rect.x,
              rect.y + rect.height - borders.bottom.width * 0.5f,
              rect.x + rect.width,
              rect.y + rect.height - borders.bottom.width * 0.5f);
  stroke_line(borders.left, rect.x + borders.left.width * 0.5f, rect.y,
              rect.x + borders.left.width * 0.5f, rect.y + rect.height);
  stroke_line(borders.right, rect.x + rect.width - borders.right.width * 0.5f,
              rect.y, rect.x + rect.width - borders.right.width * 0.5f,
              rect.y + rect.height);
}

void NanoVGCanvas::draw_gradient_border(RectF rect, Radii radius, float width,
                                        const LinearGradient &gradient) {
  if (m_Ctx == nullptr || rect.empty() || width <= 0.0f ||
      gradient.stops.empty()) {
    return;
  }
  const Color c0 = gradient.stops.front().color;
  const Color c1 = gradient.stops.back().color;
  if (c0.is_transparent() && c1.is_transparent()) {
    return;
  }

  const float half = width * 0.5f;
  const RectF inset{rect.x + half, rect.y + half,
                    std::max(0.0f, rect.width - width),
                    std::max(0.0f, rect.height - width)};
  const Radii r{std::max(0.0f, radius.top_left - half),
                std::max(0.0f, radius.top_right - half),
                std::max(0.0f, radius.bottom_right - half),
                std::max(0.0f, radius.bottom_left - half)};

  NVGpaint paint =
      nvgLinearGradient(m_Ctx, gradient.x0, gradient.y0, gradient.x1,
                        gradient.y1, to_nvg_color(c0), to_nvg_color(c1));
  nvgBeginPath(m_Ctx);
  add_rounded_rect_path(inset, r);
  nvgStrokeWidth(m_Ctx, width);
  nvgStrokePaint(m_Ctx, paint);
  nvgStroke(m_Ctx);
}

void NanoVGCanvas::fill_inverted_corner(RectF corner_box, Corner corner,
                                        Color color) {
  if (m_Ctx == nullptr || corner_box.empty() || color.is_transparent()) {
    return;
  }
  inverted_corner_path(corner_box, corner);
  nvgFillColor(m_Ctx, to_nvg_color(color));
  nvgFill(m_Ctx);
}

void NanoVGCanvas::draw_image_inverted_corner(ImageId image_id, RectF image_rect,
                                              RectF corner_box, Corner corner) {
  const auto it = m_Images.find(image_id);
  if (m_Ctx == nullptr || corner_box.empty() || image_rect.empty() ||
      it == m_Images.end() || it->second.nvg_handle == 0) {
    return;
  }
  inverted_corner_path(corner_box, corner);
  nvgFillPaint(m_Ctx, nvgImagePattern(m_Ctx, image_rect.x, image_rect.y, image_rect.width,
                                      image_rect.height, 0.0f, it->second.nvg_handle, 1.0f));
  nvgFill(m_Ctx);
}

void NanoVGCanvas::inverted_corner_path(RectF corner_box, Corner corner) {
  const float r = std::min(corner_box.width, corner_box.height);
  const float x = corner_box.x;
  const float y = corner_box.y;
  constexpr float kHalfPi = NVG_PI * 0.5f;

  nvgBeginPath(m_Ctx);
  switch (corner) {
  case Corner::TopLeft:
    nvgMoveTo(m_Ctx, x, y + r);
    nvgLineTo(m_Ctx, x, y);
    nvgLineTo(m_Ctx, x + r, y);
    nvgArc(m_Ctx, x + r, y + r, r, -kHalfPi, -NVG_PI, NVG_CCW);
    break;
  case Corner::TopRight:
    nvgMoveTo(m_Ctx, x, y);
    nvgLineTo(m_Ctx, x + r, y);
    nvgLineTo(m_Ctx, x + r, y + r);
    nvgArc(m_Ctx, x, y + r, r, 0.0f, -kHalfPi, NVG_CCW);
    break;
  case Corner::BottomRight:
    nvgMoveTo(m_Ctx, x + r, y);
    nvgLineTo(m_Ctx, x + r, y + r);
    nvgLineTo(m_Ctx, x, y + r);
    nvgArc(m_Ctx, x, y, r, kHalfPi, 0.0f, NVG_CCW);
    break;
  case Corner::BottomLeft:
    nvgMoveTo(m_Ctx, x + r, y + r);
    nvgLineTo(m_Ctx, x, y + r);
    nvgLineTo(m_Ctx, x, y);
    nvgArc(m_Ctx, x + r, y, r, NVG_PI, kHalfPi, NVG_CCW);
    break;
  }
  nvgClosePath(m_Ctx);
}

void NanoVGCanvas::draw_box_shadow(const BoxShadow &shadow) {
  if (m_Ctx == nullptr || shadow.box.empty() || shadow.color.is_transparent()) {
    return;
  }

  const float avg_radius =
      (shadow.radius.top_left + shadow.radius.top_right +
       shadow.radius.bottom_right + shadow.radius.bottom_left) *
      0.25f;
  const float feather = std::max(1.0f, shadow.blur);
  const float sx = shadow.box.x + shadow.offset_x - shadow.spread;
  const float sy = shadow.box.y + shadow.offset_y - shadow.spread;
  const float sw = std::max(0.0f, shadow.box.width + shadow.spread * 2.0f);
  const float sh = std::max(0.0f, shadow.box.height + shadow.spread * 2.0f);

  NVGcolor transparent = to_nvg_color(shadow.color);
  transparent.a = 0.0f;

  NVGpaint paint =
      shadow.inset
          ? nvgBoxGradient(m_Ctx, sx, sy, sw, sh, avg_radius, feather,
                           transparent, to_nvg_color(shadow.color))
          : nvgBoxGradient(m_Ctx, sx, sy, sw, sh, avg_radius + shadow.spread,
                           feather, to_nvg_color(shadow.color), transparent);

  nvgBeginPath(m_Ctx);
  if (shadow.inset) {
    add_rounded_rect_path(shadow.box, shadow.radius);
  } else {
    nvgRect(m_Ctx, sx - feather, sy - feather, sw + feather * 2.0f,
            sh + feather * 2.0f);
    add_rounded_rect_path(shadow.box, shadow.radius);
    nvgPathWinding(m_Ctx, NVG_HOLE);
  }
  nvgFillPaint(m_Ctx, paint);
  nvgFill(m_Ctx);
}

void NanoVGCanvas::draw_text(const TextDrawParams &params) {
  if (m_Ctx == nullptr || params.text.empty() || params.color.is_transparent()) {
    return;
  }

  int font_handle = m_DefaultNvgFont;
  if (auto it = m_Fonts.find(params.font_id); it != m_Fonts.end()) {
    font_handle = it->second.nvg_font;
  }
  if (font_handle < 0) {
    return;
  }

  nvgFontFaceId(m_Ctx, font_handle);
  nvgFontSize(m_Ctx, params.font_size);
  nvgTextAlign(m_Ctx, NVG_ALIGN_LEFT | NVG_ALIGN_BASELINE);
  nvgFillColor(m_Ctx, to_nvg_color(params.color));
  nvgText(m_Ctx, params.bounds.x, params.baseline_y, params.text.c_str(),
          params.text.c_str() + params.text.size());

  const Color deco_col =
      params.decoration_color.is_transparent() ? params.color
                                               : params.decoration_color;
  auto draw_line = [&](float y) {
    nvgBeginPath(m_Ctx);
    nvgMoveTo(m_Ctx, params.bounds.x, y);
    nvgLineTo(m_Ctx, params.bounds.x + params.bounds.width, y);
    nvgStrokeWidth(m_Ctx, std::max(1.0f, params.font_size * 0.06f));
    nvgStrokeColor(m_Ctx, to_nvg_color(deco_col));
    nvgStroke(m_Ctx);
  };
  if (params.underline) {
    draw_line(params.baseline_y + std::max(1.5f, params.font_size * 0.12f));
  }
  if (params.line_through) {
    draw_line(params.baseline_y - params.font_size * 0.30f);
  }
  if (params.overline) {
    draw_line(params.bounds.y + 1.0f);
  }
}

void NanoVGCanvas::upload_image(ImageId image_id, const ImageBitmap &bitmap) {
  if (m_Ctx == nullptr || !bitmap.valid()) {
    return;
  }

  auto it = m_Images.find(image_id);
  if (it != m_Images.end()) {
    if (it->second.generation == bitmap.generation &&
        it->second.width == bitmap.width &&
        it->second.height == bitmap.height) {
      return;
    }
    if (it->second.width == bitmap.width &&
        it->second.height == bitmap.height && it->second.nvg_handle != 0) {
      nvgUpdateImage(m_Ctx, it->second.nvg_handle, bitmap.rgba.data());
      it->second.generation = bitmap.generation;
      return;
    }
    if (it->second.nvg_handle != 0) {
      nvgDeleteImage(m_Ctx, it->second.nvg_handle);
    }
  }

  const int handle = nvgCreateImageRGBA(
      m_Ctx, static_cast<int>(bitmap.width), static_cast<int>(bitmap.height), 0,
      bitmap.rgba.data());
  if (handle != 0) {
    m_Images[image_id] =
        CachedImage{handle, bitmap.width, bitmap.height, bitmap.generation};
  }
}

void NanoVGCanvas::release_image(ImageId image_id) {
  auto it = m_Images.find(image_id);
  if (it != m_Images.end()) {
    if (m_Ctx != nullptr && it->second.nvg_handle != 0) {
      nvgDeleteImage(m_Ctx, it->second.nvg_handle);
    }
    m_Images.erase(it);
  }
}

void NanoVGCanvas::draw_image(ImageId image_id, RectF dst_rect,
                              Radii clip_radius, float opacity) {
  if (m_Ctx == nullptr || dst_rect.empty() || opacity <= 0.0f) {
    return;
  }
  auto it = m_Images.find(image_id);
  if (it == m_Images.end() || it->second.nvg_handle == 0) {
    return;
  }

  NVGpaint paint =
      nvgImagePattern(m_Ctx, dst_rect.x, dst_rect.y, dst_rect.width,
                      dst_rect.height, 0.0f, it->second.nvg_handle, opacity);
  nvgBeginPath(m_Ctx);
  add_rounded_rect_path(dst_rect, clip_radius);
  nvgFillPaint(m_Ctx, paint);
  nvgFill(m_Ctx);
}

void NanoVGCanvas::draw_image_region(ImageId image_id, RectF image_rect, RectF dst,
                                     Radii radii) {
  const auto it = m_Images.find(image_id);
  if (m_Ctx == nullptr || dst.empty() || image_rect.empty() || it == m_Images.end() ||
      it->second.nvg_handle == 0) {
    return;
  }
  nvgBeginPath(m_Ctx);
  add_rounded_rect_path(dst, radii);
  nvgFillPaint(m_Ctx, nvgImagePattern(m_Ctx, image_rect.x, image_rect.y, image_rect.width,
                                      image_rect.height, 0.0f, it->second.nvg_handle, 1.0f));
  nvgFill(m_Ctx);
}

void NanoVGCanvas::draw_scrollbar(RectF track_rect, RectF thumb_rect,
                                  Color track_color, Color thumb_color,
                                  bool thin) {
  if (m_Ctx == nullptr) {
    return;
  }
  if (!thin && !track_rect.empty() && !track_color.is_transparent()) {
    fill_rect(track_rect, {}, track_color);
  }
  if (!thumb_rect.empty() && !thumb_color.is_transparent()) {
    const float r = std::min(thumb_rect.width, thumb_rect.height) * 0.5f;
    fill_rect(thumb_rect, Radii{r, r, r, r}, thumb_color);
  }
}

void NanoVGCanvas::draw_checkbox_mark(RectF rect, Color color) {
  if (m_Ctx == nullptr || rect.empty() || color.is_transparent()) {
    return;
  }
  nvgBeginPath(m_Ctx);
  nvgMoveTo(m_Ctx, rect.x + rect.width * 0.2f, rect.y + rect.height * 0.52f);
  nvgLineTo(m_Ctx, rect.x + rect.width * 0.42f, rect.y + rect.height * 0.76f);
  nvgLineTo(m_Ctx, rect.x + rect.width * 0.82f, rect.y + rect.height * 0.26f);
  nvgStrokeColor(m_Ctx, to_nvg_color(color));
  nvgStrokeWidth(m_Ctx, std::max(1.5f, std::min(rect.width, rect.height) * 0.14f));
  nvgLineCap(m_Ctx, NVG_ROUND);
  nvgLineJoin(m_Ctx, NVG_ROUND);
  nvgStroke(m_Ctx);
}

void NanoVGCanvas::draw_combobox_chevron(RectF rect, Color color) {
  if (m_Ctx == nullptr || rect.empty() || color.is_transparent()) {
    return;
  }
  nvgBeginPath(m_Ctx);
  nvgMoveTo(m_Ctx, rect.x + rect.width * 0.25f, rect.y + rect.height * 0.38f);
  nvgLineTo(m_Ctx, rect.x + rect.width * 0.50f, rect.y + rect.height * 0.65f);
  nvgLineTo(m_Ctx, rect.x + rect.width * 0.75f, rect.y + rect.height * 0.38f);
  nvgStrokeColor(m_Ctx, to_nvg_color(color));
  nvgStrokeWidth(m_Ctx, std::max(1.5f, std::min(rect.width, rect.height) * 0.12f));
  nvgLineCap(m_Ctx, NVG_ROUND);
  nvgLineJoin(m_Ctx, NVG_ROUND);
  nvgStroke(m_Ctx);
}

} // namespace giraffa::raster
