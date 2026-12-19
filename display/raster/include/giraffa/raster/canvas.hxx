#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace giraffa::raster {

using FontId = std::uint64_t;
using ImageId = std::uint64_t;

struct Color {
  std::uint8_t r = 0;
  std::uint8_t g = 0;
  std::uint8_t b = 0;
  std::uint8_t a = 255;

  [[nodiscard]] bool is_transparent() const noexcept { return a == 0; }
};

struct RectF {
  float x = 0.0f;
  float y = 0.0f;
  float width = 0.0f;
  float height = 0.0f;

  [[nodiscard]] bool empty() const noexcept {
    return width <= 0.0f || height <= 0.0f;
  }
};

struct Radii {
  float top_left = 0.0f;
  float top_right = 0.0f;
  float bottom_right = 0.0f;
  float bottom_left = 0.0f;

  [[nodiscard]] bool is_zero() const noexcept {
    return top_left <= 0.0f && top_right <= 0.0f && bottom_right <= 0.0f &&
           bottom_left <= 0.0f;
  }
};

struct Transform2D {
  float xx = 1.0f;
  float yx = 0.0f;
  float xy = 0.0f;
  float yy = 1.0f;
  float x0 = 0.0f;
  float y0 = 0.0f;
};

struct GradientStop {
  float offset = 0.0f;
  Color color;
};

struct LinearGradient {
  float x0 = 0.0f;
  float y0 = 0.0f;
  float x1 = 0.0f;
  float y1 = 0.0f;
  std::vector<GradientStop> stops;
};

struct RadialGradient {
  float cx = 0.0f;
  float cy = 0.0f;
  float radius = 0.0f;
  std::vector<GradientStop> stops;
};

enum class Corner : std::uint8_t {
  TopLeft = 0,
  TopRight,
  BottomRight,
  BottomLeft,
};

enum class BorderStyle : std::uint8_t {
  None = 0,
  Solid,
  Dashed,
  Dotted,
  Double,
};

struct BorderEdge {
  float width = 0.0f;
  BorderStyle style = BorderStyle::None;
  Color color;
};

struct Borders {
  BorderEdge top;
  BorderEdge right;
  BorderEdge bottom;
  BorderEdge left;
  Radii radius;
};

struct BoxShadow {
  RectF box;
  Radii radius;
  float offset_x = 0.0f;
  float offset_y = 0.0f;
  float blur = 0.0f;
  float spread = 0.0f;
  Color color;
  bool inset = false;
};

struct ImageBitmap {
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  /// Unpremultiplied RGBA8888 pixel data (width * height * 4 bytes).
  std::vector<std::uint8_t> rgba;
  /// Monotonically incremented when pixels change (used by GPU texture caches).
  std::uint64_t generation = 1;

  [[nodiscard]] bool valid() const noexcept {
    return width > 0 && height > 0 &&
           rgba.size() >= static_cast<std::size_t>(width) * height * 4U;
  }
};

struct TextDrawParams {
  FontId font_id = 0;
  float font_size = 16.0f;
  RectF bounds;
  float baseline_y = 0.0f;
  Color color;
  std::string text;
  bool underline = false;
  bool line_through = false;
  bool overline = false;
  Color decoration_color;
};

/// Backend-agnostic 2D vector & compositing canvas interface.
/// Implemented by DisplayList (recording), NanoVGCanvas (Vulkan/GL), and
/// future custom GPU or software rasterizers.
class ICanvas2D {
public:
  virtual ~ICanvas2D() = default;

  virtual void save() = 0;
  virtual void restore() = 0;

  virtual void clip_rect(RectF rect, Radii radius = {}) = 0;
  virtual void concat_transform(Transform2D matrix) = 0;
  virtual void multiply_opacity(float alpha) = 0;

  virtual void fill_rect(RectF rect, Radii radius, Color color) = 0;
  virtual void fill_linear_gradient(RectF rect, Radii radius,
                                    const LinearGradient &gradient) = 0;
  virtual void fill_radial_gradient(RectF rect, Radii radius,
                                    const RadialGradient &gradient) = 0;
  virtual void draw_borders(RectF rect, const Borders &borders) = 0;
  /// Draws a uniform-width rounded border stroked with a linear gradient
  /// (e.g. directional top-lit rim light). Default falls back to solid border.
  virtual void draw_gradient_border(RectF rect, Radii radius, float width,
                                    const LinearGradient &gradient) {
    if (width <= 0.0f || gradient.stops.empty()) {
      return;
    }
    Borders b;
    const BorderEdge edge{width, BorderStyle::Solid, gradient.stops.front().color};
    b.top = edge;
    b.right = edge;
    b.bottom = edge;
    b.left = edge;
    b.radius = radius;
    draw_borders(rect, b);
  }
  /// Fills the outer concave fillet outside a rounded corner inside `corner_box`.
  /// Used to cleanly mask underlying surfaces behind an inverted panel corner.
  virtual void fill_inverted_corner(RectF corner_box, Corner corner,
                                    Color color) {
    (void)corner_box;
    (void)corner;
    (void)color;
  }
  virtual void draw_box_shadow(const BoxShadow &shadow) = 0;

  virtual void draw_text(const TextDrawParams &params) = 0;

  /// Draws an image identified by `image_id` (registered via upload_image or
  /// looked up by the backend from a ResourceStore).
  virtual void draw_image(ImageId image_id, RectF dst_rect,
                          Radii clip_radius = {}, float opacity = 1.0f) = 0;

  /// Draws the part of an image that falls into `dst`, the whole image being
  /// laid over `image_rect`.
  virtual void draw_image_region(ImageId image_id, RectF image_rect, RectF dst,
                                 Radii radii = {}) {
    save();
    clip_rect(dst, radii);
    draw_image(image_id, image_rect);
    restore();
  }

  /// fill_inverted_corner() with an image laid over `image_rect`.
  virtual void draw_image_inverted_corner(ImageId image_id, RectF image_rect,
                                          RectF corner_box, Corner corner) {
    (void)image_id;
    (void)image_rect;
    (void)corner_box;
    (void)corner;
  }

  /// Uploads or updates an RGBA8888 image backing `image_id` in the backend.
  virtual void upload_image(ImageId image_id, const ImageBitmap &bitmap) = 0;
  virtual void release_image(ImageId image_id) = 0;

  virtual void draw_scrollbar(RectF track_rect, RectF thumb_rect,
                              Color track_color, Color thumb_color,
                              bool thin) = 0;
  virtual void draw_checkbox_mark(RectF rect, Color color) = 0;
  virtual void draw_combobox_chevron(RectF rect, Color color) = 0;
};

} // namespace giraffa::raster
