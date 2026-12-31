#pragma once

#include "core/volume_notice_queue.hpp"
#include "models/files_model.hpp"
#include "preview/external/external_handler.hpp"
#include "view_models/view_model.hpp"
#include <tools/observable/single_observable.hpp>
#include <deque>
#include <future>
#include <mutex>
#include <string>
#include <vector>

namespace files {

enum class BrowserAction {
    Open,
    OpenWith,
    ForgetDefault,
    Info,
    Copy,
    Cut,
    Paste,
    Rename,
    Delete,
    Places,
    Eject,
};

enum class PackageDialogMode { Closed, Transferring, ConfirmEject, Ejecting, Result };

struct PackageDialog {
    PackageDialogMode mode = PackageDialogMode::Closed;
    std::string title;
    std::string text;
    uint64_t ejectMountId = 0;
};

class BrowserViewModel : public ViewModel {
public:
    BrowserViewModel(FilesRouter& router, FilesModel& model);
    ~BrowserViewModel() override;

    PageId pageId() const override
    {
        return PageId::Browser;
    }

    void onEnter() override;
    void onKey(uint32_t key) override;
    void onKeyState(uint32_t key, bool pressed) override;
    void tick(uint32_t nowMs) override;
    void pollVolumes(uint32_t nowMs);
    void setVolumeNoticeVisible(bool visible, uint32_t nowMs = 0);
    bool openUsb();
    bool canOpenUsb() const;
    bool ejectUsb();
    auto& volumeNotice()
    {
        return _volume_notice;
    }
    bool modalInputActive() const
    {
        return _action_menu_open.get() || _pending_delete.get().active || _pending_rename.get().active ||
               _pending_open_with.get().active || packageDialogOpen();
    }
    bool canEject() const;

    smooth_ui_toolkit::SingleObservable<std::string>& currentDirectory()
    {
        return _model.browser().currentDirectory();
    }

    smooth_ui_toolkit::SingleObservable<std::vector<FileEntry>>& entries()
    {
        return _model.browser().entries();
    }

    smooth_ui_toolkit::SingleObservable<int>& selectedIndex()
    {
        return _model.browser().selectedIndex();
    }

    smooth_ui_toolkit::SingleObservable<std::string>& status()
    {
        return _model.browser().status();
    }

    smooth_ui_toolkit::SingleObservable<bool>& enterPressed()
    {
        return _enter_pressed;
    }

    smooth_ui_toolkit::SingleObservable<bool>& actionMenuOpen()
    {
        return _action_menu_open;
    }

    smooth_ui_toolkit::SingleObservable<int>& actionMenuSelectedIndex()
    {
        return _action_menu_selected_index;
    }

    smooth_ui_toolkit::SingleObservable<PendingDeleteFile>& pendingDelete()
    {
        return _pending_delete;
    }

    smooth_ui_toolkit::SingleObservable<PendingRenameFile>& pendingRename()
    {
        return _pending_rename;
    }

    smooth_ui_toolkit::SingleObservable<std::string>& pendingRenameName()
    {
        return _pending_rename_name;
    }

    smooth_ui_toolkit::SingleObservable<PendingOpenWith>& pendingOpenWith()
    {
        return _pending_open_with;
    }

    smooth_ui_toolkit::SingleObservable<uint32_t>& magic()
    {
        return _magic;
    }

    auto& packageDialog()
    {
        return _package_dialog;
    }
    bool packageDialogOpen() const
    {
        return _package_dialog.get().mode != PackageDialogMode::Closed;
    }
    auto& packageScroll()
    {
        return _package_scroll;
    }
    const FileEntry* selectedEntry() const;
    bool canGoBack() const
    {
        return _model.browser().canGoBack();
    }
    int actionCount() const;
    BrowserAction actionAt(int index) const;
    void openSelected();
    void openWithSelected();
    void copySelectedToCurrentDirectory();
    void copySelected();
    void cutSelected();
    void pasteCopiedToCurrentDirectory();
    void showInfoSelected();
    void deleteSelected();
    void openActionMenu();
    void closeActionMenu();
    void requestDeleteSelected();
    void cancelDelete();
    void confirmDelete();
    void requestRenameSelected();
    void setPendingRenameName(std::string name);
    void cancelRename();
    void confirmRename();

private:
    FilesModel& _model;
    smooth_ui_toolkit::SingleObservable<bool> _enter_pressed{false};
    smooth_ui_toolkit::SingleObservable<bool> _action_menu_open{false};
    smooth_ui_toolkit::SingleObservable<int> _action_menu_selected_index{0};
    smooth_ui_toolkit::SingleObservable<PendingDeleteFile> _pending_delete{PendingDeleteFile{}};
    smooth_ui_toolkit::SingleObservable<PendingRenameFile> _pending_rename{PendingRenameFile{}};
    smooth_ui_toolkit::SingleObservable<std::string> _pending_rename_name{""};
    smooth_ui_toolkit::SingleObservable<PendingOpenWith> _pending_open_with{PendingOpenWith{}};
    std::vector<BrowserAction> _action_list;
    std::vector<ExternalHandler> _open_with_handlers;
    std::string _deferred_status;
    PendingCopyFile _pending_copy;
    smooth_ui_toolkit::SingleObservable<PackageDialog> _package_dialog{PackageDialog{}};
    smooth_ui_toolkit::SingleObservable<int> _package_scroll{0};
    std::shared_ptr<internal::TransferControl> _transfer_control;
    std::mutex _eject_mutex;
    std::string _eject_progress;
    std::future<FileTransferResult> _storage_operation;
    uint64_t _transfer_destination_mount_id = 0;
    std::string _transfer_source_name;
    std::string _transfer_destination_name;
    uint64_t _eject_mount_id = 0;
    std::string _eject_name;
    unsigned _eject_display_number = 0;
    smooth_ui_toolkit::SingleObservable<VolumeNotice> _volume_notice{VolumeNotice{}};
    std::deque<VolumeNotice> _queued_notices;
    uint32_t _last_volume_check   = 0;
    uint32_t _last_tick           = 0;
    uint32_t _notice_started_at   = 0;
    bool _volume_notice_visible   = false;
    uint32_t _last_package_update = 0;
    smooth_ui_toolkit::SingleObservable<uint32_t> _magic{0};
    int _held_selection_direction  = 0;
    uint32_t _next_selection_at_ms = 0;
    uint32_t _magic_count          = 0;

    void buildActionList();
    void openFileWithRules(const FileEntry& file);
    void openBuiltinPage(const FileEntry& file);
    void openExternalPage(const FileEntry& file, const ExternalHandler& handler);
    void showOpenWith(const FileEntry& file, std::vector<ExternalHandler> handlers);
    void forgetDefaultSelected();
    void cancelOpenWith();
    void confirmOpenWith(bool always);
    void selectPreviousOpenWith();
    void selectNextOpenWith();
    void handlePackageKey(uint32_t key);
    void requestEject(uint64_t requestedMountId = 0);
    void startEject();
    void showVolumeNotice(VolumeNotice notice);
    void advanceVolumeNotice();
    void tickStorage(uint32_t nowMs);
    void selectPreviousAction();
    void selectNextAction();
    void activateSelectedAction();
    void selectByDirection(int direction);
    void clearHeldSelection();
    bool canGenerateMagic() const;
    void generateMagic();
};

}  // namespace files
