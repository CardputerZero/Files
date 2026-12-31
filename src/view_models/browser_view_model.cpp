#include "view_models/browser_view_model.hpp"

#include "models/file_type_registry.hpp"
#include "preview/preview_support.hpp"
#include <spdlog/spdlog.h>
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <string>
#include <utility>

namespace files {
namespace {

constexpr uint32_t kHoldRepeatDelayMs = 320;
constexpr uint32_t kHoldRepeatMs      = 90;
constexpr uint32_t kVolumePollMs      = 750;
constexpr uint32_t kVolumeNoticeMs    = 5000;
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

BrowserViewModel::~BrowserViewModel()
{
    if (_transfer_control) {
        _transfer_control->cancel();
    }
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
    if (packageDialogOpen()) {
        handlePackageKey(key);
        return;
    }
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
        case '\x1b': {
            const auto result = _model.browser().goBack();
            if (!result) {
                status().set(result.message);
            }
            break;
        }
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
    if (packageDialogOpen()) {
        return;
    }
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
    if (_storage_operation.valid()) {
        tickStorage(nowMs);
        return;
    }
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

void BrowserViewModel::showVolumeNotice(VolumeNotice notice)
{
    if (_volume_notice.get().text.empty()) {
        _notice_started_at = _last_tick;
        _volume_notice.set(std::move(notice));
        return;
    }
    enqueueVolumeNotice(_queued_notices, _volume_notice.get(), std::move(notice));
}

void BrowserViewModel::advanceVolumeNotice()
{
    _notice_started_at = _last_tick;
    if (_queued_notices.empty()) {
        _volume_notice.set({});
    } else {
        _volume_notice.set(std::move(_queued_notices.front()));
        _queued_notices.pop_front();
    }
}

bool BrowserViewModel::canOpenUsb() const
{
    const auto mode = _package_dialog.get().mode;
    return _model.browser().hasRemovableVolumes() && !_pending_rename.get().active &&
           !_pending_open_with.get().active &&
           (mode == PackageDialogMode::Closed || mode == PackageDialogMode::Result ||
            mode == PackageDialogMode::ConfirmEject);
}

bool BrowserViewModel::openUsb()
{
    if (!canOpenUsb()) {
        return false;
    }

    if (packageDialogOpen()) {
        handlePackageKey('\x1b');
    }
    if (_pending_delete.get().active) {
        cancelDelete();
    }
    closeActionMenu();
    clearHeldSelection();
    const auto result = _model.browser().openRemovableVolumes();
    _queued_notices.erase(std::remove_if(_queued_notices.begin(), _queued_notices.end(),
                                         [](const auto& notice) { return notice.connectedMountId != 0; }),
                          _queued_notices.end());
    if (_volume_notice.get().connectedMountId) {
        advanceVolumeNotice();
    }
    if (!result) {
        showVolumeNotice({result.message});
    } else if (_router.page() == PageId::Preview) {
        _router.back();
    }
    return true;
}

bool BrowserViewModel::ejectUsb()
{
    const auto& dialog     = _package_dialog.get();
    const bool resultRetry = dialog.mode == PackageDialogMode::Result && dialog.ejectMountId != 0;
    if (_pending_delete.get().active || _pending_rename.get().active || _pending_open_with.get().active) {
        return false;
    }
    if (resultRetry) {
        if (!_model.browser().volume(dialog.ejectMountId)) {
            return false;
        }
    } else if (dialog.mode != PackageDialogMode::Closed || !canEject()) {
        return false;
    }
    if (_router.page() == PageId::Preview) {
        _router.back();
    }
    closeActionMenu();
    requestEject(resultRetry ? dialog.ejectMountId : 0);
    return true;
}

void BrowserViewModel::setVolumeNoticeVisible(bool visible, uint32_t nowMs)
{
    if (_volume_notice_visible == visible) {
        return;
    }
    _volume_notice_visible = visible;
    if (visible) {
        _notice_started_at = nowMs ? nowMs : _last_tick;
    }
}

void BrowserViewModel::pollVolumes(uint32_t nowMs)
{
    _last_tick = nowMs;
    if (nowMs - _last_volume_check >= kVolumePollMs) {
        _last_volume_check = nowMs;
        const auto changes = _model.browser().updateVolumes(internal::removableVolumes());
        if (changes.leftVolume ||
            (_model.browser().inPlaces() && (!changes.removed.empty() || !changes.arrived.empty()))) {
            clearHeldSelection();
            if (_action_menu_open.get()) {
                closeActionMenu();
            }
            if (_pending_open_with.get().active) {
                cancelOpenWith();
            }
        }
        if (changes.leftVolume) {
            const bool editing = _pending_delete.get().active || _pending_rename.get().active;
            if (editing) {
                cancelDelete();
                cancelRename();
                _package_dialog.set({PackageDialogMode::Result, "File operation cancelled", "Drive disconnected"});
            }
            if (_router.page() == PageId::Preview) {
                const PreviewPage* page = _model.preview().page().get();
                if (!page || !page->capturesInput()) {
                    _router.back();
                }
            }
        }

        for (const auto& drive : changes.removed) {
            const auto id = drive.mount.id;
            _queued_notices.erase(std::remove_if(_queued_notices.begin(), _queued_notices.end(),
                                                 [id](const auto& notice) { return notice.connectedMountId == id; }),
                                  _queued_notices.end());
        }
        for (const auto& drive : changes.removed) {
            const auto id   = drive.mount.id;
            const auto mode = _package_dialog.get().mode;
            if (_volume_notice.get().connectedMountId == id) {
                advanceVolumeNotice();
            }
            const bool transferDrive = mode == PackageDialogMode::Transferring &&
                                       (id == _pending_copy.file.mountId || id == _transfer_destination_mount_id);
            if (!transferDrive && (id != _eject_mount_id || mode != PackageDialogMode::Ejecting)) {
                showVolumeNotice({drive.displayName() + " removed"});
            }
        }
        for (const auto& drive : changes.arrived) {
            showVolumeNotice({"USB disk " + drive.displayName() + " connected — Press U to open", drive.mount.id});
        }
        if (_package_dialog.get().mode == PackageDialogMode::ConfirmEject &&
            !_model.browser().volume(_eject_mount_id)) {
            _eject_mount_id = 0;
            _package_dialog.set({PackageDialogMode::Result, "Eject drive", "Drive disconnected"});
        }
    }
    if (_volume_notice_visible && !_volume_notice.get().text.empty() && nowMs - _notice_started_at >= kVolumeNoticeMs) {
        advanceVolumeNotice();
    }
}

bool BrowserViewModel::canEject() const
{
    const auto* entry = selectedEntry();
    return _model.browser().currentMountId() || (entry && entry->mountRoot);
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
    const FileEntry* entry = selectedEntry();
    if (_model.browser().inPlaces()) {
        if (!entry) {
            return;
        }
        if (entry->mountRoot) {
            _action_list = {BrowserAction::Eject, BrowserAction::Open};
        } else {
            _action_list = {BrowserAction::Open};
        }
        return;
    }
    if (entry && entry->mountRoot) {
        _action_list = {BrowserAction::Eject, BrowserAction::Open, BrowserAction::Places};
        return;
    }

    if (_model.browser().currentMountId()) {
        _action_list.push_back(BrowserAction::Eject);
    }
    if (entry) {
        _action_list.push_back(BrowserAction::Open);
        if (!entry->directory) {
            if (!_model.preview().externalHandlers(*entry).empty()) {
                _action_list.push_back(BrowserAction::OpenWith);
            }
            if (_model.preview().hasDefaultHandler(*entry)) {
                _action_list.push_back(BrowserAction::ForgetDefault);
            }
        }
        _action_list.push_back(BrowserAction::Info);
        _action_list.push_back(BrowserAction::Copy);
        _action_list.push_back(BrowserAction::Cut);
    }
    if (_pending_copy.active) {
        _action_list.push_back(BrowserAction::Paste);
    }
    if (entry) {
        _action_list.push_back(BrowserAction::Rename);
        _action_list.push_back(BrowserAction::Delete);
    }
    _action_list.push_back(BrowserAction::Places);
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
    if (!selected || selected->mountRoot || _model.browser().inPlaces()) {
        return;
    }

    _pending_copy = PendingCopyFile{true, *selected};
    _model.browser().status().set("Copied " + selected->name);
}

void BrowserViewModel::cutSelected()
{
    const FileEntry* selected = selectedEntry();
    if (!selected || selected->mountRoot || _model.browser().inPlaces()) {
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

    clearHeldSelection();
    _transfer_control              = std::make_shared<internal::TransferControl>();
    _transfer_destination_mount_id = _model.browser().currentMountId();
    const auto* source             = _model.browser().volume(_pending_copy.file.mountId);
    const auto* destination        = _model.browser().volume(_transfer_destination_mount_id);
    _transfer_source_name          = source ? source->name : std::string{};
    _transfer_destination_name     = destination ? destination->name : std::string{};
    const std::string title        = _pending_copy.cut ? "Move" : "Copy";
    try {
        _storage_operation =
            std::async(std::launch::async,
                       [entry = _pending_copy.file, cut = _pending_copy.cut, directory = currentDirectory().get(),
                        mountId = _model.browser().currentMountId(), control = _transfer_control] {
                           return FileBrowserModel::performTransfer(entry, directory, mountId, cut, control.get());
                       });
    } catch (const std::exception& error) {
        spdlog::error("BrowserViewModel: could not start transfer: {}", error.what());
        _transfer_control.reset();
        _package_dialog.set({PackageDialogMode::Result, title, std::string("Could not start: ") + error.what()});
        return;
    }
    _package_dialog.set({PackageDialogMode::Transferring, title, "0 bytes copied\n" + _pending_copy.file.name});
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
        case BrowserAction::Places:
            closeActionMenu();
            _model.browser().showPlaces();
            break;
        case BrowserAction::Eject:
            closeActionMenu();
            requestEject();
            break;
    }
}

void BrowserViewModel::requestEject(uint64_t requestedMountId)
{
    uint64_t mountId = requestedMountId;
    if (!mountId) {
        const auto* entry = selectedEntry();
        mountId           = _model.browser().currentMountId();
        if (!mountId && entry && entry->mountRoot) {
            mountId = entry->mountId;
        }
    }
    const auto* drive = _model.browser().volume(mountId);
    if (!drive) {
        status().set("Drive disconnected");
        return;
    }
    clearHeldSelection();
    _eject_mount_id       = mountId;
    _eject_name           = drive->displayName();
    _eject_display_number = drive->displayNumber;
    _package_dialog.set({PackageDialogMode::ConfirmEject, "Eject drive", "Eject " + _eject_name + "?"});
}

void BrowserViewModel::startEject()
{
    const std::string title   = "Eject drive";
    const std::string initial = "Checking " + _eject_name + "...";
    _eject_progress           = initial;
    try {
        _storage_operation =
            std::async(std::launch::async, [this, mountId = _eject_mount_id, displayNumber = _eject_display_number] {
                return FileTransferResult{FileBrowserModel::ejectDrive(
                    mountId,
                    [this](const std::string& message) {
                        std::lock_guard<std::mutex> lock(_eject_mutex);
                        _eject_progress = message;
                    },
                    displayNumber)};
            });
    } catch (const std::exception& error) {
        spdlog::error("BrowserViewModel: could not start eject: {}", error.what());
        _package_dialog.set(
            {PackageDialogMode::Result, title, std::string("Could not start: ") + error.what(), _eject_mount_id});
        return;
    }
    _package_dialog.set({PackageDialogMode::Ejecting, title, initial});
}

void BrowserViewModel::tickStorage(uint32_t nowMs)
{
    auto dialog         = _package_dialog.get();
    const bool transfer = dialog.mode == PackageDialogMode::Transferring;
    if (_storage_operation.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready) {
        FileTransferResult outcome;
        try {
            outcome = _storage_operation.get();
        } catch (const std::exception& error) {
            spdlog::error("BrowserViewModel: storage operation failed: {}", error.what());
            outcome.operation = {FileOperationStatus::Failed, error.what()};
        }
        const auto& result   = outcome.operation;
        const bool cancelled = transfer && _transfer_control->cancelled();
        _transfer_control.reset();
        uint64_t failed_eject_mount = 0;
        if (transfer && (outcome.disconnectedSource || outcome.disconnectedDestination)) {
            // Reconcile while the transfer still owns the removal message.
            _last_volume_check = nowMs - kVolumePollMs;
            pollVolumes(nowMs);
            _model.browser().refresh(false);

            std::string name = outcome.disconnectedSource ? _transfer_source_name : _transfer_destination_name;
            if (outcome.disconnectedSource && outcome.disconnectedDestination &&
                outcome.disconnectedDestination != outcome.disconnectedSource) {
                if (!name.empty() && !_transfer_destination_name.empty()) {
                    name += " and " + _transfer_destination_name;
                } else if (name.empty()) {
                    name = _transfer_destination_name;
                }
            }
            using Destination = internal::TransferDestination;
            std::string text;
            switch (outcome.destinationState) {
                case Destination::NotPublished:
                    text = "No new destination file.";
                    break;
                case Destination::PartialRemoved:
                    text = "Partial file removed.";
                    break;
                case Destination::CleanupFailed:
                    text = "Could not remove the partial file.";
                    break;
                case Destination::CleanupUnverified:
                    text = "Could not verify that the partial file was removed.";
                    break;
                case Destination::Published:
                    text = "Destination file was written.";
                    break;
            }
            const bool move       = _pending_copy.cut;
            const char* operation = move ? "Move" : "Copy";
            if (outcome.destinationState == Destination::Published ||
                outcome.destinationState == Destination::CleanupFailed) {
                text += "\n\nReconnect the drive and check the destination.";
            } else {
                text += move ? "\n\nReconnect the drive and move again." : "\n\nReconnect the drive and copy again.";
            }
            _package_dialog.set(
                {PackageDialogMode::Result,
                 std::string(operation) + " interrupted — " + (name.empty() ? "drive" : name) + " removed",
                 std::move(text)});
            return;
        }
        if (transfer) {
            _model.browser().refresh(false);
            if (result || cancelled) {
                status().set(result.message);
            }
        } else {
            failed_eject_mount = _eject_mount_id;
            _last_volume_check = nowMs - kVolumePollMs;
            pollVolumes(nowMs);
            _model.browser().refresh();
            _eject_mount_id = 0;
            if (result) {
                failed_eject_mount = 0;
                showVolumeNotice({result.message});
            }
        }
        if (result && transfer && _pending_copy.cut) {
            _pending_copy = {};
        }
        if (result || cancelled) {
            _package_dialog.set({});
        } else {
            _package_dialog.set({PackageDialogMode::Result, dialog.title, result.message, failed_eject_mount});
        }
        return;
    }
    if (nowMs - _last_package_update < 125) {
        return;
    }
    _last_package_update = nowMs;
    if (transfer) {
        if (_transfer_control->cancelled()) {
            dialog.text = "Cancelling transfer...";
        } else {
            dialog.text = std::to_string(_transfer_control->bytes()) + " bytes copied\n" + _pending_copy.file.name;
        }
    } else {
        std::lock_guard<std::mutex> lock(_eject_mutex);
        dialog.text = _eject_progress;
    }
    if (dialog.text != _package_dialog.get().text) {
        _package_dialog.set(std::move(dialog));
    }
}

void BrowserViewModel::handlePackageKey(uint32_t key)
{
    const auto mode = _package_dialog.get().mode;
    if (mode == PackageDialogMode::Transferring) {
        if (key == '\x1b' && _transfer_control->cancel()) {
            auto dialog = _package_dialog.get();
            dialog.text = "Cancelling transfer...";
            _package_dialog.set(std::move(dialog));
        }
        return;
    }
    if (mode == PackageDialogMode::Ejecting) {
        return;
    }
    if (key == '\x1b' || key == files_key::Left) {
        _eject_mount_id = 0;
        _package_dialog.set({});
        return;
    }
    if (key == '\r' || key == '\n') {
        if (mode == PackageDialogMode::ConfirmEject) {
            startEject();
        }
        return;
    }
    if (key == files_key::Up || key == files_key::Down) {
        _package_scroll.set(key == files_key::Up ? -18 : 18);
    } else if (key == files_key::PageUp || key == files_key::PageDown) {
        _package_scroll.set(key == files_key::PageUp ? -96 : 96);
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
