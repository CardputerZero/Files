#include "models/file_browser_model.hpp"

#include "core/files_config.hpp"
#include "core/volume_notice_queue.hpp"
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <string>

namespace {

namespace fs = std::filesystem;

void require(bool condition, const std::string& message)
{
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(1);
    }
}

struct TemporaryTree {
    TemporaryTree()
    {
        const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
        root             = fs::temp_directory_path() / ("files-browser-model-" + std::to_string(nonce));
        std::error_code error;
        fs::create_directories(root, error);
        require(!error, "failed to create temporary test directory");
    }

    ~TemporaryTree()
    {
        std::error_code error;
        fs::remove_all(root, error);
    }

    fs::path root;
};

void writeFile(const fs::path& path, const std::string& content = "test\n")
{
    std::ofstream output(path, std::ios::binary);
    require(static_cast<bool>(output), "failed to create test file");
    output << content;
}

int indexOf(files::FileBrowserModel& model, const std::string& name)
{
    const auto& entries = model.entries().get();
    for (size_t index = 0; index < entries.size(); ++index) {
        if (entries[index].name == name) {
            return static_cast<int>(index);
        }
    }
    return -1;
}

void selectName(files::FileBrowserModel& model, const std::string& name)
{
    model.refresh(false);
    const int index = indexOf(model, name);
    require(index >= 0, "requested test entry does not exist");
    for (int current = 0; current < index; ++current) {
        model.selectNext();
    }
    require(model.selectedIndex().get() == index, "failed to select requested test entry");
}

void testPlacesAndVolumeChanges()
{
    TemporaryTree tree;
    const auto diskPath = tree.root / "Příručka";
    const auto start    = tree.root / "start" / "nested";
    fs::create_directories(diskPath);
    fs::create_directories(start);
    const files::internal::RemovableVolume disk{
        {101, "7:10", "/", diskPath, "/dev/loop10"}, "/dev/loop10", diskPath.filename().string()};

    files::FileBrowserModel startedWithDisk(start.string(), {disk});
    require(!startedWithDisk.inPlaces() && startedWithDisk.currentDirectory().get() == start.string(),
            "explicit start folder must win over mounted volumes");
    startedWithDisk.showPlaces();
    require(startedWithDisk.inPlaces() && !startedWithDisk.canGoBack(), "showPlaces enters Places");
    const auto& places = startedWithDisk.entries().get();
    require(places.size() == 3 && places[0].mountRoot && places[0].name == disk.name &&
                places[0].freeBytes.has_value() && places[1].name == "Home" && places[2].name == "File system" &&
                startedWithDisk.selectedIndex().get() == 0,
            "Places must select the drive before Home and File system");
    require(startedWithDisk.hasRemovableVolumes(), "a mounted drive must enable the USB shortcut");
    const auto unchanged = startedWithDisk.updateVolumes({disk});
    require(unchanged.arrived.empty() && unchanged.removed.empty(), "no notification for a disk present at startup");

    files::FileBrowserModel startedWithoutDisk(start.string(), {});
    startedWithoutDisk.refresh();
    require(!startedWithoutDisk.hasRemovableVolumes() && !startedWithoutDisk.openRemovableVolumes(),
            "USB shortcut without a drive must leave navigation alone");
    require(startedWithoutDisk.currentDirectory().get() == start.string(), "retain the start folder without a disk");
    const auto connected = startedWithoutDisk.updateVolumes({disk});
    require(connected.arrived.size() == 1 && connected.arrived.front().mount.id == 101 &&
                startedWithoutDisk.currentDirectory().get() == start.string(),
            "hotplug exposes the new mount without interrupting the current folder");

    while (startedWithoutDisk.canGoBack()) {
        const auto before = fs::path(startedWithoutDisk.currentDirectory().get());
        require(static_cast<bool>(startedWithoutDisk.goBack()), "Escape must reach Places");
        if (!startedWithoutDisk.inPlaces()) {
            require(startedWithoutDisk.currentDirectory().get() == before.parent_path(),
                    "Escape must walk up one level");
        }
    }
    require(startedWithoutDisk.inPlaces() && startedWithoutDisk.selectedEntry()->name == "File system",
            "the file system root must return to Places");
    require(!startedWithoutDisk.goBack(), "Places is the final navigation level");
    require(static_cast<bool>(startedWithoutDisk.openSelected()) &&
                startedWithoutDisk.currentDirectory().get() == "/" && static_cast<bool>(startedWithoutDisk.goBack()) &&
                startedWithoutDisk.inPlaces(),
            "opening the file system from Places must return there");

    auto remounted      = disk;
    remounted.mount.id  = 102;
    const auto replaced = startedWithoutDisk.updateVolumes({remounted});
    require(replaced.removed.size() == 1 && replaced.removed.front().mount.id == 101 && replaced.arrived.size() == 1 &&
                replaced.arrived.front().mount.id == 102 && !startedWithoutDisk.volume(101) &&
                !startedWithoutDisk.openVolume(101),
            "a new mount at the same path must invalidate the original notification");
    auto second         = disk;
    second.mount.id     = 103;
    second.mount.target = tree.root / "Druhý disk";
    second.name         = second.mount.target.filename().string();
    fs::create_directory(second.mount.target);
    files::FileBrowserModel multiple(start.string(), {disk, second});
    multiple.showPlaces();
    selectName(multiple, "Home");
    require(static_cast<bool>(multiple.openRemovableVolumes()) && multiple.inPlaces() &&
                multiple.selectedEntry()->mountId == disk.mount.id,
            "multi-drive U should focus a drive in Places");
    multiple.selectNext();
    require(static_cast<bool>(multiple.openRemovableVolumes()) && multiple.selectedEntry()->mountId == second.mount.id,
            "multi-drive U should preserve the selected drive");

    const auto disconnected = startedWithoutDisk.updateVolumes({});
    require(disconnected.removed.size() == 1 && disconnected.arrived.empty() && startedWithoutDisk.inPlaces() &&
                indexOf(startedWithoutDisk, disk.name) < 0,
            "removed drive must disappear from Places");
}

