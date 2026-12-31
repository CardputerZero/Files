#pragma once

#include <string>

namespace files {

struct FilesConfig {
    std::string start_directory;
    bool explicit_start_directory = false;
};

FilesConfig defaultFilesConfig();
std::string defaultStartDirectory();
std::string normalizeDirectoryPath(const std::string& path);

}  // namespace files
