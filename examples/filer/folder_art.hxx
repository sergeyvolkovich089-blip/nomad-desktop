#pragma once

// Folder icon for giraffa-filer, in the Windows 7 / GNOME spirit: a back wall
// with a tab, a couple of the folder's photos peeking out (or paper sheets if
// there are no pictures), and the front wall with the item count on top.

#include <giraffa/vfs/thumbnail_backend.hxx>

#include <string>
#include <string_view>

namespace giraffa::filer {

/// HTML for one folder icon. Uses the first two pictures of `preview` (the
/// thumbnailer orders them pseudo-randomly but stably per folder).
[[nodiscard]] std::string folder_art_html(const vfs::FolderPreview &preview);

/// CSS for folder_art_html(); appended to the filer stylesheet.
[[nodiscard]] std::string_view folder_art_css();

} // namespace giraffa::filer
