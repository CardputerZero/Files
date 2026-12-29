#include <lvgl.h>
#if LV_USE_SDL
#include LV_SDL_INCLUDE_PATH
#endif

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <utility>
#include <vector>
#include <unistd.h>

#define private public
#include "core/files_app.hpp"
#undef private

#include <core/hal/hal.hpp>

namespace fs = std::filesystem;
using namespace files;

namespace {

bool g_esc_down = false;

void require(bool condition, const std::string& message)
{
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(1);
    }
}

uint8_t g_buf[320 * 170 * 2];

uint32_t realMs();

uint32_t tickCb()
{
    return realMs();
}

void flushCb(lv_display_t* display, const lv_area_t*, uint8_t*)
{
    lv_display_flush_ready(display);
}

void initLvgl()
{
    lv_init();
    lv_tick_set_cb(tickCb);
    lv_display_t* display = lv_display_create(320, 170);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(display, g_buf, nullptr, sizeof(g_buf), LV_DISPLAY_RENDER_MODE_FULL);
    lv_display_set_flush_cb(display, flushCb);
    lv_display_set_default(display);
    smooth_ui_toolkit::ui_hal::on_get_tick([]() { return lv_tick_get(); });
    smooth_ui_toolkit::ui_hal::on_delay([](uint32_t ms) { usleep(ms * 1000); });
}

uint32_t realMs()
{
    using namespace std::chrono;
    static const auto start = steady_clock::now();
    return static_cast<uint32_t>(duration_cast<milliseconds>(steady_clock::now() - start).count());
}

void pump(FilesApp& app, int ms)
{
    const uint32_t end = realMs() + static_cast<uint32_t>(ms);
    while (realMs() < end) {
        if (!app.hostRenderingSuspended()) {
            lv_timer_handler();
        }
        app.tick(realMs());
        usleep(2000);
    }
}

bool waitUntil(FilesApp& app, const std::function<bool()>& predicate, int timeoutMs = 3000)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (!predicate()) {
        if (std::chrono::steady_clock::now() >= deadline) {
            return false;
        }
        pump(app, 5);
    }
    return true;
}

void key(FilesApp& app, uint32_t lv_key, const char* utf8, bool pressed)
{
    app.onLvglKeyState(lv_key, utf8, pressed);
}

