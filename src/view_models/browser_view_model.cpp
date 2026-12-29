#include "view_models/browser_view_model.hpp"

#include "models/file_type_registry.hpp"
#include <spdlog/spdlog.h>
#include <algorithm>
#include <filesystem>
#include <string>
#include <utility>

namespace files {
namespace {

constexpr uint32_t kHoldRepeatDelayMs = 320;
constexpr uint32_t kHoldRepeatMs      = 90;
// Leave one row of context when paging through the five-row browser window.
constexpr int kBrowserPageStep = 4;

std::string desktopFileName(const ExternalHandler& handler)
{
    return std::filesystem::path(handler.desktopFile).filename().string();
}

}  // namespace

BrowserViewModel::BrowserViewModel(FilesRouter& router, FilesModel& model) : ViewModel(router), _model(model)
{
}

void BrowserViewModel::onEnter()
{
    clearHeldSelection();
    _magic_count = 0;
    spdlog::info("BrowserViewModel enter: {}", _model.browser().currentDirectory().get());
    _model.browser().refresh(true);
    if (!_deferred_status.empty()) {
        const std::string message = std::move(_deferred_status);
        _deferred_status.clear();
        _model.browser().status().set(message);
    }
}

void BrowserViewModel::onKey(uint32_t key)
{
    if (_pending_open_with.get().active) {
        switch (key) {
            case files_key::Up:
                selectPreviousOpenWith();
                break;
            case files_key::Down:
                selectNextOpenWith();
                break;
            case '\x1b':
            case files_key::Left:
                cancelOpenWith();
                break;
            case '\t':
                confirmOpenWith(true);
                break;
            case '\r':
            case '\n':
                confirmOpenWith(false);
                break;
            default:
                break;
        }
        return;
    }

    if (_pending_rename.get().active) {
        switch (key) {
            case '\x1b':
            case files_key::Left:
                cancelRename();
                break;
            case '\r':
            case '\n':
                confirmRename();
                break;
            default:
                break;
        }
        return;
    }

    if (_pending_delete.get().active) {
        switch (key) {
            case '\x1b':
            case files_key::Left:
                cancelDelete();
                break;
            case '\r':
            case '\n':
                confirmDelete();
                break;
            default:
                break;
        }
        return;
    }

    if (_action_menu_open.get()) {
        switch (key) {
            case files_key::Up:
                selectPreviousAction();
                break;
            case files_key::Down:
                selectNextAction();
                break;
            case '\x1b':
            case files_key::Left:
            case '\t':
                closeActionMenu();
                break;
            case '\r':
            case '\n':
                activateSelectedAction();
                break;
            default:
                break;
        }
        return;
    }

    switch (key) {
        case files_key::Up:
            _model.browser().selectPrevious();
            break;
        case files_key::Down:
            _model.browser().selectNext();
            break;
        case files_key::PageUp:
            _model.browser().selectPageUp(kBrowserPageStep);
            break;
        case files_key::PageDown:
            _model.browser().selectPageDown(kBrowserPageStep);
            break;
        case '\x1b':
            _model.browser().goBack();
            break;
        case '\r':
        case '\n':
            openSelected();
            break;
        case '\t':
            openActionMenu();
            break;
        case ' ':
            if (canGenerateMagic()) {
                ++_magic_count;
                if (_magic_count >= 3) {
                    _magic_count = 0;
                    generateMagic();
                }
            } else {
                _magic_count = 0;
            }
            break;
        default:
            break;
    }
}

void BrowserViewModel::onKeyState(uint32_t key, bool pressed)
{
    if ((key == '\r' || key == '\n') && !_pending_delete.get().active && !_pending_rename.get().active) {
        _enter_pressed.set(pressed);
        return;
    }

    int direction = 0;
    switch (key) {
        case files_key::Up:
            direction = -1;
            break;
        case files_key::Down:
            direction = 1;
            break;
        default:
            return;
    }

    if (pressed) {
        if (_pending_delete.get().active || _pending_rename.get().active) {
            clearHeldSelection();
            return;
        }
        _held_selection_direction = direction;
        _next_selection_at_ms     = 0;
    } else if (_held_selection_direction == direction) {
        clearHeldSelection();
    }
}

void BrowserViewModel::tick(uint32_t nowMs)
{
    if (_pending_delete.get().active || _pending_rename.get().active) {
        clearHeldSelection();
        return;
    }

    if (_held_selection_direction != 0 && _next_selection_at_ms == 0) {
        _next_selection_at_ms = nowMs + kHoldRepeatDelayMs;
        return;
    }

    if (_held_selection_direction != 0 && nowMs >= _next_selection_at_ms) {
        selectByDirection(_held_selection_direction);
        _next_selection_at_ms = nowMs + kHoldRepeatMs;
    }
}

const FileEntry* BrowserViewModel::selectedEntry() const
{
    return _model.browser().selectedEntry();
}

int BrowserViewModel::actionCount() const
{
    return static_cast<int>(_action_list.size());
}

BrowserAction BrowserViewModel::actionAt(int index) const
{
    if (_action_list.empty()) {
        return BrowserAction::Open;
    }
    const int clamped = std::clamp(index, 0, static_cast<int>(_action_list.size()) - 1);
    return _action_list[static_cast<size_t>(clamped)];
}

void BrowserViewModel::buildActionList()
{
    _action_list.clear();
    const FileEntry* selected = selectedEntry();
    if (!selected) {
        if (_pending_copy.active) {
            _action_list.push_back(BrowserAction::Paste);
        }
        return;
    }

    _action_list.push_back(BrowserAction::Open);
    if (!selected->directory) {
        if (!_model.preview().externalHandlers(*selected).empty()) {
            _action_list.push_back(BrowserAction::OpenWith);
        }
        if (_model.preview().hasDefaultHandler(*selected)) {
            _action_list.push_back(BrowserAction::ForgetDefault);
        }
    }
    _action_list.push_back(BrowserAction::Info);
    _action_list.push_back(BrowserAction::Copy);
    _action_list.push_back(BrowserAction::Cut);
    if (_pending_copy.active) {
        _action_list.push_back(BrowserAction::Paste);
    }
    _action_list.push_back(BrowserAction::Rename);
    _action_list.push_back(BrowserAction::Delete);
}

void BrowserViewModel::openSelected()
{
    FileEntry openedFile;
    const FileOperationResult result = _model.browser().openSelected(&openedFile);
    if (!result) {
        _model.browser().status().set(result.message);
        return;
    }

    if (!openedFile.path.empty()) {
        openFileWithRules(openedFile);
    }
}

void BrowserViewModel::openFileWithRules(const FileEntry& file)
{
    const std::vector<ExternalHandler> handlers = _model.preview().externalHandlers(file);
    const std::string saved                     = _model.preview().defaultHandler(file);
    if (saved == "builtin") {
        openBuiltinPage(file);
        return;
    }
    if (!saved.empty()) {
        for (const ExternalHandler& handler : handlers) {
            if (desktopFileName(handler) == saved) {
                openExternalPage(file, handler);
                return;
            }
        }
    }
    if (handlers.empty()) {
        openBuiltinPage(file);
        return;
    }
    showOpenWith(file, handlers);
}

void BrowserViewModel::openBuiltinPage(const FileEntry& file)
{
    if (_model.preview().openBuiltin(file)) {
        _router.push(PageId::Preview);
        return;
    }
    if (!_deferred_status.empty()) {
        _deferred_status.clear();
    } else {
        _model.browser().status().set("No preview available");
    }
    spdlog::info("BrowserViewModel: no preview support for path='{}'", file.path);
}

void BrowserViewModel::openExternalPage(const FileEntry& file, const ExternalHandler& handler)
{
    if (_model.preview().openExternal(file, handler)) {
        _router.push(PageId::Preview);
        return;
    }
    if (!_deferred_status.empty()) {
        _deferred_status.clear();
    } else {
        _model.browser().status().set("No preview available");
    }
    spdlog::info("BrowserViewModel: no external preview for path='{}'", file.path);
}

void BrowserViewModel::openWithSelected()
{
    const FileEntry* selected = selectedEntry();
    if (!selected || selected->directory) {
        return;
    }
    std::vector<ExternalHandler> handlers = _model.preview().externalHandlers(*selected);
    if (handlers.empty()) {
        _model.browser().status().set("No applications available");
        return;
    }
    showOpenWith(*selected, std::move(handlers));
}

void BrowserViewModel::showOpenWith(const FileEntry& file, std::vector<ExternalHandler> handlers)
{
    _open_with_handlers = std::move(handlers);
    PendingOpenWith pending;
    pending.active    = true;
    pending.file      = file;
    pending.extension = normalizedExtension(file.extension);
    pending.labels.reserve(_open_with_handlers.size() + 1);
    for (const ExternalHandler& handler : _open_with_handlers) {
        pending.labels.push_back(handler.name);
    }
    pending.labels.push_back("Built-in preview");
    pending.selected_index = 0;
    const std::string saved = _model.preview().defaultHandler(file);
    if (saved == "builtin") {
        pending.selected_index = static_cast<int>(pending.labels.size()) - 1;
    } else if (!saved.empty()) {
        for (size_t i = 0; i < _open_with_handlers.size(); ++i) {
            if (desktopFileName(_open_with_handlers[i]) == saved) {
                pending.selected_index = static_cast<int>(i);
                break;
            }
        }
    }
    clearHeldSelection();
    _pending_open_with.set(std::move(pending));
}

void BrowserViewModel::forgetDefaultSelected()
{
    const FileEntry* selected = selectedEntry();
    if (!selected) {
        return;
    }
    if (!_model.preview().clearDefaultHandler(*selected)) {
        _model.browser().status().set("Could not clear default");
        spdlog::warn("BrowserViewModel: could not clear default for '{}'", selected->extension);
    }
}

void BrowserViewModel::cancelOpenWith()
{
    _pending_open_with.set(PendingOpenWith{});
    _open_with_handlers.clear();
    clearHeldSelection();
}

void BrowserViewModel::confirmOpenWith(bool always)
{
    const PendingOpenWith pending = _pending_open_with.get();
    if (!pending.active || pending.labels.empty()) {
        return;
    }
    const int handler_count = static_cast<int>(_open_with_handlers.size());
    const int index         = std::clamp(pending.selected_index, 0, handler_count);
    const bool builtin      = index == handler_count;
    ExternalHandler chosen;
    if (!builtin) {
        chosen = _open_with_handlers[static_cast<size_t>(index)];
    }
    if (always) {
        const std::string value = builtin ? std::string("builtin") : desktopFileName(chosen);
        if (!_model.preview().setDefaultHandler(pending.file, value)) {
            _model.browser().status().set("Could not save default");
            _deferred_status = "Could not save default";
            spdlog::warn("BrowserViewModel: could not save default for '{}'", pending.extension);
        }
    }
    _pending_open_with.set(PendingOpenWith{});
    _open_with_handlers.clear();
    clearHeldSelection();
    if (builtin) {
        openBuiltinPage(pending.file);
    } else {
        openExternalPage(pending.file, chosen);
    }
}

void BrowserViewModel::copySelectedToCurrentDirectory()
{
    const auto result = _model.browser().copySelectedTo(_model.browser().currentDirectory().get());
    if (!result) {
        _model.browser().status().set(result.message);
    }
}

void BrowserViewModel::copySelected()
{
    const FileEntry* selected = selectedEntry();
    if (!selected) {
        return;
    }

    _pending_copy = PendingCopyFile{true, *selected};
    _model.browser().status().set("Copied " + selected->name);
}

void BrowserViewModel::cutSelected()
{
    const FileEntry* selected = selectedEntry();
    if (!selected) {
        return;
    }

    _pending_copy = PendingCopyFile{true, *selected, true};
    _model.browser().status().set("Cut " + selected->name);
}

void BrowserViewModel::pasteCopiedToCurrentDirectory()
{
    if (!_pending_copy.active) {
        _model.browser().status().set("Nothing to paste");
        return;
    }

    const std::string pastedName = _pending_copy.file.name;
    const auto result =
        _pending_copy.cut ? _model.browser().moveEntryTo(_pending_copy.file, _model.browser().currentDirectory().get())
                          : _model.browser().copyEntryTo(_pending_copy.file, _model.browser().currentDirectory().get());
    if (!result) {
        _model.browser().status().set(result.message);
        return;
    }
    _model.browser().status().set("Pasted " + pastedName);
    if (_pending_copy.cut) {
        _pending_copy = PendingCopyFile{};
    }
}

void BrowserViewModel::showInfoSelected()
{
    const FileEntry* selected = selectedEntry();
    if (!selected) {
        return;
    }

    const FileEntry detailed = _model.browser().entryWithMetadata(*selected);
    if (_model.preview().openInfo(detailed)) {
        _router.push(PageId::Preview);
    }
}

void BrowserViewModel::deleteSelected()
{
    const auto result = _model.browser().deleteSelected();
    if (!result) {
        _model.browser().status().set(result.message);
    }
}

void BrowserViewModel::openActionMenu()
{
    buildActionList();
    if (actionCount() <= 0) {
        return;
    }
    _action_menu_selected_index.set(0);
    _action_menu_open.set(true);
}

void BrowserViewModel::closeActionMenu()
{
    _action_menu_open.set(false);
}

void BrowserViewModel::requestDeleteSelected()
{
    const FileEntry* selected = selectedEntry();
    if (!selected) {
        return;
    }

    _pending_delete.set(PendingDeleteFile{true, *selected});
    closeActionMenu();
}

void BrowserViewModel::cancelDelete()
{
    _pending_delete.set(PendingDeleteFile{});
}

void BrowserViewModel::confirmDelete()
{
    if (!_pending_delete.get().active) {
        return;
    }

    _pending_delete.set(PendingDeleteFile{});
    deleteSelected();
}

void BrowserViewModel::requestRenameSelected()
{
    const FileEntry* selected = selectedEntry();
    if (!selected) {
        return;
    }

    _pending_rename.set(PendingRenameFile{true, *selected, selected->name});
    _pending_rename_name.set(selected->name);
    closeActionMenu();
}

void BrowserViewModel::setPendingRenameName(std::string name)
{
    if (!_pending_rename.get().active || _pending_rename_name.get() == name) {
        return;
    }
    _pending_rename_name.set(std::move(name));
}

void BrowserViewModel::cancelRename()
{
    _pending_rename.set(PendingRenameFile{});
    _pending_rename_name.set("");
}

void BrowserViewModel::confirmRename()
{
    PendingRenameFile pending = _pending_rename.get();
    if (!pending.active) {
        return;
    }

    const auto result = _model.browser().renameSelectedTo(_pending_rename_name.get());
    if (!result) {
        _model.browser().status().set(result.message);
        return;
    }
    _pending_rename.set(PendingRenameFile{});
    _pending_rename_name.set("");
}

void BrowserViewModel::selectPreviousOpenWith()
{
    PendingOpenWith pending = _pending_open_with.get();
    if (!pending.active || pending.labels.empty()) {
        return;
    }
    const int count = static_cast<int>(pending.labels.size());
    pending.selected_index = (pending.selected_index - 1 + count) % count;
    _pending_open_with.set(std::move(pending));
}

void BrowserViewModel::selectNextOpenWith()
{
    PendingOpenWith pending = _pending_open_with.get();
    if (!pending.active || pending.labels.empty()) {
        return;
    }
    const int count        = static_cast<int>(pending.labels.size());
    pending.selected_index = (pending.selected_index + 1) % count;
    _pending_open_with.set(std::move(pending));
}

void BrowserViewModel::selectPreviousAction()
{
    int next = _action_menu_selected_index.get() - 1;
    if (next < 0) {
        next = actionCount() - 1;
    }
    _action_menu_selected_index.set(next);
}

void BrowserViewModel::selectNextAction()
{
    int next = _action_menu_selected_index.get() + 1;
    if (next >= actionCount()) {
        next = 0;
    }
    _action_menu_selected_index.set(next);
}

void BrowserViewModel::activateSelectedAction()
{
    switch (actionAt(_action_menu_selected_index.get())) {
        case BrowserAction::Open:
            closeActionMenu();
            openSelected();
            break;
        case BrowserAction::OpenWith:
            closeActionMenu();
            openWithSelected();
            break;
        case BrowserAction::ForgetDefault:
            closeActionMenu();
            forgetDefaultSelected();
            break;
        case BrowserAction::Copy:
            closeActionMenu();
            copySelected();
            break;
        case BrowserAction::Cut:
            closeActionMenu();
            cutSelected();
            break;
        case BrowserAction::Paste:
            closeActionMenu();
            pasteCopiedToCurrentDirectory();
            break;
        case BrowserAction::Rename:
            requestRenameSelected();
            break;
        case BrowserAction::Info:
            closeActionMenu();
            showInfoSelected();
            break;
        case BrowserAction::Delete:
            requestDeleteSelected();
            break;
    }
}

void BrowserViewModel::selectByDirection(int direction)
{
    if (direction < 0) {
        if (_pending_open_with.get().active) {
            selectPreviousOpenWith();
        } else if (_action_menu_open.get()) {
            selectPreviousAction();
        } else {
            _model.browser().selectPrevious();
        }
    } else if (direction > 0) {
        if (_pending_open_with.get().active) {
            selectNextOpenWith();
        } else if (_action_menu_open.get()) {
            selectNextAction();
        } else {
            _model.browser().selectNext();
        }
    }
}

void BrowserViewModel::clearHeldSelection()
{
    _held_selection_direction = 0;
    _next_selection_at_ms     = 0;
}

bool BrowserViewModel::canGenerateMagic() const
{
    return !_pending_delete.get().active && !_pending_rename.get().active && !_action_menu_open.get() &&
           !_pending_open_with.get().active;
}

void BrowserViewModel::generateMagic()
{
    _magic.set(_magic.get() + 1);
    spdlog::info("BrowserViewModel: magic trigger serial={}", _magic.get());
}

}  // namespace files
