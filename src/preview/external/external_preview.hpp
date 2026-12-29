#pragma once

#include "preview/preview_support.hpp"

namespace files {

// Opens a file in another installed APPLaunch app.
//
// A usable .desktop entry in the APPLaunch applications folder that lists
// MimeType=... (for example "application/pdf;") or X-Files-Extensions=...
// (for example ".pdf;.xps;") becomes the handler for those files. Files runs
// its Exec with the file path in place of each %f/%F/%u/%U field code (or as
// the last argument if none is present), stops drawing until that app exits
// and ignores the keyboard meanwhile.
std::unique_ptr<PreviewSupport> createExternalPreviewSupport();

}  // namespace files
