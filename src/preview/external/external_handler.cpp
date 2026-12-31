#include "preview/external/external_handler.hpp"

#include "models/file_type_registry.hpp"
#include <spdlog/spdlog.h>
#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <system_error>
#include <utility>

#if defined(__unix__) || defined(__APPLE__)
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace files {
namespace {

constexpr size_t kMaxNameBytes = 128;
constexpr size_t kMaxExecBytes = 512;

std::string parentDir(const std::string& path)
{
    const size_t slash = path.find_last_of('/');
    if (slash == std::string::npos) {
        return ".";
    }
    return slash == 0 ? "/" : path.substr(0, slash);
}

bool containsControl(const std::string& value)
{
    return std::any_of(value.begin(), value.end(), [](unsigned char c) { return c < 0x20 || c == 0x7f; });
}

bool executableFile(const std::string& path)
{
#if defined(__unix__) || defined(__APPLE__)
    struct stat status {};
    if (::stat(path.c_str(), &status) != 0 || !S_ISREG(status.st_mode)) {
        return false;
    }
    return ::access(path.c_str(), X_OK) == 0;
#else
    (void)path;
    return true;
#endif
}

bool usableDesktopEntry(const DesktopEntry& entry)
{
    if (entry.hidden || entry.no_display || entry.terminal || !entry.application) {
        return false;
    }
    if (entry.exec.empty() || entry.exec.size() > kMaxExecBytes || entry.extensions.empty()) {
        return false;
    }
    if (entry.name.size() > kMaxNameBytes || containsControl(entry.name) || containsControl(entry.exec)) {
        return false;
    }
    return true;
}

bool parseDesktopFile(const std::string& path, const std::string& appRoot, ExternalHandler& handler)
{
    std::ifstream in(path);
    DesktopEntry entry;
    if (!parseDesktopEntry(in, entry) || !usableDesktopEntry(entry)) {
        return false;
    }
    std::vector<ExecArgument> argv;
    if (!splitDesktopExec(entry.exec, argv)) {
        spdlog::warn("ExternalPreview: unusable Exec in {}", path);
        return false;
    }
    std::string program = expandDesktopExec(argv, {})[0];
    if (program.front() != '/') {
        program = appRoot + "/" + program;
    }
    if (!executableFile(program)) {
        spdlog::warn("ExternalPreview: {} is not executable ({})", program, path);
        return false;
    }
    argv.front().parts.clear();
    argv.front().parts.push_back(ExecArgument::Part{false, program});
    handler.desktopFile  = path;
    handler.name         = entry.name.empty() ? program : entry.name;
    handler.executable   = program;
    handler.workDir      = appRoot;
    handler.argvTemplate = std::move(argv);
    handler.extensions   = std::move(entry.extensions);
    return true;
}

}  // namespace

std::string normalizeApplicationDir(const std::string& dir)
{
    if (dir.empty()) {
        return {};
    }
    std::error_code error;
    std::filesystem::path normalized = std::filesystem::weakly_canonical(dir, error);
    if (error || normalized.is_relative()) {
        error.clear();
        normalized = std::filesystem::absolute(dir, error);
        if (error) {
            normalized = std::filesystem::path(dir);
        }
    }
    std::string out = normalized.lexically_normal().string();
    while (out.size() > 1 && out.back() == '/') {
        out.pop_back();
    }
    return out;
}

std::string externalApplicationsDir()
{
    const char* dir = std::getenv("FILES_APPLICATIONS_DIR");
    if (dir && dir[0] != '\0') {
        return normalizeApplicationDir(dir);
    }
    return "/usr/share/APPLaunch/applications";
}

std::vector<ExternalHandler> findExternalHandlers(const std::string& extension)
{
    std::vector<ExternalHandler> handlers;
#if defined(__unix__) || defined(__APPLE__)
    if (extension.empty()) {
        return handlers;
    }
    const std::string ext  = normalizedExtension(extension);
    const std::string dir  = externalApplicationsDir();
    const std::string root = parentDir(dir);
    DIR* d                 = ::opendir(dir.c_str());
    if (!d) {
        spdlog::warn("ExternalPreview: cannot open applications directory {}: {}", dir, std::strerror(errno));
        return handlers;
    }
    std::vector<std::string> names;
    while (dirent* entry = ::readdir(d)) {
        const std::string name = entry->d_name;
        if (name.size() > 8 && name.compare(name.size() - 8, 8, ".desktop") == 0) {
            names.push_back(name);
        }
    }
    ::closedir(d);
    std::sort(names.begin(), names.end());
    for (const std::string& name : names) {
        ExternalHandler handler;
        if (!parseDesktopFile(dir + "/" + name, root, handler)) {
            continue;
        }
        if (std::find(handler.extensions.begin(), handler.extensions.end(), ext) != handler.extensions.end()) {
            handlers.push_back(std::move(handler));
        }
    }
#else
    (void)extension;
#endif
    return handlers;
}

bool findExternalHandler(const std::string& extension, ExternalHandler& out)
{
    std::vector<ExternalHandler> handlers = findExternalHandlers(extension);
    if (handlers.empty()) {
        return false;
    }
    out = std::move(handlers.front());
    return true;
}

std::vector<std::string> buildExternalArgv(const ExternalHandler& handler, const std::string& filePath)
{
    return expandDesktopExec(handler.argvTemplate, filePath);
}

std::vector<std::string> buildExternalEnvironment(const std::vector<std::string>& currentEnvironment)
{
    constexpr const char* kPrefix = "FILES_OPENED_FROM=";
    constexpr size_t kPrefixLength = 18;
    std::vector<std::string> env;
    for (const std::string& var : currentEnvironment) {
        if (var.compare(0, kPrefixLength, kPrefix) != 0) {
            env.push_back(var);
        }
    }
    env.emplace_back("FILES_OPENED_FROM=1");
    return env;
}

}  // namespace files
