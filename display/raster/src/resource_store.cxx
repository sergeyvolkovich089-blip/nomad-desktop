#include <giraffa/raster/resource_store.hxx>

#include <lunasvg.h>
#include <stb_image.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace giraffa::raster {

ResourceStore::ResourceStore() = default;
ResourceStore::~ResourceStore() = default;

std::string ResourceStore::resolve_uri(std::string_view uri,
                                       std::string_view base_uri) {
  if (uri.empty() || base_uri.empty() ||
      uri.find("://") != std::string_view::npos || uri.front() == '/') {
    return std::string(uri);
  }
  std::string out(base_uri);
  const auto slash = out.rfind('/');
  if (slash != std::string::npos) {
    out.resize(slash + 1);
  } else {
    out.push_back('/');
  }
  out.append(uri);
  return out;
}

bool ResourceStore::register_resource(std::string_view uri,
                                      protocol::ResourceKind kind,
                                      std::span<const std::uint8_t> data) {
  if (uri.empty()) {
    return false;
  }
  std::string key(uri);

  switch (kind) {
  case protocol::ResourceKind::Stylesheet:
    m_Stylesheets[key] =
        std::string(reinterpret_cast<const char *>(data.data()), data.size());
    return true;

  case protocol::ResourceKind::Image:
  case protocol::ResourceKind::Svg: {
    m_RawImages[key] = std::vector<std::uint8_t>(data.begin(), data.end());
    m_RawIsSvg[key] = (kind == protocol::ResourceKind::Svg);
    // Invalidate previously cached decoded image for this URI so it re-decodes.
    if (auto it = m_UriToImageId.find(key); it != m_UriToImageId.end()) {
      m_Images.erase(it->second);
      m_UriToImageId.erase(it);
    }
    return true;
  }

  case protocol::ResourceKind::Font:
    // Fonts are forwarded to FontEngine by DocumentSurface / RasterEngine.
    return true;
  }
  return false;
}

void ResourceStore::unregister_resource(std::string_view uri) {
  std::string key(uri);
  m_Stylesheets.erase(key);
  m_RawImages.erase(key);
  m_RawIsSvg.erase(key);
  if (auto it = m_UriToImageId.find(key); it != m_UriToImageId.end()) {
    m_Images.erase(it->second);
    m_UriToImageId.erase(it);
  }
}

const std::string *ResourceStore::find_stylesheet(std::string_view uri) const {
  auto it = m_Stylesheets.find(std::string(uri));
  if (it == m_Stylesheets.end()) {
    return nullptr;
  }
  return &it->second;
}

ImageId ResourceStore::resolve_image(std::string_view uri,
                                     std::string_view base_uri) {
  std::string key = resolve_uri(uri, base_uri);
  if (auto it = m_UriToImageId.find(key); it != m_UriToImageId.end()) {
    return it->second;
  }

  auto raw_it = m_RawImages.find(key);
  if (raw_it == m_RawImages.end()) {
    // Also try exact literal URI in case caller registered without base_uri.
    raw_it = m_RawImages.find(std::string(uri));
    if (raw_it == m_RawImages.end()) {
      return 0;
    }
    key = std::string(uri);
  }

  const auto &bytes = raw_it->second;
  if (bytes.empty()) {
    return 0;
  }

  const bool is_svg = m_RawIsSvg[key];
  ImageEntry entry;
  entry.id = m_NextImageId++;
  entry.is_svg = is_svg;

  if (is_svg) {
    entry.svg_doc = lunasvg::Document::loadFromData(
        reinterpret_cast<const char *>(bytes.data()), bytes.size());
    if (!entry.svg_doc) {
      return 0;
    }
    entry.intrinsic_w = static_cast<std::uint32_t>(
        std::max(1.0f, std::ceil(entry.svg_doc->width())));
    entry.intrinsic_h = static_cast<std::uint32_t>(
        std::max(1.0f, std::ceil(entry.svg_doc->height())));
  } else {
    int w = 0;
    int h = 0;
    int channels = 0;
    unsigned char *decoded =
        stbi_load_from_memory(bytes.data(), static_cast<int>(bytes.size()), &w,
                              &h, &channels, 4);
    if (decoded == nullptr || w <= 0 || h <= 0) {
      if (decoded != nullptr) {
        stbi_image_free(decoded);
      }
      return 0;
    }
    entry.intrinsic_w = static_cast<std::uint32_t>(w);
    entry.intrinsic_h = static_cast<std::uint32_t>(h);
    entry.bitmap.width = entry.intrinsic_w;
    entry.bitmap.height = entry.intrinsic_h;
    entry.bitmap.rgba.assign(decoded,
                             decoded + static_cast<std::size_t>(w) * h * 4U);
    entry.bitmap.generation = 1;
    stbi_image_free(decoded);
  }

  const ImageId id = entry.id;
  m_UriToImageId[key] = id;
  m_Images.emplace(id, std::move(entry));
  return id;
}

