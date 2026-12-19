#include "folder_art.hxx"

#include <sstream>
#include <vector>

namespace giraffa::filer {
namespace {

std::string escape_attr(std::string_view s) {
  std::string out;
  out.reserve(s.size() + 8);
  for (char c : s) {
    switch (c) {
    case '&': out += "&amp;"; break;
    case '<': out += "&lt;"; break;
    case '>': out += "&gt;"; break;
    case '"': out += "&quot;"; break;
    default: out.push_back(c); break;
    }
  }
  return out;
}

constexpr std::string_view kCss = R"(
/* Folder icon in the Windows 7 / GNOME spirit: back wall with a tab, a couple
   of the folder's photos (or paper sheets) peeking out, front wall on top. */
.folder-art { position: relative; width: 126px; height: 84px; }
.folder-back {
  position: absolute; left: 6px; top: 10px; width: 114px; height: 68px;
  border-radius: 3px 7px 7px 7px; background: #B8913A;
}
.folder-tab {
  position: absolute; left: 6px; top: 3px; width: 46px; height: 10px;
  border-radius: 5px 5px 0 0; background: #B8913A;
}
.peek {
  position: absolute; width: 62px; height: 46px; border-radius: 3px;
  border: 3px solid #F7F7F2; background: #2A3242;
  box-shadow: 0 2px 6px rgba(0, 0, 0, 0.45);
}
.peek-1 { left: 16px; top: 14px; transform: rotate(-6deg); }
.peek-2 { left: 50px; top: 9px; transform: rotate(5deg); }
.peek-solo { left: 32px; top: 10px; }
.sheet {
  position: absolute; width: 52px; height: 54px; border-radius: 2px;
  background: #F3F1EA; border-top: 3px solid #7798BD;
  box-shadow: 0 1px 4px rgba(0, 0, 0, 0.35);
  padding: 7px 6px; display: flex; flex-direction: column; gap: 4px;
}
.sheet-line { height: 2px; border-radius: 1px; background: #B9BCC4; }
.sheet-1 { left: 22px; top: 12px; }
.sheet-2 { left: 52px; top: 8px; }
.folder-front {
  position: absolute; left: 2px; top: 38px; width: 122px; height: 45px; /* +1px border = 84 */
  border-radius: 6px; background: #EAD39C;
  border-top: 1px solid #FFF3D0;
  box-shadow: 0 -2px 6px rgba(0, 0, 0, 0.30);
}
.folder-count {
  position: absolute; right: 8px; bottom: 6px; padding: 1px 6px;
  border-radius: 8px; background: rgba(43, 32, 8, 0.78);
  color: #FFF3D0; font-size: 9px; font-weight: 700;
}
)";

} // namespace

std::string_view folder_art_css() { return kCss; }

std::string folder_art_html(const vfs::FolderPreview &preview) {
  std::vector<std::string> photos;
  for (const auto &child : preview.items) {
    if (child.thumbnail.kind == vfs::ThumbnailKind::ImageUri &&
        !child.thumbnail.uri.empty()) {
      photos.push_back(child.thumbnail.uri);
    }
  }
  std::ostringstream h;
  h << "<div class=\"folder-art\"><div class=\"folder-tab\"></div>"
       "<div class=\"folder-back\"></div>";
  if (photos.size() >= 2) {
    h << "<img class=\"peek peek-1\" src=\"" << escape_attr(photos[0])
      << "\" /><img class=\"peek peek-2\" src=\"" << escape_attr(photos[1])
      << "\" />";
  } else if (photos.size() == 1) {
    h << "<img class=\"peek peek-solo\" src=\"" << escape_attr(photos[0]) << "\" />";
  } else {
    // No pictures: paper sheets, tinted by the kind of file inside.
    for (std::size_t k = 0; k < preview.items.size() && k < 2; ++k) {
      const auto &accent = preview.items[k].thumbnail.accent_hex;
      h << "<div class=\"sheet sheet-" << (k + 1) << "\"";
      if (!accent.empty()) {
        h << " style=\"border-top-color:" << escape_attr(accent) << "\"";
      }
      h << "><div class=\"sheet-line\"></div><div class=\"sheet-line\"></div>"
           "<div class=\"sheet-line\"></div></div>";
    }
  }
  h << "<div class=\"folder-front\">";
  if (preview.total_items > 0) {
    h << "<span class=\"folder-count\">" << preview.total_items << "</span>";
  }
  h << "</div></div>";
  return h.str();
}

} // namespace giraffa::filer
