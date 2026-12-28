#include "models/command.hpp"
#include "models/file_browser_model.hpp"
#include "models/filesystem_transfer.hpp"

#include <cerrno>
#include <chrono>
#include <csignal>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

namespace fs = std::filesystem;
using namespace files;
using namespace files::internal;

static std::string syncFault;
static unsigned syncCalls;
static unsigned fileSyncCalls;
extern "C" int __real_fsync(int);
extern "C" int __wrap_fsync(int fd)
{
    ++syncCalls;
    std::error_code error;
    const auto link     = fs::read_symlink("/proc/self/fd/" + std::to_string(fd), error);
    const fs::path path = error ? fs::path{} : link;
    if (!error && fs::is_regular_file(path, error) && !error) {
        ++fileSyncCalls;
    }
    const bool fault = syncFault == "parent" ? path.filename() == "Cíl bez jmenovky"
                       : syncFault == "file" ? !path.empty() && fs::is_regular_file(path)
                                             : syncFault == "directory" && path.filename() == "Jiný svazek";
    if (fault) {
        errno = EIO;
        return -1;
    }
    return __real_fsync(fd);
}

int main(int argc, char** argv)
{
    if (argc < 2) {
        return 2;
    }
    const std::string mode = argv[1];
    if (mode == "pipe") {
        const auto start   = std::chrono::steady_clock::now();
        const auto command = runCommand({"/bin/sh", "-c", "sleep 3 & printf complete"});
        const auto elapsed = std::chrono::steady_clock::now() - start;
        std::cout << "elapsed(ms)=" << std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count() << '\n';
        return command && command.output == "complete" && elapsed < std::chrono::seconds(1) ? 0 : 1;
    }
    if (mode == "timeout") {
        bool ok            = true;
        const auto start   = std::chrono::steady_clock::now();
        const auto command = runTimedCommand({"/bin/sh", "-c", "sleep 5"}, std::chrono::milliseconds(200));
        const auto elapsed = std::chrono::steady_clock::now() - start;
        std::cout << "term exit=" << command.exitCode << " timedOut=" << command.timedOut
                  << " ms=" << std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count() << '\n';
        ok = ok && command.timedOut && command.exitCode == 124 && elapsed < std::chrono::milliseconds(1500);
        const auto ignoredStart = std::chrono::steady_clock::now();
        const auto ignored =
            runTimedCommand({"/bin/sh", "-c", "trap '' TERM; sleep 5"}, std::chrono::milliseconds(200));
        const auto ignoredElapsed = std::chrono::steady_clock::now() - ignoredStart;
        std::cout << "kill exit=" << ignored.exitCode << " timedOut=" << ignored.timedOut
                  << " ms=" << std::chrono::duration_cast<std::chrono::milliseconds>(ignoredElapsed).count() << '\n';
        ok = ok && ignored.timedOut && ignored.exitCode == 124 && ignoredElapsed >= std::chrono::milliseconds(2000) &&
             ignoredElapsed < std::chrono::seconds(5);

        int earlyExits    = 0;
        int falseTimeouts = 0;
        for (int iteration = 0; iteration < 2; ++iteration) {
            const auto early =
                runTimedCommand({"/bin/sh", "-c", "exec >/dev/null 2>&1; sleep 0.28"}, std::chrono::milliseconds(300));
            if (early.timedOut) {
                ++falseTimeouts;
            } else if (early.exitCode == 0) {
                ++earlyExits;
            }
        }
        std::cout << "early exit0=" << earlyExits << " falseTimeouts=" << falseTimeouts << '\n';
        ok = ok && earlyExits == 2 && falseTimeouts == 0;

        const auto group =
            runTimedCommand({"/bin/sh", "-c", "(trap '' TERM; exec sleep 5 >/dev/null 2>&1) & echo $!; exec sleep 5"},
                            std::chrono::milliseconds(250));
        long grandchild = 0;
        {
            std::istringstream output(group.output);
            output >> grandchild;
        }
        bool alive = false;
        if (grandchild > 0) {
            for (int check = 0; check < 30; ++check) {
                std::ifstream stat("/proc/" + std::to_string(grandchild) + "/stat");
                std::string line;
                if (!std::getline(stat, line)) {
                    alive = false;
                    break;
                }
                const auto closeParen = line.rfind(") ");
                if (closeParen == std::string::npos || closeParen + 2 >= line.size()) {
                    alive = false;
                    break;
                }
                alive = line[closeParen + 2] != 'Z';
                if (!alive || check == 29) {
                    break;
                }
                usleep(10000);
            }
        }
        if (alive && grandchild > 0) {
            ::kill(static_cast<pid_t>(grandchild), SIGKILL);
        }
        std::cout << "group exit=" << group.exitCode << " timedOut=" << group.timedOut << " grandchild=" << grandchild
                  << " alive=" << alive << '\n';
        ok = ok && group.timedOut && group.exitCode == 124 && grandchild > 0 && !alive;
        return ok ? 0 : 1;
    }
    if (mode == "xdev") {
        const auto stamp          = std::chrono::steady_clock::now().time_since_epoch().count();
        const fs::path sourceRoot = fs::temp_directory_path() / ("files-probe-xdev-src-" + std::to_string(::getpid()) +
                                                                 "-" + std::to_string(stamp));
        const fs::path destinationRoot =
            fs::path("/dev/shm") / ("files-probe-xdev-dst-" + std::to_string(::getpid()) + "-" + std::to_string(stamp));
        std::error_code error;
        fs::create_directories(sourceRoot / "tree", error);
        fs::create_directories(destinationRoot, error);
        struct stat sourceInfo{};
        struct stat destinationInfo{};
        const bool separate = ::stat(sourceRoot.c_str(), &sourceInfo) == 0 &&
                              ::stat(destinationRoot.c_str(), &destinationInfo) == 0 &&
                              sourceInfo.st_dev != destinationInfo.st_dev;
        if (!separate) {
            fs::remove_all(sourceRoot, error);
            fs::remove_all(destinationRoot, error);
            std::cout << "skip: temporary directory and /dev/shm share a filesystem\n";
            return 0;
        }
        std::ofstream(sourceRoot / "tree" / "payload.txt") << "xdev-fsync\n";
        const auto moved = movePathToDirectory(sourceRoot / "tree", destinationRoot);
        std::cout << "moved=" << static_cast<bool>(moved) << " fileFsyncCalls=" << fileSyncCalls
                  << " detail=" << moved.detail << '\n';
        const bool ok = moved && fileSyncCalls > 0 && !fs::exists(sourceRoot / "tree") &&
                        fs::exists(destinationRoot / "tree" / "payload.txt");
        fs::remove_all(sourceRoot, error);
        fs::remove_all(destinationRoot, error);
        return ok ? 0 : 1;
    }
    const fs::path source      = argv[2];
    const fs::path destination = argv[3];
    if (mode == "space" || mode == "readonly" || mode == "permission") {
        FileBrowserModel browser(source.parent_path().string());
        FileEntry entry;
        entry.path        = source.string();
        entry.name        = source.filename().string();
        const auto copied = browser.copyEntryTo(entry, destination.string());
        std::cout << copied.message << '\n';
        const char* expected = mode == "space"      ? "Disk is full"
                               : mode == "readonly" ? "Disk is read-only"
                                                    : "Permission denied";
        return !copied && copied.message.find(expected) != std::string::npos ? 0 : 1;
    }
    if (mode == "sync-file" || mode == "sync-directory" || mode == "sync-parent") {
        syncFault = mode.substr(5);
    }
    const auto moved = movePathToDirectory(source, destination);
    std::cout << moved.detail << " fsync calls=" << syncCalls << '\n';
    if (mode == "move") {
        return moved && !fs::exists(source) && fs::exists(destination / source.filename()) ? 0 : 1;
    }
    if (mode == "mount" || mode == "bind") {
        return !moved && moved.detail.find("mounted") != std::string::npos &&
                       fs::exists(source / "Jiný svazek/chráněný.txt") && !fs::exists(destination / source.filename())
                   ? 0
                   : 1;
    }
    return !moved && syncCalls > 0 && fs::exists(source / "Příliš žluťoučký.txt") ? 0 : 1;
}
