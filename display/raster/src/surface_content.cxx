#include <giraffa/raster/surface_content.hxx>

#include <cstring>

namespace giraffa::raster {

// ============================================================================
// PixelSurfaceContent
// ============================================================================

bool PixelSurfaceContent::commit_pixels(std::uint32_t width,
                                        std::uint32_t height,
                                        std::uint32_t stride,
                                        protocol::PixelFormat format,
                                        std::span<const std::uint8_t> bytes) {
  if (width == 0 || height == 0 || format == protocol::PixelFormat::Unknown) {
    return false;
  }
  const std::size_t row_bytes = static_cast<std::size_t>(width) * 4U;
  if (stride < row_bytes) {
    return false;
  }
  const std::size_t required =
      static_cast<std::size_t>(stride) * static_cast<std::size_t>(height - 1) +
      row_bytes;
  if (bytes.size() < required) {
    return false;
  }

  m_Frame.width = width;
  m_Frame.height = height;
  m_Frame.stride = stride;
  m_Frame.format = format;
  m_Frame.data.assign(bytes.data(), bytes.data() + required);
  ++m_Frame.generation;
  return true;
}

const ImageBitmap &PixelSurfaceContent::rgba_bitmap() const {
  if (!m_Frame.valid()) {
    m_RgbaCache = {};
    return m_RgbaCache;
  }
  if (m_RgbaCacheGen == m_Frame.generation && m_RgbaCache.valid()) {
    return m_RgbaCache;
  }

  const std::size_t row_bytes = static_cast<std::size_t>(m_Frame.width) * 4U;
  m_RgbaCache.width = m_Frame.width;
  m_RgbaCache.height = m_Frame.height;
  m_RgbaCache.rgba.resize(row_bytes * m_Frame.height);
  m_RgbaCache.generation = m_Frame.generation;

  for (std::uint32_t y = 0; y < m_Frame.height; ++y) {
    const std::uint8_t *srow =
        m_Frame.data.data() + static_cast<std::size_t>(y) * m_Frame.stride;
    std::uint8_t *drow =
        m_RgbaCache.rgba.data() + static_cast<std::size_t>(y) * row_bytes;

    if (m_Frame.format == protocol::PixelFormat::RGBA8888) {
      std::memcpy(drow, srow, row_bytes);
      continue;
    }

    for (std::uint32_t x = 0; x < m_Frame.width; ++x) {
      const std::uint8_t *sp = srow + x * 4U;
      std::uint8_t *dp = drow + x * 4U;
      switch (m_Frame.format) {
      case protocol::PixelFormat::BGRA8888:
        dp[0] = sp[2];
        dp[1] = sp[1];
        dp[2] = sp[0];
        dp[3] = sp[3];
        break;
      case protocol::PixelFormat::RGBX8888:
        dp[0] = sp[0];
        dp[1] = sp[1];
        dp[2] = sp[2];
        dp[3] = 255;
        break;
      case protocol::PixelFormat::BGRX8888:
        dp[0] = sp[2];
        dp[1] = sp[1];
        dp[2] = sp[0];
        dp[3] = 255;
        break;
      case protocol::PixelFormat::ARGB8888:
        dp[0] = sp[1];
        dp[1] = sp[2];
        dp[2] = sp[3];
        dp[3] = sp[0];
        break;
      case protocol::PixelFormat::XRGB8888:
        dp[0] = sp[1];
        dp[1] = sp[2];
        dp[2] = sp[3];
        dp[3] = 255;
        break;
      case protocol::PixelFormat::RGBA8888:
      case protocol::PixelFormat::Unknown:
      default:
        break;
      }
    }
  }

  m_RgbaCacheGen = m_Frame.generation;
  return m_RgbaCache;
}

void PixelSurfaceContent::paint(ICanvas2D &canvas, RectF dst_rect,
                                Radii clip_radius) {
  if (!m_Frame.valid() || dst_rect.empty()) {
    return;
  }
  const auto &bmp = rgba_bitmap();
  if (!bmp.valid()) {
    return;
  }
  canvas.upload_image(m_ImageId, bmp);
  canvas.draw_image(m_ImageId, dst_rect, clip_radius, 1.0f);
}

// ============================================================================
// DocumentSurfaceContent
// ============================================================================

DocumentSurfaceContent::DocumentSurfaceContent(FontEngine &fonts,
                                               ResourceStore *shared_resources)
    : m_Document(fonts, shared_resources) {}

void DocumentSurfaceContent::set_viewport(std::uint32_t width,
                                          std::uint32_t height,
                                          float scale_factor) {
  m_Document.set_viewport(width, height, scale_factor);
}

void DocumentSurfaceContent::set_locale(const i18n::LocaleId &locale) {
  m_Document.set_locale(locale);
}

void DocumentSurfaceContent::set_theme_css(std::string_view css) {
  m_Document.set_theme_css(std::string(css));
}

void DocumentSurfaceContent::update_presentation_state(
    std::string_view object_uri, bool stale, std::string_view new_label) {
  m_Document.update_presentation_state(object_uri, stale, new_label);
}

std::shared_ptr<const objects::PresentationSnapshot>
DocumentSurfaceContent::presentation_snapshot() {
  return m_Document.ensure_presentation_snapshot();
}

void DocumentSurfaceContent::paint(ICanvas2D &canvas, RectF dst_rect,
                                   Radii clip_radius) {
  if (!m_Document.has_document() || dst_rect.empty()) {
    return;
  }
  canvas.save();
  canvas.clip_rect(dst_rect, clip_radius);
  canvas.concat_transform(
      Transform2D{1.0f, 0.0f, 0.0f, 1.0f, dst_rect.x, dst_rect.y});
  m_Document.paint(canvas);
  canvas.restore();
}

std::vector<SemanticUiEvent>
DocumentSurfaceContent::on_pointer_move(float x, float y, std::uint32_t mods) {
  m_Document.on_pointer_move(x, y, mods);
  return m_Document.drain_ui_events();
}

std::vector<SemanticUiEvent>
DocumentSurfaceContent::on_pointer_button(std::uint32_t button, bool pressed,
                                          float x, float y,
                                          std::uint32_t mods) {
  m_Document.on_pointer_button(button, pressed, x, y, mods);
  return m_Document.drain_ui_events();
}

std::vector<SemanticUiEvent> DocumentSurfaceContent::on_pointer_leave() {
  m_Document.on_pointer_leave();
  return m_Document.drain_ui_events();
}

bool DocumentSurfaceContent::on_scroll(float dx, float dy, float x, float y) {
  return m_Document.on_scroll(dx, dy, x, y);
}

// ============================================================================
// WorkerSurfaceContent
// ============================================================================

void WorkerSurfaceContent::set_viewport(std::uint32_t width,
                                        std::uint32_t height,
                                        float scale_factor) {
  if (m_Worker != nullptr) {
    m_Worker->post_set_viewport(width, height, scale_factor);
  }
}

void WorkerSurfaceContent::set_locale(const i18n::LocaleId &locale) {
  if (m_Worker != nullptr) {
    m_Worker->post_set_locale(locale);
  }
}

void WorkerSurfaceContent::update_presentation_state(
    std::string_view object_uri, bool stale, std::string_view new_label) {
  if (m_Worker != nullptr) {
    m_Worker->post_update_presentation_state(std::string(object_uri), stale,
                                             std::string(new_label));
  }
}

std::shared_ptr<const objects::PresentationSnapshot>
WorkerSurfaceContent::presentation_snapshot() {
  if (m_Worker == nullptr) {
    return nullptr;
  }
  if (auto frame = m_Worker->latest_snapshot()) {
    return frame->presentations;
  }
  return nullptr;
}

void WorkerSurfaceContent::paint(ICanvas2D &canvas, RectF dst_rect,
                                 Radii clip_radius) {
  if (m_Worker == nullptr || dst_rect.empty()) {
    return;
  }
  if (auto frame = m_Worker->latest_snapshot(); frame && frame->display_list) {
    canvas.save();
    canvas.clip_rect(dst_rect, clip_radius);
    canvas.concat_transform(
        Transform2D{1.0f, 0.0f, 0.0f, 1.0f, dst_rect.x, dst_rect.y});
    frame->display_list->replay(canvas);
    canvas.restore();
  }
}

std::vector<SemanticUiEvent>
WorkerSurfaceContent::on_pointer_move(float x, float y, std::uint32_t mods) {
  if (m_Worker != nullptr) {
    m_Worker->post_pointer_move(x, y, mods);
  }
  return {};
}

std::vector<SemanticUiEvent>
WorkerSurfaceContent::on_pointer_button(std::uint32_t button, bool pressed,
                                        float x, float y, std::uint32_t mods) {
  if (m_Worker != nullptr) {
    m_Worker->post_pointer_button(button, pressed, x, y, mods);
  }
  return {};
}

bool WorkerSurfaceContent::on_scroll(float dx, float dy, float x, float y) {
  if (m_Worker != nullptr) {
    m_Worker->post_scroll(dx, dy, x, y);
    return true;
  }
  return false;
}

} // namespace giraffa::raster