void tap(FilesApp& app, uint32_t lv_key, const char* utf8 = "")
{
    key(app, lv_key, utf8, true);
    pump(app, 10);
    key(app, lv_key, utf8, false);
    pump(app, 10);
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

const char* kHandler =
    "#!/bin/sh\n"
    "{\n"
    "  echo \"argc=$#\"\n"
    "  for a in \"$@\"; do echo \"arg=$a\"; done\n"
    "  echo \"cwd=$(pwd)\"\n"
    "  echo \"fof=${FILES_OPENED_FROM-unset}\"\n"
    "  echo \"pid=$$\"\n"
    "} > \"$TEST_LOG.tmp\"\n"
    "mv \"$TEST_LOG.tmp\" \"$TEST_LOG\"\n"
    "if [ \"${TEST_SLEEP:-0}\" = \"30\" ]; then exec sleep 30; fi\n"
    "sleep \"${TEST_SLEEP:-0.15}\"\n"
    "exit 0\n";

struct Fixture {
    fs::path root;
    fs::path apps;
    fs::path bin;
    fs::path files;
    fs::path log;

    Fixture(const std::string& name)
    {
        const fs::path raw =
            fs::temp_directory_path() / ("files-app-input-" + name + "-" + std::to_string(::getpid()));
        fs::remove_all(raw);
        fs::create_directories(raw / "applications");
        fs::create_directories(raw / "bin");
        fs::create_directories(raw / "files");
        root  = fs::weakly_canonical(raw);
        apps  = root / "applications";
        bin   = root / "bin";
        files = root / "files";
        log   = root / "handler.log";
        writeFile(bin / "handler", kHandler, true);
        setenv("FILES_APPLICATIONS_DIR", apps.c_str(), 1);
        setenv("TEST_LOG", log.c_str(), 1);
        setenv("TEST_SLEEP", "0.15", 1);
    }

    ~Fixture()
    {
        fs::remove_all(root);
    }

    void writeDesktop(const std::string& name, const std::string& content)
    {
        writeFile(apps / name, content);
    }

    void writeTestFile(const std::string& relative, const std::string& content = "content")
    {
        writeFile(files / relative, content);
    }
};

std::string testDesktop(const std::string& extension)
{
    return "[Desktop Entry]\nName=Test Handler\nExec=bin/handler %f\nTerminal=false\nType=Application\n"
           "X-Files-Extensions=" +
           extension + ";\n";
}

void runCapture(Fixture& fixture)
{
    fixture.writeDesktop("pr6.desktop", testDesktop(".pr6test"));
    fixture.writeTestFile("doc.pr6test");
    setenv("TEST_SLEEP", "0.35", 1);

    FilesApp app(FilesConfig{fixture.files.string()});
    app.start();
    pump(app, 80);
    require(app._router.page() == PageId::Browser, "starts on browser");
    require(app._browser_vm.entries().get().size() == 1, "one test file listed");
    const int index = app._browser_vm.selectedIndex().get();
    const std::string dir = app._browser_vm.currentDirectory().get();

    key(app, LV_KEY_ENTER, "", true);
    pump(app, 10);
    key(app, LV_KEY_ENTER, "", false);
    pump(app, 20);
    require(app._router.page() == PageId::Preview, "external preview opened");
    require(app._current_vm != nullptr && app._current_vm->capturesInput(), "capturesInput true while app runs");
    require(app.hostRenderingSuspended(), "rendering suspended while app runs");
    require(waitUntil(app, [&]() { return fs::exists(fixture.log); }), "handler started");
    const std::string log = readFile(fixture.log);
    require(log.find("fof=1") != std::string::npos, "FILES_OPENED_FROM=1");
    require(log.find("cwd=" + fixture.root.string()) != std::string::npos, "handler working directory");
    require(log.find("arg=" + (fixture.files / "doc.pr6test").string()) != std::string::npos,
            "handler receives the file path");

    key(app, files_key::Help, "", true);
    key(app, files_key::Help, "", false);
    pump(app, 10);
    require(!app._help_active && app._help_page == nullptr, "Help key ignored immediately while captured");
    key(app, LV_KEY_DOWN, "", true);
    key(app, LV_KEY_DOWN, "", false);
    key(app, LV_KEY_NEXT, "", true);
    key(app, LV_KEY_NEXT, "", false);
    key(app, LV_KEY_ESC, "", true);
    pump(app, 60);
    key(app, LV_KEY_ESC, "", false);
    pump(app, 20);
    require(!app._help_active, "Help key ignored while captured");
    require(app._router.page() == PageId::Preview, "still on preview while captured");
    require(app._browser_vm.selectedIndex().get() == index, "navigation keys ignored while captured");
    require(!app._esc_pressed && !app._esc_exit_armed, "Esc state cleared while captured");
    require(!app.quitRequested(), "Esc held while captured does not quit");

    require(waitUntil(app, [&]() { return app._router.page() == PageId::Browser; }), "returns to browser after exit");
    require(app._browser_vm.selectedIndex().get() == index, "selection preserved after return");
    require(app._browser_vm.currentDirectory().get() == dir, "directory preserved after return");
    require(app._model.preview().page().get() == nullptr, "preview page released");
}

void runXFiles(Fixture& fixture)
{
    fixture.writeDesktop("text.desktop", testDesktop(".txt"));
    fixture.writeTestFile("note.txt", "hello");
    setenv("TEST_SLEEP", "0.1", 1);

    FilesApp app(FilesConfig{fixture.files.string()});
    app.start();
    pump(app, 80);
    tap(app, LV_KEY_ENTER);
    const bool launched = waitUntil(app, [&]() { return fs::exists(fixture.log); }, 1500);
    require(launched, "X-Files-Extensions claims .txt over built-in text preview");
    require(app._router.page() == PageId::Preview && app._current_vm && app._current_vm->capturesInput(),
            "external preview active for overridden text");
    require(waitUntil(app, [&]() { return app._router.page() == PageId::Browser; }), "returns after exit");
}

void runEscCross(Fixture& fixture)
{
    fixture.writeDesktop("pr6.desktop", testDesktop(".pr6test"));
    fixture.writeTestFile("sub/doc.pr6test");
    setenv("TEST_SLEEP", "0.1", 1);

    FilesApp app(FilesConfig{fixture.files.string()});
    app.start();
    pump(app, 80);
    require(app._browser_vm.entries().get().size() == 1, "sub directory listed");
    tap(app, LV_KEY_ENTER);
    pump(app, 40);
    const std::string subdir = app._browser_vm.currentDirectory().get();
    require(subdir == (fixture.files / "sub").string(), "entered subdirectory");

    g_esc_down = true;
    key(app, LV_KEY_ESC, "", true);
    pump(app, 20);
    require(app._esc_pressed, "Esc held down");
    key(app, LV_KEY_ENTER, "", true);
    pump(app, 10);
    key(app, LV_KEY_ENTER, "", false);
    pump(app, 10);
    require(app._router.page() == PageId::Preview, "opened preview while Esc held");
    require(waitUntil(app, [&]() { return app._router.page() == PageId::Browser; }), "returned to browser");
    g_esc_down = false;
    key(app, LV_KEY_ESC, "", false);
    pump(app, 40);
    require(app._browser_vm.currentDirectory().get() == subdir, "releasing Esc after return stays in subdirectory");
    require(app._browser_vm.selectedIndex().get() == 0, "selection preserved after Esc release");
}

void runSdlQueue(Fixture& fixture)
{
    fixture.writeDesktop("pr6.desktop", testDesktop(".pr6test"));
    fixture.writeTestFile("doc.pr6test");
    setenv("TEST_SLEEP", "0.3", 1);

    FilesApp app(FilesConfig{fixture.files.string()});
    app.start();
    pump(app, 80);
    const int index = app._browser_vm.selectedIndex().get();

    SDL_Event seed{};
    seed.type                     = SDL_KEYDOWN;
    seed.key.keysym.sym           = SDLK_TAB;
    seed.key.keysym.scancode      = SDL_SCANCODE_TAB;
    seed.key.state                = SDL_PRESSED;
    require(SDL_PushEvent(&seed) == 1, "pre-capture page key queued");
    require(app._sdl_page_keys.size() == 1, "pre-capture page key marker recorded");

    key(app, LV_KEY_ENTER, "", true);
    pump(app, 10);
    key(app, LV_KEY_ENTER, "", false);
    pump(app, 20);
    require(app._router.page() == PageId::Preview && app._current_vm && app._current_vm->capturesInput(),
            "preview active before SDL key injection");

    app.tick(realMs());
    require(app._sdl_page_keys.empty(), "pre-capture page key markers cleared when capture starts");
    SDL_Event peeked[8]{};
    require(SDL_PeepEvents(peeked, 8, SDL_PEEKEVENT, SDL_KEYDOWN, SDL_TEXTINPUT) == 0,
            "pre-capture SDL key event discarded");

    SDL_Event events[4]{};
    events[0].type              = SDL_KEYDOWN;
    events[0].key.keysym.sym    = SDLK_DOWN;
    events[0].key.keysym.scancode = SDL_SCANCODE_DOWN;
    events[0].key.state         = SDL_PRESSED;
    events[1]                   = events[0];
    events[1].type              = SDL_KEYUP;
    events[1].key.state         = SDL_RELEASED;
    events[2]                   = events[0];
    events[2].key.keysym.sym    = SDLK_TAB;
    events[2].key.keysym.scancode = SDL_SCANCODE_TAB;
    events[3]                   = events[2];
    events[3].type              = SDL_KEYUP;
    events[3].key.state         = SDL_RELEASED;
    for (const SDL_Event& event : events) {
        require(SDL_PushEvent(const_cast<SDL_Event*>(&event)) == 1, "SDL key event queued");
    }
    SDL_Event mouse_motion{};
    mouse_motion.type = SDL_MOUSEMOTION;
    mouse_motion.motion.x = 10;
    mouse_motion.motion.y = 10;
    SDL_Event mouse_button{};
    mouse_button.type = SDL_MOUSEBUTTONDOWN;
    mouse_button.button.button = SDL_BUTTON_LEFT;
    require(SDL_PushEvent(&mouse_motion) == 1, "mouse motion queued");
    require(SDL_PushEvent(&mouse_button) == 1, "mouse button queued");
    SDL_Event window_event{};
    window_event.type              = SDL_WINDOWEVENT;
    window_event.window.event      = SDL_WINDOWEVENT_FOCUS_GAINED;
    window_event.window.windowID   = 1;
    SDL_Event quit_event{};
    quit_event.type = SDL_QUIT;
    require(SDL_PushEvent(&window_event) == 1, "window event queued");
    require(SDL_PushEvent(&quit_event) == 1, "quit event queued");
    require(app._sdl_page_keys.empty(), "page keys not recorded while captured");
    require(SDL_PeepEvents(peeked, 8, SDL_PEEKEVENT, SDL_KEYDOWN, SDL_TEXTINPUT) > 0,
            "queued key events visible before tick");
    require(SDL_PeepEvents(peeked, 8, SDL_PEEKEVENT, SDL_MOUSEMOTION, SDL_MOUSEWHEEL) > 0,
            "queued mouse events visible before tick");

    app.tick(realMs());
    require(SDL_PeepEvents(peeked, 8, SDL_PEEKEVENT, SDL_KEYDOWN, SDL_TEXTINPUT) == 0,
            "key events queued while captured are discarded");
    require(SDL_PeepEvents(peeked, 8, SDL_PEEKEVENT, SDL_MOUSEMOTION, SDL_MOUSEWHEEL) == 0,
            "mouse events queued while captured are discarded");
    require(SDL_PeepEvents(peeked, 8, SDL_PEEKEVENT, SDL_WINDOWEVENT, SDL_WINDOWEVENT) == 1,
            "window event is preserved while captured");
    require(SDL_PeepEvents(peeked, 8, SDL_PEEKEVENT, SDL_QUIT, SDL_QUIT) == 1,
            "quit event is preserved while captured");
    SDL_Event drained[8]{};
    SDL_PeepEvents(drained, 8, SDL_GETEVENT, SDL_WINDOWEVENT, SDL_WINDOWEVENT);
    SDL_PeepEvents(drained, 8, SDL_GETEVENT, SDL_QUIT, SDL_QUIT);
    require(app._sdl_page_keys.empty(), "page-key queue cleared while captured");

    require(waitUntil(app, [&]() { return app._router.page() == PageId::Browser; }), "returns after child exits");
    require(app._browser_vm.selectedIndex().get() == index, "stale SDL events did not move selection");
}

bool screenLabelContains(lv_obj_t* root, const std::string& needle)
{
    if (!root) {
        return false;
    }
    if (lv_obj_check_type(root, &lv_label_class)) {
        const char* text = lv_label_get_text(root);
        if (text && std::string(text).find(needle) != std::string::npos) {
            return true;
        }
    }
    const uint32_t count = lv_obj_get_child_count(root);
    for (uint32_t i = 0; i < count; ++i) {
        if (screenLabelContains(lv_obj_get_child(root, static_cast<int32_t>(i)), needle)) {
            return true;
        }
    }
    return false;
}

void runInfo(Fixture& fixture)
{
    fixture.writeTestFile("doc.pdf", std::string("%PDF-1.4\n\0\1\2", 13));
    FilesApp app(FilesConfig{fixture.files.string()});
    app.start();
    pump(app, 80);
    const int index = app._browser_vm.selectedIndex().get();
    tap(app, LV_KEY_ENTER);
    pump(app, 50);
    require(app._router.page() == PageId::Preview, "unclaimed pdf opens a preview");
    PreviewPage* page = app._model.preview().page().get();
    require(page != nullptr && page->title() == "doc.pdf", "unclaimed pdf falls back to the built-in Info page");
    require(screenLabelContains(lv_screen_active(), "Kind:"), "Info metadata is displayed for the unclaimed pdf");
    require(!page->capturesInput() && !page->suspendsHostRendering(), "built-in Info page does not capture input");
    require(app._browser_vm.status().get() != "No preview available", "no preview error for unclaimed pdf");
    tap(app, LV_KEY_ESC);
    pump(app, 40);
    require(app._router.page() == PageId::Browser, "Esc returns from Info preview");
    require(app._browser_vm.selectedIndex().get() == index, "selection preserved after Info preview");
}

void runLongEsc(Fixture& fixture)
{
    (void)fixture;
    FilesApp app(FilesConfig{"/"});
    app.start();
    pump(app, 80);
    require(app._router.page() == PageId::Browser, "root browser opened");
    require(!app._browser_vm.canGoBack(), "root directory cannot go back");
    g_esc_down = true;
    key(app, LV_KEY_ESC, "", true);
    require(app._esc_exit_armed, "Esc long press armed on root browser");
    pump(app, 550);
    require(!app.quitRequested(), "Esc held under 700ms does not quit");
    pump(app, 200);
    require(app.quitRequested(), "Esc held 700ms quits Files");
    g_esc_down = false;
    key(app, LV_KEY_ESC, "", false);
}

}  // namespace