ImageId ResourceStore::load_inline_svg(std::string_view svg_markup) {
  if (svg_markup.empty()) {
    return 0;
  }
  auto doc = lunasvg::Document::loadFromData(svg_markup.data(),
                                             svg_markup.size());
  if (!doc) {
    return 0;
  }

  ImageEntry entry;
  entry.id = m_NextImageId++;
  entry.is_svg = true;
  entry.intrinsic_w =
      static_cast<std::uint32_t>(std::max(1.0f, std::ceil(doc->width())));
  entry.intrinsic_h =
      static_cast<std::uint32_t>(std::max(1.0f, std::ceil(doc->height())));
  entry.svg_doc = std::move(doc);

  const ImageId id = entry.id;
  m_Images.emplace(id, std::move(entry));
  return id;
}

bool ResourceStore::get_image_size(ImageId id, std::uint32_t &out_w,
                                   std::uint32_t &out_h) const noexcept {
  auto it = m_Images.find(id);
  if (it == m_Images.end()) {
    return false;
  }
  out_w = it->second.intrinsic_w;
  out_h = it->second.intrinsic_h;
  return true;
}

const ImageBitmap *
ResourceStore::acquire_bitmap(ImageId id, std::uint32_t target_w,
                              std::uint32_t target_h,
                              std::string_view svg_override_css) {
  auto it = m_Images.find(id);
  if (it == m_Images.end()) {
    return nullptr;
  }

  auto &entry = it->second;
  if (!entry.is_svg) {
    return entry.bitmap.valid() ? &entry.bitmap : nullptr;
  }
  if (!entry.svg_doc) {
    return nullptr;
  }

  const std::uint32_t w = (target_w > 0) ? target_w : entry.intrinsic_w;
  const std::uint32_t h = (target_h > 0) ? target_h : entry.intrinsic_h;

  if (entry.bitmap.valid() && entry.bitmap.width == w &&
      entry.bitmap.height == h && entry.last_svg_css == svg_override_css) {
    return &entry.bitmap;
  }

  if (!svg_override_css.empty() && entry.last_svg_css != svg_override_css) {
    entry.svg_doc->applyStyleSheet(std::string(svg_override_css));
    entry.last_svg_css = std::string(svg_override_css);
  }

  auto bmp = entry.svg_doc->renderToBitmap(static_cast<int>(w),
                                           static_cast<int>(h));
  if (bmp.isNull()) {
    return nullptr;
  }
  bmp.convertToRGBA();

  entry.bitmap.width = static_cast<std::uint32_t>(bmp.width());
  entry.bitmap.height = static_cast<std::uint32_t>(bmp.height());
  const std::size_t total =
      static_cast<std::size_t>(entry.bitmap.width) * entry.bitmap.height * 4U;
  entry.bitmap.rgba.assign(bmp.data(), bmp.data() + total);
  ++entry.bitmap.generation;
  return &entry.bitmap;
}

} // namespace giraffa::raster
