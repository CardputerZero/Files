#include "preview/preview_support.hpp"

#include "preview/audio/audio_preview.hpp"
#include "preview/external/external_handler.hpp"
#include "preview/external/external_preview.hpp"
#include "preview/image/image_preview.hpp"
#include "preview/info/info_preview.hpp"
#include "preview/text/text_preview.hpp"
#include "preview/video/video_preview.hpp"
#include <lvgl.h>

#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <functional>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#if defined(__unix__) || defined(__APPLE__)
#include <signal.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace files {

namespace {

class StubPage : public PreviewPage {
public:
    explicit StubPage(std::string title) : _title(std::move(title))
    {
    }
    const std::string& title() const override
    {
        return _title;
    }
    void attach(lv_obj_t*) override
    {
    }
    void detach() override
    {
    }
    void onKey(uint32_t, FilesRouter&) override
    {
    }

private:
    std::string _title;
};

class StubSupport : public PreviewSupport {
public:
    StubSupport(const char* id, bool claim_all, std::string title)
        : _id(id), _claim_all(claim_all), _title(std::move(title))
    {
    }
    const char* id() const override
    {
        return _id;
    }
    bool supports(const FileEntry& file) const override
    {
        return _claim_all || file.extension == ".txt" || file.extension == ".prq";
    }
    std::unique_ptr<PreviewPage> open(const FileEntry&) const override
    {
        return std::make_unique<StubPage>(_title);
    }

private:
    const char* _id;
    bool _claim_all;
    std::string _title;
};

}  // namespace

std::unique_ptr<PreviewSupport> createVideoPreviewSupport()
{
    return std::make_unique<StubSupport>("stub", false, "stub");
}
std::unique_ptr<PreviewSupport> createImagePreviewSupport()
{
    return std::make_unique<StubSupport>("stub", false, "stub");
}
std::unique_ptr<PreviewSupport> createAudioPreviewSupport()
{
    return std::make_unique<StubSupport>("stub", false, "stub");
}
std::unique_ptr<PreviewSupport> createTextPreviewSupport()
{
    return std::make_unique<StubSupport>("stub", false, "stub");
}
std::unique_ptr<PreviewSupport> createInfoPreviewSupport()
{
    return std::make_unique<StubSupport>("info", true, "info");
}

}  // namespace files

