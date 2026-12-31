#include "models/removable_volumes.hpp"

#include "models/command.hpp"
#include <spdlog/spdlog.h>
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <fstream>
#include <mutex>
#include <pwd.h>
#include <unistd.h>
#include <vector>
#if defined(__linux__)
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#endif

namespace files::internal {
namespace fs = std::filesystem;
namespace {

struct UserIdentity {
    std::string name;
    std::string home;
};

struct UserIdentityState {
    std::mutex mutex;
    bool resolved = false;
    bool warned   = false;
    UserIdentity identity;
};

UserIdentityState& userIdentityState()
{
    static UserIdentityState state;
    return state;
}

UserIdentity currentUserIdentity()
{
    auto& state = userIdentityState();
    std::lock_guard<std::mutex> lock(state.mutex);
    if (state.resolved) {
        return state.identity;
    }
    const long configured_size = ::sysconf(_SC_GETPW_R_SIZE_MAX);
    std::vector<char> buffer(static_cast<size_t>(configured_size > 0 ? configured_size : 16384));
    for (;;) {
        passwd entry{};
        passwd* found   = nullptr;
        const int error = ::getpwuid_r(::getuid(), &entry, buffer.data(), buffer.size(), &found);
        if (error == ERANGE && buffer.size() < (1u << 20)) {
            buffer.resize(buffer.size() * 2);
            continue;
        }
        if (error == 0 && found) {
            if (found->pw_name) {
                state.identity.name = found->pw_name;
            }
            if (found->pw_dir) {
                state.identity.home = found->pw_dir;
            }
            state.resolved = true;
            return state.identity;
        }
        if (!state.warned) {
            spdlog::warn("RemovableVolumes: cannot resolve current user: {}",
                         error != 0 ? std::strerror(error) : "user entry not found");
            state.warned = true;
        }
        return {};
    }
}

fs::path blockPath(const fs::path& sysfs, const MountRecord& mount)
{
    if (mount.source.string().rfind("/dev/", 0) != 0) {
        return {};
    }
    std::error_code ec;
    auto path = fs::canonical(sysfs / "dev/block" / mount.deviceNumber, ec);
#if defined(__linux__)
    // FUSE filesystems have an anonymous mount device number.
    if (ec && mount.deviceNumber.rfind("0:", 0) == 0) {
        struct stat status{};
        if (stat(mount.source.c_str(), &status) == 0 && S_ISBLK(status.st_mode)) {
            const auto number = std::to_string(major(status.st_rdev)) + ":" + std::to_string(minor(status.st_rdev));
            path              = fs::canonical(sysfs / "dev/block" / number, ec);
        }
    }
#endif
    return ec ? fs::path{} : path;
}

fs::path diskPath(const fs::path& block)
{
    std::error_code ec;
    return fs::exists(block / "partition", ec) ? block.parent_path() : block;
}

bool usbDisk(fs::path path)
{
    for (; path.has_parent_path() && path != path.parent_path(); path = path.parent_path()) {
        std::error_code ec;
        if (fs::read_symlink(path / "subsystem", ec).filename() == "usb") {
            return true;
        }
    }
    return false;
}

bool removableDisk(const fs::path& path)
{
    std::ifstream stream(path / "removable");
    char flag = '0';
    stream >> flag;
    return flag == '1';
}

CommandResult runUdisks(const EjectOperations& operations, const char* action, const fs::path& device)
{
    std::vector<std::string> arguments{"/usr/bin/udisksctl", action, "--no-user-interaction", "-b", device.string()};
    auto result = operations.command(arguments);
    if (result || (result.output.find("NotAuthorized") == std::string::npos &&
                   result.output.find("MountedByOtherUser") == std::string::npos)) {
        return result;
    }
    // APPLaunch may run outside an active polkit session. Respect an existing sudo policy.
    arguments.insert(arguments.begin(), {"/usr/bin/sudo", "-n", "--"});
    auto elevated = operations.command(arguments);
    if (!elevated) {
        elevated.output = result.output + elevated.output;
    }
    return elevated;
}

FileOperationResult ejectError(std::string message, const CommandResult& result)
{
    if (result.timedOut) {
        message += "\nOperation timed out";
    }
    if (!result.output.empty()) {
        message += "\n" + result.output;
    }
    spdlog::warn("RemovableVolumes: {}", message);
    return {FileOperationStatus::Failed, std::move(message)};
}

EjectOperations defaultEjectOperations()
{
    return EjectOperations{
        [] { return currentMounts(); }, [](uint64_t id) { return volumePresent(id); },
        [](const MountRecord& mount) {
            const auto block = blockPath("/sys", mount);
            return block.empty() ? fs::path{} : fs::path("/dev") / diskPath(block).filename();
        },
        [](const std::vector<std::string>& arguments) { return runTimedCommand(arguments, std::chrono::seconds(15)); }};
}

}  // namespace

std::string currentUserName()
{
    return currentUserIdentity().name;
}

std::string currentUserHome()
{
    return currentUserIdentity().home;
}

std::vector<RemovableVolume> removableVolumes(const std::vector<MountRecord>& mounts, const fs::path& mediaDirectory,
                                              const fs::path& sysfs)
{
    std::vector<RemovableVolume> volumes;
    for (const auto& mount : mounts) {
        if (mount.target.parent_path() != mediaDirectory && mount.target.parent_path() != "/media" &&
            mount.target.parent_path() != fs::path("/run") / mediaDirectory.relative_path()) {
            continue;
        }
        auto block = blockPath(sysfs, mount);
        if (block.empty()) {
            continue;
        }
        const auto disk = diskPath(block);
        const bool usb  = usbDisk(disk);
        const bool loop = disk.filename().string().rfind("loop", 0) == 0;
        if (!usb && !loop && !removableDisk(disk)) {
            continue;
        }
        auto device   = mount;
        device.source = fs::path("/dev") / block.filename();
        volumes.push_back(
            {std::move(device), fs::path("/dev") / disk.filename(), mount.target.filename().string(), usb});
    }
    std::sort(volumes.begin(), volumes.end(), [](const auto& a, const auto& b) {
        return a.name == b.name ? a.mount.target < b.mount.target : a.name < b.name;
    });
    return volumes;
}

std::vector<RemovableVolume> removableVolumes()
{
#if defined(__linux__)
    const std::string user = currentUserName();
    if (!user.empty()) {
        return removableVolumes(currentMounts(), fs::path("/media") / user, "/sys");
    }
#endif
    return {};
}

bool volumeContains(const RemovableVolume& volume, const fs::path& path)
{
    const fs::path relative = path.lexically_relative(volume.mount.target);
    return !relative.empty() && *relative.begin() != "..";
}

bool volumePresent(uint64_t id)
{
    if (!id) {
        return true;
    }
    const auto mounts = currentMounts();
    return std::any_of(mounts.begin(), mounts.end(),
                       [id](const auto& mount) { return mount.id == id && !blockPath("/sys", mount).empty(); });
}

TransferDirectory::TransferDirectory(const fs::path& directory, uint64_t mountId) : _mountId(mountId), _path(directory)
{
#if defined(__linux__)
    if (_mountId) {
        const int fd = open(directory.c_str(), O_PATH | O_DIRECTORY | O_CLOEXEC);
        struct statx status{};
        if (fd >= 0 && statx(fd, "", AT_EMPTY_PATH, STATX_MNT_ID, &status) == 0 && (status.stx_mask & STATX_MNT_ID) &&
            status.stx_mnt_id == _mountId) {
            _fd   = fd;
            _path = fs::path("/proc/self/fd") / std::to_string(fd) / ".";
        } else if (fd >= 0) {
            close(fd);
        }
    }
#endif
}

TransferDirectory::~TransferDirectory()
{
    if (_fd >= 0) {
        close(_fd);
    }
}

bool TransferDirectory::connected() const
{
    return !_mountId || (_fd >= 0 && volumePresent(_mountId));
}

FileOperationResult ejectVolumeWith(const RemovableVolume& volume, const CommandOutput& progress,
                                    const EjectOperations& operations)
{
    if (!operations.present(volume.mount.id)) {
        spdlog::warn("RemovableVolumes: drive disconnected before eject '{}'", volume.displayName());
        return {FileOperationStatus::NotFound, "Drive disconnected"};
    }
    const auto mounts = operations.mounts();
    // udisksctl selects by device. Avoid unmounting a different alias of the same device.
    if (std::count_if(mounts.begin(), mounts.end(),
                      [&volume](const auto& mount) { return mount.deviceNumber == volume.mount.deviceNumber; }) != 1) {
        spdlog::warn("RemovableVolumes: drive has multiple mount points '{}'", volume.mount.source.string());
        return {FileOperationStatus::Failed, "Drive has multiple mount points"};
    }
    const auto displayName = volume.displayName();
    if (progress) {
        progress("Unmounting " + displayName + "…");
    }
    const auto unmount = runUdisks(operations, "unmount", volume.mount.source);
    if (!unmount || operations.present(volume.mount.id)) {
        if (unmount.output.find("DeviceBusy") != std::string::npos ||
            unmount.output.find("target is busy") != std::string::npos) {
            spdlog::warn("RemovableVolumes: drive is in use '{}'", displayName);
            return {FileOperationStatus::Failed,
                    displayName + " is in use.\nClose files on " + displayName + ", then press E to eject again."};
        }
        return ejectError("Could not unmount " + displayName, unmount);
    }
    if (!volume.powerOff) {
        return {FileOperationStatus::Ok, "You can unplug " + displayName + " now."};
    }

    for (const auto& mount : operations.mounts()) {
        const auto disk = operations.diskForMount(mount);
        if (!disk.empty() && disk == volume.disk) {
            spdlog::warn("RemovableVolumes: other volumes on '{}' are still mounted", displayName);
            return {FileOperationStatus::Failed, "Other volumes on " + displayName + " are still mounted."};
        }
    }
    if (progress) {
        progress("Powering off " + displayName + "…");
    }
    const auto power = runUdisks(operations, "power-off", volume.disk);
    if (!power) {
        return ejectError("Unmounted. Could not power off " + displayName, power);
    }
    return {FileOperationStatus::Ok, "You can unplug " + displayName + " now."};
}

FileOperationResult ejectVolume(const RemovableVolume& volume, const CommandOutput& progress)
{
    return ejectVolumeWith(volume, progress, defaultEjectOperations());
}

}  // namespace files::internal
