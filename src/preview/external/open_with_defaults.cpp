#include "preview/external/open_with_defaults.hpp"

#include "models/file_type_registry.hpp"
#include <spdlog/spdlog.h>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <system_error>
#include <utility>

namespace files {
namespace {

constexpr size_t kMaxConfigBytes = 64 * 1024;
constexpr size_t kMaxLineBytes   = 512;
constexpr size_t kMaxEntries     = 64;
constexpr size_t kMaxKeyBytes    = 128;
constexpr size_t kMaxValueBytes  = 255;

std::string trim(const std::string& value)
{
    size_t begin = 0;
    size_t end   = value.size();
    while (begin < end && (value[begin] == ' ' || value[begin] == '\t')) {
        ++begin;
    }
    while (end > begin && (value[end - 1] == ' ' || value[end - 1] == '\t' || value[end - 1] == '\r')) {
        --end;
    }
    return value.substr(begin, end - begin);
}

bool validKey(const std::string& key)
{
    if (key.size() <= 1 || key.size() > kMaxKeyBytes || key.front() != '.') {
        return false;
    }
    for (unsigned char c : key) {
        if (c <= 0x20 || c == 0x7f) {
            return false;
        }
    }
    return true;
}

bool validValue(const std::string& value)
{
    if (value.empty() || value.size() > kMaxValueBytes) {
        return false;
    }
    if (value.front() == ' ' || value.front() == '\t' || value.back() == ' ' || value.back() == '\t') {
        return false;
    }
    for (unsigned char c : value) {
        if (c < 0x20 || c == 0x7f) {
            return false;
        }
    }
    return true;
}

bool writeAtomically(const std::string& configuredPath, const std::map<std::string, std::string>& defaults)
{
    if (configuredPath.empty()) {
        spdlog::error("OpenWithDefaults: empty config path");
        return false;
    }
    const std::filesystem::path path(configuredPath);
    const std::filesystem::path parent = path.parent_path();
    if (!parent.empty()) {
        std::error_code error;
        std::filesystem::create_directories(parent, error);
        if (error) {
            spdlog::error("OpenWithDefaults: cannot create {}: {}", parent.string(), error.message());
            return false;
        }
    }

    const std::filesystem::path temp = std::filesystem::path(configuredPath + ".tmp");
    std::ofstream out(temp, std::ios::binary | std::ios::trunc);
    if (!out) {
        spdlog::error("OpenWithDefaults: cannot write {}", temp.string());
        return false;
    }
    for (const auto& entry : defaults) {
        out << entry.first << '=' << entry.second << '\n';
    }
    out.flush();
    out.close();
    if (!out) {
        spdlog::error("OpenWithDefaults: write failed for {}", temp.string());
        std::error_code remove_error;
        std::filesystem::remove(temp, remove_error);
        return false;
    }

    std::error_code error;
    std::filesystem::rename(temp, path, error);
    if (error) {
        spdlog::error("OpenWithDefaults: cannot replace {}: {}", configuredPath, error.message());
        std::error_code remove_error;
        std::filesystem::remove(temp, remove_error);
        return false;
    }
    return true;
}

std::string normalizedKey(const std::string& extension)
{
    if (extension.empty()) {
        return {};
    }
    return normalizedExtension(extension);
}

}  // namespace

std::string defaultOpenWithDefaultsPath()
{
    const char* override_path = std::getenv("FILES_OPEN_WITH_CONFIG");
    if (override_path && override_path[0] != '\0') {
        return override_path;
    }
    const char* xdg = std::getenv("XDG_CONFIG_HOME");
    if (xdg && xdg[0] != '\0') {
        return std::string(xdg) + "/cardputer-files/open-with.conf";
    }
    const char* home = std::getenv("HOME");
    const std::string base = home && home[0] != '\0' ? home : ".";
    return base + "/.config/cardputer-files/open-with.conf";
}

OpenWithDefaults::OpenWithDefaults(std::string path) : _path(std::move(path))
{
}

void OpenWithDefaults::load()
{
    _defaults.clear();
    _read_error = false;

    std::error_code error;
    const std::filesystem::file_status status = std::filesystem::status(_path, error);
    if (error) {
        if (error != std::errc::no_such_file_or_directory) {
            spdlog::warn("OpenWithDefaults: cannot access {}: {}", _path, error.message());
            _read_error = true;
        }
        return;
    }
    if (status.type() == std::filesystem::file_type::not_found) {
        return;
    }
    if (status.type() != std::filesystem::file_type::regular) {
        spdlog::warn("OpenWithDefaults: {} is not a regular file", _path);
        _read_error = true;
        return;
    }
    const uintmax_t size = std::filesystem::file_size(_path, error);
    if (error) {
        spdlog::warn("OpenWithDefaults: cannot stat {}: {}", _path, error.message());
        _read_error = true;
        return;
    }
    if (size > kMaxConfigBytes) {
        spdlog::warn("OpenWithDefaults: {} is too large ({} bytes)", _path, size);
        _read_error = true;
        return;
    }

    std::ifstream in(_path, std::ios::binary);
    if (!in) {
        spdlog::warn("OpenWithDefaults: cannot read {}", _path);
        _read_error = true;
        return;
    }
    std::string content(static_cast<size_t>(size), '\0');
    if (size > 0) {
        in.read(content.data(), static_cast<std::streamsize>(size));
        if (in.bad()) {
            spdlog::warn("OpenWithDefaults: read failed for {}", _path);
            _read_error = true;
            return;
        }
        content.resize(static_cast<size_t>(in.gcount()));
    }

    size_t line_number = 0;
    size_t start       = 0;
    while (start <= content.size()) {
        const size_t newline = content.find('\n', start);
        const size_t end     = newline == std::string::npos ? content.size() : newline;
        std::string line     = content.substr(start, end - start);
        start                = newline == std::string::npos ? content.size() + 1 : newline + 1;
        ++line_number;
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (line.size() > kMaxLineBytes) {
            spdlog::warn("OpenWithDefaults: ignoring overlong line {} in {}", line_number, _path);
            continue;
        }
        const std::string trimmed = trim(line);
        if (trimmed.empty() || trimmed.front() == '#') {
            continue;
        }
        const size_t equals = trimmed.find('=');
        if (equals == std::string::npos) {
            spdlog::warn("OpenWithDefaults: ignoring malformed line {} in {}", line_number, _path);
            continue;
        }
        const std::string raw_key = trim(trimmed.substr(0, equals));
        const std::string value   = trim(trimmed.substr(equals + 1));
        if (!validKey(raw_key) || !validValue(value)) {
            spdlog::warn("OpenWithDefaults: ignoring invalid line {} in {}", line_number, _path);
            continue;
        }
        const std::string key = normalizedKey(raw_key);
        if (_defaults.find(key) == _defaults.end() && _defaults.size() >= kMaxEntries) {
            spdlog::warn("OpenWithDefaults: too many defaults in {}, ignoring line {}", _path, line_number);
            continue;
        }
        _defaults[key] = value;
    }
}

std::string OpenWithDefaults::get(const std::string& extension) const
{
    if (extension.empty()) {
        return {};
    }
    const auto it = _defaults.find(normalizedKey(extension));
    return it == _defaults.end() ? std::string() : it->second;
}

bool OpenWithDefaults::has(const std::string& extension) const
{
    if (extension.empty()) {
        return false;
    }
    return _defaults.find(normalizedKey(extension)) != _defaults.end();
}

bool OpenWithDefaults::set(const std::string& extension, const std::string& value)
{
    const std::string key = normalizedKey(extension);
    if (!validKey(key) || !validValue(value)) {
        return false;
    }
    if (_read_error) {
        spdlog::warn("OpenWithDefaults: refusing to overwrite unreadable {}", _path);
        return false;
    }
    if (_defaults.find(key) == _defaults.end() && _defaults.size() >= kMaxEntries) {
        spdlog::warn("OpenWithDefaults: too many defaults in {}", _path);
        return false;
    }
    std::map<std::string, std::string> updated = _defaults;
    updated[key]                               = value;
    if (!writeAtomically(_path, updated)) {
        return false;
    }
    _defaults = std::move(updated);
    _read_error = false;
    return true;
}

bool OpenWithDefaults::clear(const std::string& extension)
{
    const std::string key = normalizedKey(extension);
    if (!validKey(key)) {
        return false;
    }
    if (_read_error) {
        spdlog::warn("OpenWithDefaults: refusing to overwrite unreadable {}", _path);
        return false;
    }
    if (_defaults.find(key) == _defaults.end()) {
        return true;
    }
    std::map<std::string, std::string> updated = _defaults;
    updated.erase(key);
    if (!writeAtomically(_path, updated)) {
        return false;
    }
    _defaults = std::move(updated);
    return true;
}

}  // namespace files
