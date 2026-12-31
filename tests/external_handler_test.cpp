#include "preview/external/external_handler.hpp"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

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

void writeFile(const fs::path& path, const std::string& content, bool executable = false)
{
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out << content;
    out.close();
    if (executable) {
        fs::permissions(path, fs::perms::owner_all | fs::perms::group_read | fs::perms::group_exec |
                                  fs::perms::others_read | fs::perms::others_exec);
    }
}

struct Fixture {
    fs::path root;
    fs::path apps;
    fs::path bin;

    explicit Fixture(const std::string& name)
    {
        const fs::path raw =
            fs::temp_directory_path() / ("files-external-handler-" + name + "-" + std::to_string(::getpid()));
        fs::remove_all(raw);
        fs::create_directories(raw / "applications");
        fs::create_directories(raw / "bin");
        root = fs::weakly_canonical(raw);
        apps = root / "applications";
        bin  = root / "bin";
        writeFile(bin / "tool", "#!/bin/sh\nexit 0\n", true);
        setenv("FILES_APPLICATIONS_DIR", apps.c_str(), 1);
    }

    ~Fixture()
    {
        fs::remove_all(root);
    }

    void writeDesktop(const std::string& name, const std::string& content)
    {
        writeFile(apps / name, content);
    }
};

std::string pdfDesktop(const std::string& exec = "bin/tool %f")
{
    return "[Desktop Entry]\nName=PDF Viewer\nExec=" + exec + "\nType=Application\nMimeType=application/pdf;\n";
}

bool finds(Fixture& fixture, const std::string& extension, files::ExternalHandler* out = nullptr)
{
    (void)fixture;
    files::ExternalHandler handler;
    const bool found = files::findExternalHandler(extension, handler);
    if (found && out) {
        *out = handler;
    }
    return found;
}

std::vector<std::string> makeArgv(const files::ExternalHandler& handler, const std::string& path)
{
    return files::buildExternalArgv(handler, path);
}

}  // namespace