namespace {

using namespace files;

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

std::string readFile(const fs::path& path)
{
    std::ifstream in(path);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

bool waitUntil(const std::function<bool()>& predicate, int timeoutMs = 3000)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (!predicate()) {
        if (std::chrono::steady_clock::now() >= deadline) {
            return false;
        }
        ::usleep(5000);
    }
    return true;
}

uint8_t g_fb[320 * 170 * 2];

void flushCb(lv_display_t* display, const lv_area_t*, uint8_t*)
{
    lv_display_flush_ready(display);
}

void initLvgl()
{
    lv_init();
    lv_display_t* display = lv_display_create(320, 170);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(display, g_fb, nullptr, sizeof(g_fb), LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(display, flushCb);
    lv_display_set_default(display);
}

const char* kScript =
    "#!/bin/sh\n"
    "{\n"
    "  echo \"pid=$$\"\n"
    "  echo \"cwd=$(pwd)\"\n"
    "  echo \"fof=${FILES_OPENED_FROM-unset}\"\n"
    "  echo \"fof_count=$(env | grep -c '^FILES_OPENED_FROM=')\"\n"
    "  echo \"argc=$#\"\n"
    "  for a in \"$@\"; do echo \"arg=$a\"; done\n"
    "} > \"$TEST_LOG.tmp\"\n"
    "mv \"$TEST_LOG.tmp\" \"$TEST_LOG\"\n"
    "if [ \"${TEST_SLEEP:-0}\" = \"30\" ]; then exec sleep 30; fi\n"
    "sleep \"${TEST_SLEEP:-0}\"\n"
    "exit \"${TEST_EXIT:-0}\"\n";

struct Fixture {
    fs::path root;
    fs::path apps;
    fs::path bin;
    fs::path log;

    explicit Fixture(const std::string& name)
    {
        const fs::path raw =
            fs::temp_directory_path() / ("files-external-preview-" + name + "-" + std::to_string(::getpid()));
        fs::remove_all(raw);
        fs::create_directories(raw / "applications");
        fs::create_directories(raw / "bin");
        root = fs::weakly_canonical(raw);
        apps = root / "applications";
        bin  = root / "bin";
        log  = root / "handler.log";
        writeFile(bin / "handler", kScript, true);
        setenv("FILES_APPLICATIONS_DIR", apps.c_str(), 1);
        setenv("TEST_LOG", log.c_str(), 1);
        setenv("TEST_SLEEP", "0.2", 1);
        setenv("TEST_EXIT", "0", 1);
        setenv("FILES_OPENED_FROM", "old", 1);
    }

    ~Fixture()
    {
        setenv("FILES_OPENED_FROM", "old", 1);
        fs::remove_all(root);
    }

    void writeDesktop(const std::string& name, const std::string& content)
    {
        writeFile(apps / name, content);
    }

    FileEntry makeFile(const std::string& relative, const std::string& extension)
    {
        const fs::path path = root / relative;
        writeFile(path, "content");
        FileEntry file;
        file.path      = path.string();
        file.name      = path.filename().string();
        file.extension = extension;
        return file;
    }
};

}  // namespace

int main()
{
#if !defined(__unix__) && !defined(__APPLE__)
    std::cout << "External preview tests skipped on this platform\n";
    return 0;
#else
    initLvgl();

    auto support = createExternalPreviewSupport();
    require(support != nullptr && std::string(support->id()) == "external", "external support id");

    {
        Fixture f("lifecycle");
        f.writeDesktop("viewer.desktop",
                       "[Desktop Entry]\nName=PDF Viewer\nExec=bin/handler --file=%f\nType=Application\n"
                       "MimeType=application/pdf;\n");
        const FileEntry file = f.makeFile("doc.pdf", ".pdf");
        require(support->supports(file), "handler supplied by desktop entry");
        auto page = support->open(file);
        require(page != nullptr, "external page created");
        require(page->title() == "doc.pdf", "page title is the file name");
        require(!page->capturesInput() && !page->suspendsHostRendering() && !page->shouldClose(),
                "page idle before attach");

        page->attach(nullptr);
        require(page->capturesInput(), "capturesInput true while app runs");
        require(page->suspendsHostRendering(), "suspendsHostRendering true while app runs");
        require(!page->shouldClose(), "shouldClose false while app runs");
        require(waitUntil([&]() { return fs::exists(f.log); }), "handler started");
        const std::string log = readFile(f.log);
        require(log.find("cwd=" + f.root.string()) != std::string::npos, "handler working directory");
        require(log.find("fof=1") != std::string::npos, "FILES_OPENED_FROM=1 in child");
        require(log.find("fof_count=1") != std::string::npos, "single FILES_OPENED_FROM entry");
        require(log.find("argc=1") != std::string::npos, "handler argument count");
        require(log.find("arg=--file=" + file.path) != std::string::npos, "embedded field code expanded");
        require(std::string(std::getenv("FILES_OPENED_FROM")) == "old", "parent environment unchanged");

        require(waitUntil([&]() {
                    page->tick(0);
                    return page->shouldClose();
                }),
                "page closes after handler exits");
        require(!page->capturesInput() && !page->suspendsHostRendering(), "state cleared after exit");
        page->detach();
        page->detach();
    }

    {
        Fixture f("detach");
        f.writeDesktop("viewer.desktop",
                       "[Desktop Entry]\nName=Viewer\nExec=bin/handler %f\nType=Application\n"
                       "MimeType=application/pdf;\n");
        setenv("TEST_SLEEP", "30", 1);
        const FileEntry file = f.makeFile("doc.pdf", ".pdf");
        auto page = support->open(file);
        require(page != nullptr, "detach page created");
        page->attach(nullptr);
        require(waitUntil([&]() { return fs::exists(f.log); }), "long handler started");
        const std::string log = readFile(f.log);
        const size_t pid_pos = log.find("pid=");
        const pid_t pid = pid_pos == std::string::npos ? -1 : std::atoi(log.c_str() + pid_pos + 4);
        require(pid > 0, "handler pid logged");
        const auto start = std::chrono::steady_clock::now();
        page->detach();
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                                 std::chrono::steady_clock::now() - start)
                                 .count();
        require(elapsed < 2000, "detach does not block long");
        require(::kill(pid, 0) != 0 && errno == ESRCH, "running child stopped on detach");
        require(page->shouldClose(), "detach finishes page");
    }

