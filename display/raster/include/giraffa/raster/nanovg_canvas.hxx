#pragma once

#include <giraffa/raster/canvas.hxx>

#include <nanovg.h>

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace giraffa::raster {

/// NanoVG implementation of ICanvas2D.
/// Works identically with nanovg::vk (Vulkan) and nanovg::gl (OpenGL).
/// Caller owns the NVGcontext* and must destroy NanoVGCanvas before nvgDelete*.
class NanoVGCanvas final : public ICanvas2D {
public:
  explicit NanoVGCanvas(NVGcontext *ctx) noexcept;
  ~NanoVGCanvas() override;

  NanoVGCanvas(const NanoVGCanvas &) = delete;
  NanoVGCanvas &operator=(const NanoVGCanvas &) = delete;

  /// Registers a font face in NanoVG mapped to `font_id` so draw_text() uses it.
  /// Copies `font_bytes` into an owned buffer kept alive for NanoVG's lifetime.
  bool register_font(FontId font_id, std::string_view name,
                     std::span<const std::uint8_t> font_bytes);

  void clear_cached_images() noexcept;

  // ICanvas2D overrides
  void save() override;
  void restore() override;
  void clip_rect(RectF rect, Radii radius = {}) override;
  void concat_transform(Transform2D matrix) override;
  void multiply_opacity(float alpha) override;
  void fill_rect(RectF rect, Radii radius, Color color) override;
  void fill_linear_gradient(RectF rect, Radii radius,
                            const LinearGradient &gradient) override;
  void fill_radial_gradient(RectF rect, Radii radius,
                            const RadialGradient &gradient) override;
  void draw_borders(RectF rect, const Borders &borders) override;
  void draw_gradient_border(RectF rect, Radii radius, float width,
                            const LinearGradient &gradient) override;
  void fill_inverted_corner(RectF corner_box, Corner corner,
                            Color color) override;
  void draw_box_shadow(const BoxShadow &shadow) override;
  void draw_text(const TextDrawParams &params) override;
  void draw_image(ImageId image_id, RectF dst_rect, Radii clip_radius = {},
                  float opacity = 1.0f) override;
  void draw_image_region(ImageId image_id, RectF image_rect, RectF dst,
                         Radii radii = {}) override;
  void draw_image_inverted_corner(ImageId image_id, RectF image_rect,
                                  RectF corner_box, Corner corner) override;
  void upload_image(ImageId image_id, const ImageBitmap &bitmap) override;
  void release_image(ImageId image_id) override;
  void draw_scrollbar(RectF track_rect, RectF thumb_rect, Color track_color,
                      Color thumb_color, bool thin) override;
  void draw_checkbox_mark(RectF rect, Color color) override;
  void draw_combobox_chevron(RectF rect, Color color) override;

private:
  void inverted_corner_path(RectF corner_box, Corner corner);
  struct CachedImage {
    int nvg_handle = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint64_t generation = 0;
  };

  struct CachedFont {
    int nvg_font = -1;
    std::vector<std::uint8_t> data;
  };

  void add_rounded_rect_path(RectF rect, Radii radius);

  NVGcontext *m_Ctx = nullptr;
  std::unordered_map<ImageId, CachedImage> m_Images;
  std::unordered_map<FontId, CachedFont> m_Fonts;
  int m_DefaultNvgFont = -1;
  std::vector<float> m_OpacityStack{1.0f};
};

} // namespace giraffa::raster