void testStartInPlacesOption()
{
    TemporaryTree tree;
    const auto diskPath = tree.root / "drive";
    const auto start    = tree.root / "start";
    fs::create_directories(diskPath);
    fs::create_directories(start);
    const files::internal::RemovableVolume disk{
        {101, "7:10", "/", diskPath, "/dev/loop10"}, "/dev/loop10", diskPath.filename().string()};

    files::FileBrowserModel automatic(files::FilesConfig{start.string(), false}, {disk});
    require(automatic.inPlaces() && !automatic.canGoBack(), "start_in_places should enter Places with volumes");
    files::FileBrowserModel explicitStart(files::FilesConfig{start.string(), true}, {disk});
    require(!explicitStart.inPlaces() && explicitStart.currentDirectory().get() == start.string(),
            "FILES_START_DIR should win over mounted volumes");
    files::FileBrowserModel withoutVolumes(files::FilesConfig{start.string(), false}, {});
    require(!withoutVolumes.inPlaces() && withoutVolumes.currentDirectory().get() == start.string(),
            "start_in_places without volumes should keep the start folder");
}

void testExplicitStartConfigFlag()
{
    TemporaryTree tree;
    const auto explicitPath = tree.root / "explicit";
    fs::create_directories(explicitPath);
    const char* previousValue   = std::getenv("FILES_START_DIR");
    const bool hadPrevious      = previousValue != nullptr;
    const std::string previous  = hadPrevious ? previousValue : "";
    const bool previousExplicit = hadPrevious && !previous.empty();
    ::setenv("FILES_START_DIR", explicitPath.c_str(), 1);
    const auto explicitConfig = files::defaultFilesConfig();
    require(explicitConfig.explicit_start_directory && explicitConfig.start_directory == explicitPath.string(),
            "FILES_START_DIR should mark the start directory explicit");
    if (hadPrevious) {
        ::setenv("FILES_START_DIR", previous.c_str(), 1);
    } else {
        ::unsetenv("FILES_START_DIR");
    }
    const auto defaultConfig = files::defaultFilesConfig();
    require(defaultConfig.explicit_start_directory == previousExplicit,
            "default config explicit flag should follow FILES_START_DIR");
}

