#include "preview/external/open_with_defaults.hpp"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

#if defined(__unix__) || defined(__APPLE__)
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace {

void require(bool condition, const std::string& message)
{
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(1);
    }
}

void writeFile(const fs::path& path, const std::string& content)
{
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
    out.close();
}

std::string readFile(const fs::path& path)
{
    std::ifstream in(path, std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

struct Fixture {
    fs::path root;
    fs::path config;

    explicit Fixture(const std::string& name)
    {
        const fs::path raw =
            fs::temp_directory_path() / ("files-open-with-" + name + "-" + std::to_string(::getpid()));
        fs::remove_all(raw);
        fs::create_directories(raw);
        root   = fs::weakly_canonical(raw);
        config = root / "open-with.conf";
        setenv("FILES_OPEN_WITH_CONFIG", config.c_str(), 1);
    }

    ~Fixture()
    {
        unsetenv("FILES_OPEN_WITH_CONFIG");
        fs::remove_all(root);
    }
};

}  // namespace

int main()
{
    {
        Fixture f("roundtrip");
        require(files::defaultOpenWithDefaultsPath() == f.config.string(), "env override config path");

        files::OpenWithDefaults defaults;
        defaults.load();
        require(!defaults.has(".pdf"), "missing file has no default");
        require(defaults.get(".pdf").empty(), "missing file get is empty");
        require(defaults.get("").empty(), "empty extension has no default");
        require(!defaults.has(""), "empty extension has no default entry");
        require(defaults.clear(".pdf"), "clear missing entry returns true");
        require(!defaults.clear(""), "clear rejects empty extension");
        require(!defaults.set("", "x.desktop"), "set rejects empty extension");

        require(defaults.set(".PDF", "czpdf.desktop"), "set saves a default");
        require(defaults.get(".pdf") == "czpdf.desktop", "extension normalized to lowercase");
        require(defaults.has(".pdf"), "has reports the saved default");
        require(readFile(f.config) == ".pdf=czpdf.desktop\n", "saved file format");

        files::OpenWithDefaults reloaded(f.config.string());
        reloaded.load();
        require(reloaded.get(".pdf") == "czpdf.desktop", "reload reads saved default");

        require(defaults.set(".pdf", "builtin"), "replace default");
        require(defaults.get(".pdf") == "builtin", "memory updated after replace");
        require(readFile(f.config) == ".pdf=builtin\n", "file updated after replace");

        require(defaults.clear(".pdf"), "clear existing default");
        require(!defaults.has(".pdf"), "cleared from memory");
        files::OpenWithDefaults after_clear(f.config.string());
        after_clear.load();
        require(!after_clear.has(".pdf"), "cleared from file");
    }

    {
        Fixture f("parsing");
        std::string content = "# comment\n\nnoequals\ndoc=missing.desktop\n.txt=Note App.desktop\r\n"
                              ".pdf=first.desktop\n.pdf=second.desktop\n.bad=has";
        content.push_back('\x01');
        content += "control\n.empty=\n  .lead =  spaced.desktop  \n.bad key=value\n";
        writeFile(f.config, content);

        files::OpenWithDefaults defaults(f.config.string());
        defaults.load();
        require(defaults.get(".txt") == "Note App.desktop", "value may contain spaces");
        require(defaults.get(".pdf") == "second.desktop", "later duplicate wins");
        require(defaults.get(".lead") == "spaced.desktop", "spaces around key and value trimmed");
        require(!defaults.has(".doc"), "missing-dot key line ignored");
        require(!defaults.has(".bad"), "control character value line ignored");
        require(!defaults.has(".empty"), "empty value line ignored");

        require(!defaults.set(".pdf", "a\nb"), "newline in value rejected");
        const std::string nul_value("a\0b", 3);
        require(!defaults.set(".pdf", nul_value), "NUL in value rejected");
        require(!defaults.set(".pdf", "a\x01b"), "control char in value rejected");
        require(!defaults.set(".", "viewer.desktop"), "dot-only extension rejected");
        require(defaults.get(".pdf") == "second.desktop", "failed set does not change memory");
    }

    {
        Fixture f("write-failure");
        writeFile(f.root / "blocked", "not a directory");
        const fs::path blocked = f.root / "blocked" / "open-with.conf";
        setenv("FILES_OPEN_WITH_CONFIG", blocked.c_str(), 1);

        files::OpenWithDefaults defaults;
        defaults.load();
        require(!defaults.set(".pdf", "czpdf.desktop"), "write failure returns false");
        require(defaults.get(".pdf").empty(), "failed write does not update memory");

        files::OpenWithDefaults no_path("");
        require(!no_path.set(".pdf", "czpdf.desktop"), "empty config path cannot be written");
        files::OpenWithDefaults no_load(blocked.string());
        require(!no_load.set(".pdf", "czpdf.desktop"), "cannot create parent directory fails");
        files::OpenWithDefaults dir_target(f.root.string());
        require(!dir_target.set(".pdf", "czpdf.desktop"), "rename over a directory fails");

        if (::geteuid() != 0) {
            const fs::path unreadable = f.root / "unreadable.conf";
            writeFile(unreadable, ".txt=keep.desktop\n");
            fs::permissions(unreadable, fs::perms::none);
            files::OpenWithDefaults locked(unreadable.string());
            locked.load();
            require(!locked.has(".txt"), "unreadable config is ignored");
            require(!locked.set(".pdf", "czpdf.desktop"), "unreadable config is not overwritten");
            fs::permissions(unreadable, fs::perms::owner_all);
            require(readFile(unreadable) == ".txt=keep.desktop\n", "unreadable config data preserved");
        }
    }

    {
        Fixture f("limits");
        std::string content = ".ok=good.desktop\n.long=" + std::string(520, 'a') + "\n";
        for (int i = 0; i < 70; ++i) {
            char key[16] = {};
            std::snprintf(key, sizeof(key), ".e%02d", i);
            content += std::string(key) + "=app.desktop\n";
        }
        writeFile(f.config, content);
        files::OpenWithDefaults defaults(f.config.string());
        defaults.load();
        require(defaults.get(".ok") == "good.desktop", "valid line before overlong line kept");
        require(!defaults.has(".long"), "overlong line ignored");
        require(defaults.has(".e62"), "64th entry accepted");
        require(!defaults.has(".e63"), "entries beyond 64 ignored");
        require(!defaults.set(".new", "x.desktop"), "set rejects new entry above cap");
        require(defaults.set(".ok", "other.desktop"), "set still updates existing entry at cap");
    }

    {
        Fixture f("value-limits");
        files::OpenWithDefaults defaults(f.config.string());
        defaults.load();
        const std::string max_value(255, 'a');
        require(defaults.set(".pdf", max_value), "255-byte value accepted");
        require(defaults.get(".pdf") == max_value, "255-byte value stored");
        require(!defaults.set(".pdf", std::string(256, 'a')), "256-byte value rejected");
        require(defaults.get(".pdf") == max_value, "rejected overlong value keeps previous value");
        const std::string max_key = "." + std::string(127, 'k');
        require(defaults.set(max_key, "x.desktop"), "128-byte key accepted");
        require(!defaults.set("." + std::string(128, 'k'), "x.desktop"), "129-byte key rejected");
        require(!defaults.set(".lead", " lead.desktop"), "leading-space value rejected");
        require(!defaults.set(".trail", "trail.desktop "), "trailing-space value rejected");
        require(!defaults.has(".lead") && !defaults.has(".trail"), "rejected whitespace values not stored");
    }

    {
        Fixture f("too-large");
        std::string content = ".keep=good.desktop\n";
        content.append(70 * 1024, 'x');
        writeFile(f.config, content);
        files::OpenWithDefaults defaults(f.config.string());
        defaults.load();
        require(!defaults.has(".keep"), "oversized config file rejected");
        require(!defaults.set(".pdf", "czpdf.desktop"), "oversized config is not overwritten");
        require(!defaults.clear(".keep"), "clear refuses oversized config");
        require(readFile(f.config) == content, "oversized config file left intact");
    }

    {
        Fixture f("clear-failure");
        writeFile(f.config, ".pdf=old.desktop\n");
        fs::create_directories(f.config.string() + ".tmp");
        files::OpenWithDefaults defaults(f.config.string());
        defaults.load();
        require(defaults.get(".pdf") == "old.desktop", "existing default loaded before failed clear");
        require(!defaults.clear(".pdf"), "clear failure returns false");
        require(defaults.get(".pdf") == "old.desktop", "failed clear keeps existing default");
    }

    {
        Fixture f("path-resolution");
        unsetenv("FILES_OPEN_WITH_CONFIG");
        const std::string xdg = (f.root / "xdg").string();
        setenv("XDG_CONFIG_HOME", xdg.c_str(), 1);
        require(files::defaultOpenWithDefaultsPath() == xdg + "/cardputer-files/open-with.conf",
                "XDG_CONFIG_HOME used when override is unset");
        unsetenv("XDG_CONFIG_HOME");
        const std::string home = (f.root / "home").string();
        setenv("HOME", home.c_str(), 1);
        require(files::defaultOpenWithDefaultsPath() == home + "/.config/cardputer-files/open-with.conf",
                "HOME config path used when override and XDG are unset");
    }

    std::cout << "Open with defaults tests passed\n";
    return 0;
}
