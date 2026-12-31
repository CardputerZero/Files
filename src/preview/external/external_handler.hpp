#pragma once

#include "preview/external/desktop_entry.hpp"
#include <string>
#include <vector>

namespace files {

// An installed APPLaunch app that claims a file type.
struct ExternalHandler {
    std::string desktopFile;
    std::string name;
    std::string executable;
    std::string workDir;
    std::vector<ExecArgument> argvTemplate;
    std::vector<std::string> extensions;
};

// The normalized applications directory: FILES_APPLICATIONS_DIR when set,
// otherwise /usr/share/APPLaunch/applications.
std::string externalApplicationsDir();

// Makes an applications directory absolute (when resolvable) and removes
// trailing slashes.
std::string normalizeApplicationDir(const std::string& dir);

// Reads the applications directory each call and returns all usable ".desktop"
// entries (sorted by filename) that claim the file extension.
std::vector<ExternalHandler> findExternalHandlers(const std::string& extension);

// Reads the applications directory each call and returns the first usable
// ".desktop" entry (sorted by filename) that claims the file extension.
bool findExternalHandler(const std::string& extension, ExternalHandler& out);

// Expands a handler's Exec template with the file path.
std::vector<std::string> buildExternalArgv(const ExternalHandler& handler, const std::string& filePath);

// Copies the inherited environment, replaces any FILES_OPENED_FROM= entry
// with a single FILES_OPENED_FROM=1, and keeps the other variables.
std::vector<std::string> buildExternalEnvironment(const std::vector<std::string>& currentEnvironment);

}  // namespace files