void testVolumeNoticeQueue()
{
    std::deque<files::VolumeNotice> queue;
    const files::VolumeNotice current{"USB removed", 0};
    files::enqueueVolumeNotice(queue, current, {"USB removed", 0});
    require(queue.empty(), "a duplicate of the current notice should be dropped");
    files::enqueueVolumeNotice(queue, current, {"USB disk USB connected — Press U to open", 1});
    files::enqueueVolumeNotice(queue, current, {"USB disk USB connected — Press U to open", 1});
    require(queue.size() == 1, "duplicate queued notices should be dropped");
    for (int index = 0; index < 10; ++index) {
        files::enqueueVolumeNotice(queue, current, {"message " + std::to_string(index), 0});
    }
    require(queue.size() == files::kMaxQueuedVolumeNotices, "the queued notice count should stay bounded");
    require(queue.back().text == "message 9", "the queued notice list should keep the newest notices");
}

void testPaging()
{
    TemporaryTree tree;
    for (int index = 0; index < 11; ++index) {
        writeFile(tree.root / (std::to_string(index) + ".txt"));
    }

    files::FileBrowserModel model(tree.root.string());
    model.refresh();
    require(model.entries().get().size() == 11, "unexpected entry count");
    require(model.selectedIndex().get() == 0, "refresh did not select the first entry");

    model.selectPageDown(4);
    require(model.selectedIndex().get() == 4, "page down did not keep one row of context");
    model.selectPageDown(4);
    require(model.selectedIndex().get() == 8, "second page down selected the wrong entry");
    model.selectPageDown(4);
    require(model.selectedIndex().get() == 10, "page down did not clamp at the last entry");
    model.selectPageUp(4);
    require(model.selectedIndex().get() == 6, "page up selected the wrong entry");
    model.selectPageUp(99);
    require(model.selectedIndex().get() == 0, "page up did not clamp at the first entry");
    model.selectPageDown(0);
    require(model.selectedIndex().get() == 1, "non-positive page size was not clamped");
    model.selectPageDown(std::numeric_limits<int>::max());
    require(model.selectedIndex().get() == 10, "large page size did not clamp at the last entry");
}

void testPreviewSelectionRestoration()
{
    TemporaryTree tree;
    writeFile(tree.root / "first.txt");
    writeFile(tree.root / "second.txt");

    files::FileBrowserModel model(tree.root.string());
    selectName(model, "second.txt");

    files::FileEntry opened;
    require(static_cast<bool>(model.openSelected(&opened)), "opening a regular file failed");
    require(opened.name == "second.txt", "opened file metadata was not returned");
    model.refresh(true);
    require(model.selectedEntry() && model.selectedEntry()->name == "second.txt",
            "refresh did not restore the selected preview file");
}

void testDirectorySelectionRestoration()
{
    TemporaryTree tree;
    fs::create_directories(tree.root / "alpha");
    fs::create_directories(tree.root / "beta");
    writeFile(tree.root / "alpha" / "inside.txt");

    files::FileBrowserModel model(tree.root.string());
    selectName(model, "beta");
    require(static_cast<bool>(model.openSelected()), "opening a directory failed");
    require(model.currentDirectory().get() == fs::canonical(tree.root / "beta").string(),
            "directory target was not canonicalized");
    require(static_cast<bool>(model.goBack()), "returning from a directory failed");
    require(model.selectedEntry() && model.selectedEntry()->name == "beta",
            "returning from a directory did not restore the opened entry");

#if !defined(_WIN32)
    std::error_code error;
    fs::create_directory_symlink(tree.root / "alpha", tree.root / "linked-alpha", error);
    if (!error) {
        selectName(model, "linked-alpha");
        require(static_cast<bool>(model.openSelected()), "opening a symlinked directory failed");
        require(static_cast<bool>(model.goBack()), "returning from a symlinked directory failed");
        require(model.selectedEntry() && model.selectedEntry()->name == "linked-alpha",
                "returning from a symlinked directory did not restore the link entry");
    }
#endif
}