    {
        Fixture f("exec-fail");
        writeFile(f.bin / "bad-interpreter", "#!/nonexistent/interpreter\n", true);
        f.writeDesktop("bad.desktop",
                       "[Desktop Entry]\nName=Broken\nExec=bin/bad-interpreter %f\nType=Application\n"
                       "MimeType=application/pdf;\n");
        const FileEntry file = f.makeFile("doc.pdf", ".pdf");
        auto page = support->open(file);
        require(page != nullptr, "bad interpreter page created");
        page->attach(nullptr);
        require(waitUntil([&]() {
                    page->tick(0);
                    return page->shouldClose();
                }),
                "page closes after exec failure");
        require(!page->capturesInput() && !page->suspendsHostRendering(), "state cleared after exec failure");
    }

    {
        Fixture f("builtin-and-choice");
        f.writeDesktop("a_first.desktop",
                       "[Desktop Entry]\nName=First\nExec=bin/handler %f\nType=Application\n"
                       "X-Files-Extensions=.prq;\n");
        f.writeDesktop("b_second.desktop",
                       "[Desktop Entry]\nName=Second\nExec=bin/second %f\nType=Application\n"
                       "X-Files-Extensions=.prq;\n");
        writeFile(f.bin / "second",
                  "#!/bin/sh\n"
                  "echo which=second > \"$TEST_LOG.tmp\"\n"
                  "mv \"$TEST_LOG.tmp\" \"$TEST_LOG\"\n"
                  "sleep 0.05\n"
                  "exit 0\n",
                  true);
        const FileEntry file = f.makeFile("doc.prq", ".prq");

        PreviewRegistry registry;
        auto builtin = registry.openBuiltin(file);
        require(builtin != nullptr && builtin->title() == "stub", "openBuiltin skips external support");
        require(!builtin->capturesInput(), "openBuiltin does not capture input");
        auto normal = registry.open(file);
        require(normal != nullptr && normal->title() == "doc.prq", "open still prefers external support");

        const std::vector<ExternalHandler> handlers = findExternalHandlers(".prq");
        require(handlers.size() == 2 && handlers[0].name == "First" && handlers[1].name == "Second",
                "findExternalHandlers lists all usable entries in order");
        FileEntry directory;
        directory.path      = f.root.string();
        directory.extension = ".prq";
        directory.directory = true;
        require(registry.openBuiltin(directory) == nullptr, "openBuiltin refuses a directory entry");
        require(createExternalPreviewPage(directory, handlers[1]) == nullptr,
                "chosen handler factory refuses a directory entry");
        auto chosen = createExternalPreviewPage(file, handlers[1]);
        require(chosen != nullptr, "chosen handler page created");
        chosen->attach(nullptr);
        require(waitUntil([&]() { return fs::exists(f.log); }), "chosen handler started");
        require(readFile(f.log).find("which=second") != std::string::npos,
                "chosen handler runs instead of the first sorted handler");
        require(waitUntil([&]() {
                    chosen->tick(0);
                    return chosen->shouldClose();
                }),
                "chosen handler page closes after exit");
    }

    {
        Fixture f("registry");
        f.writeDesktop("handler.desktop",
                       "[Desktop Entry]\nName=Handler\nExec=bin/handler %f\nType=Application\n"
                       "X-Files-Extensions=.prq;\n");
        const FileEntry claimed = f.makeFile("note.prq", ".prq");
        const FileEntry plain_text = f.makeFile("other.txt", ".txt");
        const FileEntry plain_pdf = f.makeFile("plain.pdf", ".pdf");

        PreviewRegistry registry;
        auto page = registry.open(claimed);
        require(page != nullptr, "registry returns page for claimed file");
        require(page->title() == "note.prq", "external support is registered before built-in previews");

        auto stub_page = registry.open(plain_text);
        require(stub_page != nullptr && stub_page->title() == "stub", "built-in fallback page still used");
        auto info_page = registry.open(plain_pdf);
        require(info_page != nullptr && info_page->title() == "info", "unclaimed pdf falls back to Info");
        auto direct_info = registry.openWithSupport(claimed, "info");
        require(direct_info != nullptr && direct_info->title() == "info", "openWithSupport info bypasses external");

        std::error_code error;
        fs::remove(f.apps / "handler.desktop", error);
        auto fallback = registry.open(claimed);
        require(fallback != nullptr && fallback->title() == "stub", "built-in preview after handler removed");
    }

    std::cout << "External preview tests passed\n";
    return 0;
#endif
}
