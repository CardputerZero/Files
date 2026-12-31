#pragma once

#include "core/files_types.hpp"
#include "preview/external/external_handler.hpp"
#include "preview/external/open_with_defaults.hpp"
#include "preview/preview_support.hpp"
#include <tools/observable/single_observable.hpp>
#include <memory>
#include <string>
#include <vector>

namespace files {

class FilePreviewModel {
public:
    FilePreviewModel();

    smooth_ui_toolkit::SingleObservable<PreviewPage*>& page()
    {
        return _page_observable;
    }

    bool open(const FileEntry& file);
    bool openBuiltin(const FileEntry& file);
    bool openExternal(const FileEntry& file, const ExternalHandler& handler);
    bool openInfo(const FileEntry& file);
    std::vector<ExternalHandler> externalHandlers(const FileEntry& file) const;
    std::string defaultHandler(const FileEntry& file) const;
    bool hasDefaultHandler(const FileEntry& file) const;
    bool setDefaultHandler(const FileEntry& file, const std::string& value);
    bool clearDefaultHandler(const FileEntry& file);
    void close();

private:
    PreviewRegistry _registry;
    OpenWithDefaults _open_with_defaults;
    std::unique_ptr<PreviewPage> _page;
    smooth_ui_toolkit::SingleObservable<PreviewPage*> _page_observable{nullptr};
};

}  // namespace files