void testRelativeDirectoryAndFailedBack()
{
    TemporaryTree tree;
    fs::create_directories(tree.root / "child");
    files::FileBrowserModel model(tree.root.string());

    require(static_cast<bool>(model.goToDirectory("child")), "relative directory was not resolved from current path");
    require(model.currentDirectory().get() == fs::canonical(tree.root / "child").string(),
            "relative directory resolved against the process cwd");

    std::error_code error;
    fs::remove_all(tree.root, error);
    require(!error, "failed to remove directory for history failure test");
    const auto failed = model.goBack();
    require(!failed, "goBack unexpectedly succeeded after its target was removed");

    fs::create_directories(tree.root / "child");
    require(static_cast<bool>(model.goBack()), "goBack did not retain history after a failed navigation");
    require(model.currentDirectory().get() == fs::canonical(tree.root).string(),
            "goBack did not return to the original directory after recovery");
}

void testDeleteSelectsFirst()
{
    TemporaryTree tree;
    for (const auto* name : {"01.txt", "02.txt", "03.txt"}) {
        writeFile(tree.root / name);
    }
    files::FileBrowserModel model(tree.root.string(), {});
    selectName(model, "02.txt");
    require(static_cast<bool>(model.deleteSelected()), "failed to delete middle entry");
    require(model.selectedEntry() && model.selectedEntry()->name == "01.txt",
            "deleting an entry should reset selection to the first entry");
}

void testDeleteVanishedFile()
{
    TemporaryTree tree;
    writeFile(tree.root / "gone.txt");
    writeFile(tree.root / "stay.txt");
    files::FileBrowserModel model(tree.root.string(), {});
    selectName(model, "gone.txt");
    std::error_code error;
    fs::remove(tree.root / "gone.txt", error);
    require(!error, "failed to remove test file externally");
    const auto result = model.deleteSelected();
    require(static_cast<bool>(result), "deleting a file that vanished externally should succeed");
    require(model.status().get() == "Deleted gone.txt", "vanished delete status is wrong");
    require(indexOf(model, "gone.txt") < 0, "vanished entry was not cleared from the listing");
}

void testRenameReportsOriginalName()
{
    TemporaryTree tree;
    writeFile(tree.root / "old.txt");
    files::FileBrowserModel model(tree.root.string(), {});
    selectName(model, "old.txt");
    require(static_cast<bool>(model.renameSelectedTo("new.txt")), "rename failed");
    require(model.status().get() == "Renamed old.txt", "rename status changed wording");
}

void testMissingFolderMessage()
{
    TemporaryTree tree;
    files::FileBrowserModel model(tree.root.string(), {});
    const auto result = model.goToDirectory((tree.root / "missing").string());
    require(!result, "opening a missing folder unexpectedly succeeded");
    require(result.message == "Open failed: No such file or directory",
            "missing folder error message changed: " + result.message);
}

void testDuplicateVolumeNumbers()
{
    TemporaryTree tree;
    const auto makeDisk = [&](uint64_t id, const std::string& directory) {
        const auto target = tree.root / directory;
        fs::create_directories(target);
        return files::internal::RemovableVolume{{id, "7:10", "/", target, "/dev/loop10"}, "/dev/loop10", "USB"};
    };
    const auto first  = makeDisk(101, "a");
    const auto second = makeDisk(102, "b");
    const auto third  = makeDisk(103, "c");
    const auto fourth = makeDisk(104, "d");

    files::FileBrowserModel model(tree.root.string(), {});
    const auto arrived = model.updateVolumes({first, second, third});
    require(arrived.arrived.size() == 3, "three duplicate drives should arrive");
    model.showPlaces();
    require(indexOf(model, "USB #1") >= 0 && indexOf(model, "USB #2") >= 0 && indexOf(model, "USB #3") >= 0,
            "duplicate drives were not numbered 1..3");
    require(indexOf(model, "USB") < 0, "duplicate drives should keep their number suffix");

    const auto partial = model.updateVolumes({second, third});
    require(partial.removed.size() == 1, "one duplicate drive was removed");
    require(indexOf(model, "USB #2") >= 0 && indexOf(model, "USB #3") >= 0 && indexOf(model, "USB #1") < 0,
            "remaining duplicate drives should keep their numbers");

    const auto lone = model.updateVolumes({third});
    require(lone.removed.size() == 1 && indexOf(model, "USB #3") >= 0,
            "the last remaining duplicate drive should keep its number");

    const auto refilled = model.updateVolumes({third, fourth});
    require(refilled.arrived.size() == 1, "a new duplicate drive should arrive");
    require(indexOf(model, "USB #3") >= 0 && indexOf(model, "USB #1") >= 0 && indexOf(model, "USB #2") < 0,
            "a new duplicate drive should reuse the free number 1");
}

