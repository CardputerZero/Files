#pragma once

#include <map>
#include <string>

namespace files {

// Path of the open-with defaults file. FILES_OPEN_WITH_CONFIG overrides the
// normal user config location.
std::string defaultOpenWithDefaultsPath();

// Saved default handler per file extension: "" means none, "builtin" means the
// built-in preview, any other value is a ".desktop" filename.
class OpenWithDefaults {
public:
    explicit OpenWithDefaults(std::string path = defaultOpenWithDefaultsPath());

    void load();
    std::string get(const std::string& extension) const;
    bool has(const std::string& extension) const;
    bool set(const std::string& extension, const std::string& value);
    bool clear(const std::string& extension);

private:
    std::string _path;
    std::map<std::string, std::string> _defaults;
    bool _read_error = false;
};

}  // namespace files
