#include "models/file_preview_model.hpp"

#include "preview/external/external_preview.hpp"
#include <spdlog/spdlog.h>

namespace files {

FilePreviewModel::FilePreviewModel()
{
    _open_with_defaults.load();
}

bool FilePreviewModel::open(const FileEntry& file)
{
    if (!isRegularPreviewFile(file)) {
        spdlog::info("FilePreviewModel: refusing non-regular preview path='{}'", file.path);
        close();
        return false;
    }

    _page = _registry.open(file);
    _page_observable.set(_page.get());
    return _page != nullptr;
}

bool FilePreviewModel::openBuiltin(const FileEntry& file)
{
    if (!isRegularPreviewFile(file)) {
        spdlog::info("FilePreviewModel: refusing non-regular preview path='{}'", file.path);
        close();
        return false;
    }

    _page = _registry.openBuiltin(file);
    _page_observable.set(_page.get());
    return _page != nullptr;
}

bool FilePreviewModel::openExternal(const FileEntry& file, const ExternalHandler& handler)
{
    if (!isRegularPreviewFile(file)) {
        spdlog::info("FilePreviewModel: refusing non-regular preview path='{}'", file.path);
        close();
        return false;
    }

    _page = createExternalPreviewPage(file, handler);
    _page_observable.set(_page.get());
    return _page != nullptr;
}

bool FilePreviewModel::openInfo(const FileEntry& file)
{
    _page = _registry.openWithSupport(file, "info");
    _page_observable.set(_page.get());
    return _page != nullptr;
}

std::vector<ExternalHandler> FilePreviewModel::externalHandlers(const FileEntry& file) const
{
    if (!isRegularPreviewFile(file)) {
        return {};
    }
    return findExternalHandlers(file.extension);
}

std::string FilePreviewModel::defaultHandler(const FileEntry& file) const
{
    return _open_with_defaults.get(file.extension);
}

bool FilePreviewModel::hasDefaultHandler(const FileEntry& file) const
{
    return _open_with_defaults.has(file.extension);
}

bool FilePreviewModel::setDefaultHandler(const FileEntry& file, const std::string& value)
{
    return _open_with_defaults.set(file.extension, value);
}

bool FilePreviewModel::clearDefaultHandler(const FileEntry& file)
{
    return _open_with_defaults.clear(file.extension);
}

void FilePreviewModel::close()
{
    if (_page) {
        _page->detach();
    }
    _page.reset();
    _page_observable.set(nullptr);
}

}  // namespace files