void testStaleMountIdRejected()
{
    TemporaryTree tree;
    const auto source      = tree.root / "source.txt";
    const auto destination = tree.root / "destination";
    writeFile(source, "stale-source\n");
    fs::create_directories(destination);

    files::FileEntry entry;
    entry.path               = source.string();
    entry.name               = source.filename().string();
    entry.mountId            = 987654321ULL;
    const auto missingSource = files::FileBrowserModel::performTransfer(entry, destination.string(), 0, false);
    require(!missingSource.operation && missingSource.operation.message == "Drive disconnected" &&
                missingSource.disconnectedSource == entry.mountId && !fs::exists(destination / entry.name),
            "a stale source mount must be rejected before copying");

    entry.mountId = 0;
    const auto missingDestination =
        files::FileBrowserModel::performTransfer(entry, destination.string(), 987654321ULL, false);
    require(!missingDestination.operation && missingDestination.operation.message == "Drive disconnected" &&
                missingDestination.disconnectedDestination == 987654321ULL && !fs::exists(destination / entry.name),
            "a stale destination mount must be rejected before copying");
}

void testDuplicateCopyMessage()
{
    TemporaryTree tree;
    writeFile(tree.root / "item.txt");
    files::FileBrowserModel model(tree.root.string(), {});
    selectName(model, "item.txt");
    const files::FileEntry entry = *model.selectedEntry();
    require(static_cast<bool>(model.copyEntryTo(entry, tree.root.string())), "first copy failed");
    require(static_cast<bool>(model.copyEntryTo(entry, tree.root.string())), "second copy failed");
    require(fs::exists(tree.root / "item copy 2.txt"), "duplicate copy name was not created");
    require(model.status().get().find("Created copy") == std::string::npos,
            "duplicate copy should not use Created copy wording");
}

void testRefreshFailurePreservesListing()
{
    TemporaryTree tree;
    writeFile(tree.root / "first.txt");
    writeFile(tree.root / "second.txt");

    files::FileBrowserModel model(tree.root.string());
    selectName(model, "second.txt");
    const auto before = model.entries().get();

    std::error_code error;
    fs::remove_all(tree.root, error);
    require(!error, "failed to remove directory for refresh failure test");

    model.refresh(true);
    require(model.entries().get().size() == before.size(), "failed refresh cleared the existing listing");
    require(model.selectedEntry() && model.selectedEntry()->name == "second.txt",
            "failed refresh changed the existing selection");
    require(!model.status().get().empty() && model.status().get() != "Ready" && model.status().get() != "Empty folder",
            "failed refresh did not expose an error status");
}

}  // namespace

int main()
{
    testPlacesAndVolumeChanges();
    testStartInPlacesOption();
    testExplicitStartConfigFlag();
    testVolumeNoticeQueue();
    testPaging();
    testPreviewSelectionRestoration();
    testDirectorySelectionRestoration();
    testRelativeDirectoryAndFailedBack();
    testRefreshFailurePreservesListing();
    testDeleteSelectsFirst();
    testDeleteVanishedFile();
    testRenameReportsOriginalName();
    testMissingFolderMessage();
    testDuplicateVolumeNumbers();
    testStaleMountIdRejected();
    testDuplicateCopyMessage();
    return 0;
}