#if LV_USE_SDL
extern "C" const Uint8* __wrap_SDL_GetKeyboardState(int* numkeys)
{
    static Uint8 state[512] = {};
    if (numkeys) {
        *numkeys = 512;
    }
    state[SDL_SCANCODE_ESCAPE] = g_esc_down ? 1 : 0;
    return state;
}
#endif

int main(int argc, char** argv)
{
    require(argc >= 2, "usage: files_app_input_tests <capture|xfiles|esccross|sdlqueue|info|longesc>");
    const std::string mode = argv[1];
    initLvgl();
#if LV_USE_SDL
    require(SDL_InitSubSystem(SDL_INIT_EVENTS) == 0, "SDL event subsystem initializes");
#endif

    Fixture fixture(mode);
    if (mode == "capture") {
        runCapture(fixture);
    } else if (mode == "xfiles") {
        runXFiles(fixture);
    } else if (mode == "esccross") {
        runEscCross(fixture);
    } else if (mode == "sdlqueue") {
        runSdlQueue(fixture);
    } else if (mode == "info") {
        runInfo(fixture);
    } else if (mode == "longesc") {
        runLongEsc(fixture);
    } else {
        require(false, "unknown mode " + mode);
    }

#if LV_USE_SDL
    SDL_QuitSubSystem(SDL_INIT_EVENTS);
#endif
    std::cout << "Files app input tests passed: " << mode << '\n';
    return 0;
}