int main()
{
    using Args = std::vector<std::string>;

    {
        Fixture f("basic");
        f.writeDesktop("viewer.desktop", pdfDesktop("bin/tool %f"));
        files::ExternalHandler handler;
        require(finds(f, "PDF", &handler), "pdf handler found");
        require(handler.name == "PDF Viewer", "handler name");
        require(handler.executable == (f.bin / "tool").string(), "relative Exec resolved against app root");
        require(handler.workDir == f.root.string(), "working directory is applications parent");
        require(handler.extensions == Args({".pdf"}), "extensions from MimeType");
        require(makeArgv(handler, "/tmp/a.pdf") == Args({handler.executable, "/tmp/a.pdf"}),
                "file path appended when Exec has no field code");
    }

    {
        Fixture f("embedded");
        f.writeDesktop("viewer.desktop", pdfDesktop("bin/tool --file=%f %%f"));
        files::ExternalHandler handler;
        require(finds(f, ".pdf", &handler), "embedded field code handler");
        require(makeArgv(handler, "/tmp/a.pdf") == Args({handler.executable, "--file=/tmp/a.pdf", "%f"}),
                "embedded field code and literal %%f expanded");
    }

    {
        Fixture f("defaults");
        f.writeDesktop("viewer.desktop", "[Desktop Entry]\nName=Viewer\nExec=bin/tool\nMimeType=application/pdf;\n");
        require(finds(f, ".pdf"), "missing Type accepted");
    }

    {
        Fixture f("xfiles");
        f.writeDesktop("viewer.desktop",
                       "[Desktop Entry]\nName=Text Tool\nExec=bin/tool\nX-Files-Extensions=.txt;\n");
        files::ExternalHandler handler;
        require(finds(f, ".TXT", &handler), "X-Files-Extensions is case-insensitive");
        require(handler.extensions == Args({".txt"}), "X-Files extension normalized");
    }

    {
        Fixture f("unsupported");
        f.writeDesktop("viewer.desktop",
                       "[Desktop Entry]\nName=Tool\nExec=bin/tool\nMimeType=application/x-unknown;\n");
        require(!finds(f, ".pdf"), "unmapped MimeType not claimed");
    }

    {
        Fixture f("sorting");
        f.writeDesktop("a_first.desktop", pdfDesktop());
        f.writeDesktop("z_second.desktop",
                       "[Desktop Entry]\nName=Second\nExec=bin/tool\nX-Files-Extensions=.pdf;\n");
        files::ExternalHandler handler;
        require(finds(f, ".pdf", &handler), "duplicate claim found");
        require(handler.name == "PDF Viewer", "first desktop filename wins");
    }

    {
        Fixture f("hidden-first");
        f.writeDesktop("a_first.desktop",
                       "[Desktop Entry]\nName=Hidden\nHidden=true\nExec=bin/tool\nMimeType=application/pdf;\n");
        f.writeDesktop("b_second.desktop",
                       "[Desktop Entry]\nName=Visible\nExec=bin/tool\nMimeType=application/pdf;\n");
        files::ExternalHandler handler;
        require(finds(f, ".pdf", &handler), "visible fallback found");
        require(handler.name == "Visible", "hidden entry skipped and next used");
    }

    {
        Fixture f("all-handlers");
        f.writeDesktop("a_first.desktop", pdfDesktop());
        f.writeDesktop("bad_hidden.desktop",
                       "[Desktop Entry]\nName=Hidden\nHidden=true\nExec=bin/tool\nMimeType=application/pdf;\n");
        f.writeDesktop("b_second.desktop",
                       "[Desktop Entry]\nName=Second\nExec=bin/tool\nX-Files-Extensions=.PDF;.pdf;\n");
        f.writeDesktop("c_other.desktop",
                       "[Desktop Entry]\nName=Other\nExec=bin/tool\nX-Files-Extensions=.txt;\n");

        const std::vector<files::ExternalHandler> all = files::findExternalHandlers("PDF");
        require(all.size() == 2, "findExternalHandlers returns all matching usable entries");
        require(all[0].name == "PDF Viewer" && all[1].name == "Second",
                "findExternalHandlers sorts by .desktop filename and skips unusable entries");
        require(fs::path(all[0].desktopFile).filename() == "a_first.desktop", "first desktop file recorded");
        require(fs::path(all[1].desktopFile).filename() == "b_second.desktop", "second desktop file recorded");
        require(files::findExternalHandlers("").empty(), "empty extension has no handlers");
        require(files::findExternalHandlers(".doc").empty(), "unclaimed extension has no handlers");
    }

    {
        Fixture f("trailing");
        f.writeDesktop("viewer.desktop", pdfDesktop());
        const std::string with_slash = f.apps.string() + "/";
        setenv("FILES_APPLICATIONS_DIR", with_slash.c_str(), 1);
        files::ExternalHandler handler;
        require(finds(f, ".pdf", &handler), "trailing slash applications dir works");
        require(handler.workDir == f.root.string(), "trailing slash stripped from app root");
    }

    {
        Fixture f("relative-env");
        f.writeDesktop("viewer.desktop", pdfDesktop());
        const fs::path cwd = fs::current_path();
        fs::current_path(f.root.parent_path());
        const std::string relative = f.root.filename().string() + "/applications";
        setenv("FILES_APPLICATIONS_DIR", relative.c_str(), 1);
        files::ExternalHandler handler;
        require(finds(f, ".pdf", &handler), "relative applications dir works");
        require(fs::path(handler.workDir).is_absolute() && handler.workDir == f.root.string(),
                "relative applications dir normalized to absolute app root");
        require(makeArgv(handler, "/tmp/a.pdf").front() == handler.executable,
                "relative Exec resolved to absolute path");
        fs::current_path(cwd);
    }

    {
        Fixture f("missing-dir");
        setenv("FILES_APPLICATIONS_DIR", (f.root / "missing").c_str(), 1);
        require(!finds(f, ".pdf"), "missing applications dir");
        require(!finds(f, ""), "empty extension not claimed");
        require(files::normalizeApplicationDir("").empty(), "empty applications dir normalizes to empty");
        require(files::normalizeApplicationDir(f.root.string() + "/") == f.root.string(),
                "trailing slash removed by normalization");
        require(files::normalizeApplicationDir((f.root / "missing").string() + "/") == (f.root / "missing").string(),
                "missing directory with trailing slash normalized");
        require(files::normalizeApplicationDir((f.root / "missing").string() + "/..") == f.root.string(),
                "dot-dot through a missing directory normalized");
        require(files::normalizeApplicationDir("/") == "/", "root directory preserved");
        const fs::path old_cwd = fs::current_path();
        fs::current_path(f.root.parent_path());
        require(files::normalizeApplicationDir("files-no-such-dir/applications/") ==
                    (f.root.parent_path() / "files-no-such-dir" / "applications").string(),
                "relative missing directory normalized to an absolute path");
        fs::current_path(old_cwd);
        unsetenv("FILES_APPLICATIONS_DIR");
        require(files::externalApplicationsDir() == "/usr/share/APPLaunch/applications",
                "default applications dir when env is unset");
        setenv("FILES_APPLICATIONS_DIR", f.apps.c_str(), 1);
    }

    {
        Fixture f("skips");
        f.writeDesktop("tool.desktop", pdfDesktop());
        const std::string base = "[Desktop Entry]\nName=Tool\nExec=bin/tool\nMimeType=application/pdf;\n";
        struct Case {
            const char* label;
            std::string content;
        };
        const std::vector<Case> cases = {
            {"Hidden=true", "[Desktop Entry]\nName=T\nHidden=true\nExec=bin/tool\nMimeType=application/pdf;\n"},
            {"Hidden=1", "[Desktop Entry]\nName=T\nHidden=1\nExec=bin/tool\nMimeType=application/pdf;\n"},
            {"Hidden true then false",
             "[Desktop Entry]\nName=T\nHidden=true\nHidden=false\nExec=bin/tool\nMimeType=application/pdf;\n"},
            {"NoDisplay=true", "[Desktop Entry]\nName=T\nNoDisplay=true\nExec=bin/tool\nMimeType=application/pdf;\n"},
            {"NoDisplay=1", "[Desktop Entry]\nName=T\nNoDisplay=1\nExec=bin/tool\nMimeType=application/pdf;\n"},
            {"Terminal=true", "[Desktop Entry]\nName=T\nTerminal=true\nExec=bin/tool\nMimeType=application/pdf;\n"},
            {"Type=Link", "[Desktop Entry]\nName=T\nType=Link\nExec=bin/tool\nMimeType=application/pdf;\n"},
            {"missing Exec", "[Desktop Entry]\nName=T\nType=Application\nMimeType=application/pdf;\n"},
            {"unterminated quote",
             "[Desktop Entry]\nName=T\nExec=\"bin/tool\nType=Application\nMimeType=application/pdf;\n"},
            {"missing executable",
             "[Desktop Entry]\nName=T\nExec=bin/missing\nType=Application\nMimeType=application/pdf;\n"},
        };
        for (const Case& c : cases) {
            f.writeDesktop("tool.desktop", c.content);
            require(!finds(f, ".pdf"), std::string("skips ") + c.label);
        }

        writeFile(f.bin / "not-executable", "#!/bin/sh\nexit 0\n", false);
        f.writeDesktop("tool.desktop",
                       "[Desktop Entry]\nName=T\nExec=bin/not-executable\nType=Application\nMimeType=application/pdf;\n");
        require(!finds(f, ".pdf"), "skips non-executable Exec");

        fs::create_directories(f.bin / "a-directory");
        f.writeDesktop("tool.desktop",
                       "[Desktop Entry]\nName=T\nExec=bin/a-directory\nType=Application\nMimeType=application/pdf;\n");
        require(!finds(f, ".pdf"), "skips directory Exec");

        std::string long_exec = "bin/tool";
        long_exec.append(520, ' ');
        long_exec += "x";
        f.writeDesktop("tool.desktop", pdfDesktop(long_exec));
        require(!finds(f, ".pdf"), "skips Exec longer than 512 bytes");

        std::string control_name = "[Desktop Entry]\nName=Bad";
        control_name.push_back('\x01');
        control_name += "Name\nExec=bin/tool\nMimeType=application/pdf;\n";
        f.writeDesktop("tool.desktop", control_name);
        require(!finds(f, ".pdf"), "skips control character in Name");

        std::string nul_exec = "[Desktop Entry]\nName=T\nExec=bin/tool";
        nul_exec.push_back('\0');
        nul_exec += "--evil\nMimeType=application/pdf;\n";
        f.writeDesktop("tool.desktop", nul_exec);
        require(!finds(f, ".pdf"), "skips NUL in Exec");

        std::string long_name = "[Desktop Entry]\nName=" + std::string(130, 'a') +
                                "\nExec=bin/tool\nMimeType=application/pdf;\n";
        f.writeDesktop("tool.desktop", long_name);
        require(!finds(f, ".pdf"), "skips Name longer than 128 bytes");

        f.writeDesktop("tool.desktop", base);
        require(finds(f, ".pdf"), "valid entry still available after skipped cases");
    }

    {
        const std::vector<std::string> env = files::buildExternalEnvironment(
            {"HOME=/home/pi", "FILES_OPENED_FROM=0", "PATH=/usr/bin", "FILES_OPENED_FROM=old"});
        int count = 0;
        bool has_home = false;
        bool has_path = false;
        for (const std::string& var : env) {
            if (var.rfind("FILES_OPENED_FROM=", 0) == 0) {
                ++count;
                require(var == "FILES_OPENED_FROM=1", "FILES_OPENED_FROM set to 1");
            }
            has_home = has_home || var == "HOME=/home/pi";
            has_path = has_path || var == "PATH=/usr/bin";
        }
        require(count == 1, "only one FILES_OPENED_FROM entry");
        require(has_home && has_path, "other environment entries preserved");
    }

    std::cout << "External handler tests passed\n";
    return 0;
}
