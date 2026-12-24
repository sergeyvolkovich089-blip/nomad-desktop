#pragma once

#include <giraffa/protocol/document_mode_generated.h>
#include <giraffa/raster/canvas.hxx>
#include <giraffa/raster/glass.hxx>

#include <cstdint>
#include <functional>
#include <optional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace lunasvg {
class Document;
}

namespace giraffa::raster {

/// Stores binary resources registered by clients (images, SVGs, CSS stylesheets,
/// fonts) and decodes/rasterizes images & inline SVGs on demand into RGBA8888.
class ResourceStore {
public:
  ResourceStore();
  ~ResourceStore();

  ResourceStore(const ResourceStore &) = delete;
  ResourceStore &operator=(const ResourceStore &) = delete;

  /// Registers or replaces a URI resource (Image, Svg, Stylesheet, Font).
  bool register_resource(std::string_view uri, protocol::ResourceKind kind,
                         std::span<const std::uint8_t> data);

  void unregister_resource(std::string_view uri);

  /// Drops any cached decoded image or miss entry for `uri` so the next
  /// resolve_image() reloads fresh bytes from the URI loader.
  void invalidate_uri(std::string_view uri);

  /// Looks up a stylesheet registered at `uri`.
  [[nodiscard]] const std::string *find_stylesheet(std::string_view uri) const;

  /// Resolves or decodes an image/SVG resource by `uri` and returns an ImageId
  /// (0 if not found or decoding failed).
  [[nodiscard]] ImageId resolve_image(std::string_view uri,
                                      std::string_view base_uri = {});

  /// Parses an inline `<svg>...</svg>` snippet via LunaSVG and returns an ImageId.
  [[nodiscard]] ImageId load_inline_svg(std::string_view svg_markup);

  /// Returns intrinsic size (in CSS pixels) of a loaded image or inline SVG.
  [[nodiscard]] bool get_image_size(ImageId id, std::uint32_t &out_w,
                                    std::uint32_t &out_h) const noexcept;

  /// Returns decoded RGBA8888 bitmap for `id`. For SVGs, rasterizes at the
  /// requested physical pixel size (cached per size).
  [[nodiscard]] const ImageBitmap *
  acquire_bitmap(ImageId id, std::uint32_t target_w = 0,
                 std::uint32_t target_h = 0,
                 std::string_view svg_override_css = {});

  /// Loads bytes for URIs nobody registered (e.g. `app://giraffa-filer/icon/active`).
  using UriLoader = std::function<std::optional<std::vector<std::uint8_t>>(
      std::string_view uri)>;

  /// Installs the platform URI loader used by resolve_image() on a miss.
  /// Results (including misses) are cached per URI, so the loader's I/O runs
  /// at most once per URI on the calling (WM / raster) thread.
  void set_uri_loader(UriLoader loader);

  /// The wallpaper as glass shows it; the shell keeps it up to date.
  [[nodiscard]] Glass &glass() noexcept { return m_Glass; }
  [[nodiscard]] const Glass &glass() const noexcept { return m_Glass; }

  /// Resolves a relative `uri` against `base_uri`.
  [[nodiscard]] static std::string resolve_uri(std::string_view uri,
                                               std::string_view base_uri);

private:
  struct ImageEntry {
    ImageId id = 0;
    bool is_svg = false;
    std::uint32_t intrinsic_w = 0;
    std::uint32_t intrinsic_h = 0;
    std::unique_ptr<lunasvg::Document> svg_doc;
    std::string svg_source;
    ImageBitmap bitmap;
    ImageBitmap scaled_bitmap;
    std::string last_svg_css;
  };

  Glass m_Glass;
  UriLoader m_UriLoader;
  std::unordered_map<std::string, bool> m_LoaderMisses;
  std::unordered_map<std::string, std::string> m_Stylesheets;
  std::unordered_map<std::string, std::vector<std::uint8_t>> m_RawImages;
  std::unordered_map<std::string, ImageId> m_UriToImageId;
  std::unordered_map<ImageId, ImageEntry> m_Images;
  ImageId m_NextImageId = 1;
};

} // namespace giraffa::raster
