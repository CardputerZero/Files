#include <lvgl.h>
#if LV_USE_SDL
#include LV_SDL_INCLUDE_PATH
#endif

#include <algorithm>
#include <chrono>
#include <csignal>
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

#include "assets/assets.h"
#include "assets/font_assets.hpp"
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
    fs::path config;

    Fixture(const std::string& name)
    {
        const fs::path raw =
            fs::temp_directory_path() / ("files-app-input-" + name + "-" + std::to_string(::getpid()));
        fs::remove_all(raw);
        fs::create_directories(raw / "applications");
        fs::create_directories(raw / "bin");
        fs::create_directories(raw / "files");
        root   = fs::weakly_canonical(raw);
        apps   = root / "applications";
        bin    = root / "bin";
        files  = root / "files";
        log    = root / "handler.log";
        config = root / "open-with.conf";
        writeFile(bin / "handler", kHandler, true);
        setenv("FILES_APPLICATIONS_DIR", apps.c_str(), 1);
        setenv("FILES_OPEN_WITH_CONFIG", config.c_str(), 1);
        setenv("TEST_LOG", log.c_str(), 1);
        setenv("TEST_SLEEP", "0.15", 1);
    }

    ~Fixture()
    {
        unsetenv("FILES_OPEN_WITH_CONFIG");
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

    void writeDefault(const std::string& extension, const std::string& value)
    {
        writeFile(config, extension + "=" + value + "\n");
    }
};

std::string testDesktop(const std::string& extension)
{
    return "[Desktop Entry]\nName=Test Handler\nExec=bin/handler %f\nTerminal=false\nType=Application\n"
           "X-Files-Extensions=" +
           extension + ";\n";
}

std::string taggedDesktop(const std::string& name, const std::string& tag, const std::string& extension)
{
    return "[Desktop Entry]\nName=" + name + "\nExec=bin/handler --app=" + tag +
           " %f\nTerminal=false\nType=Application\nX-Files-Extensions=" + extension + ";\n";
}

void runCapture(Fixture& fixture)
{
    fixture.writeDesktop("pr6.desktop", testDesktop(".pr6test"));
    fixture.writeDefault(".pr6test", "pr6.desktop");
    fixture.writeTestFile("doc.pr6test");
    setenv("TEST_SLEEP", "0.35", 1);

    FilesApp app(FilesConfig{fixture.files.string(), true});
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
    fixture.writeDefault(".txt", "text.desktop");
    fixture.writeTestFile("note.txt", "hello");
    setenv("TEST_SLEEP", "0.1", 1);

    FilesApp app(FilesConfig{fixture.files.string(), true});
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
    fixture.writeDefault(".pr6test", "pr6.desktop");
    fixture.writeTestFile("sub/doc.pr6test");
    setenv("TEST_SLEEP", "0.1", 1);

    FilesApp app(FilesConfig{fixture.files.string(), true});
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
    fixture.writeDefault(".pr6test", "pr6.desktop");
    fixture.writeTestFile("doc.pr6test");
    setenv("TEST_SLEEP", "0.3", 1);

    FilesApp app(FilesConfig{fixture.files.string(), true});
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

lv_obj_t* findLabelContaining(lv_obj_t* root, const std::string& needle)
{
    if (!root) {
        return nullptr;
    }
    if (lv_obj_check_type(root, &lv_label_class)) {
        const char* text = lv_label_get_text(root);
        if (text && std::string(text).find(needle) != std::string::npos) {
            return root;
        }
    }
    const uint32_t count = lv_obj_get_child_count(root);
    for (uint32_t i = 0; i < count; ++i) {
        if (lv_obj_t* found = findLabelContaining(lv_obj_get_child(root, static_cast<int32_t>(i)), needle)) {
            return found;
        }
    }
    return nullptr;
}

bool screenLabelContains(lv_obj_t* root, const std::string& needle)
{
    return findLabelContaining(root, needle) != nullptr;
}

bool labelVisibleInsideScreen(const std::string& needle)
{
    lv_obj_t* label = findLabelContaining(lv_screen_active(), needle);
    if (!label) {
        return false;
    }
    lv_area_t area{};
    lv_obj_get_coords(label, &area);
    return area.x1 >= 0 && area.x2 < 320 && area.y1 >= 0 && area.y2 < 170;
}

lv_obj_t* findImageSource(lv_obj_t* root, const void* src)
{
    if (!root) {
        return nullptr;
    }
    if (lv_obj_check_type(root, &lv_image_class) && lv_image_get_src(root) == src) {
        return root;
    }
    const uint32_t count = lv_obj_get_child_count(root);
    for (uint32_t i = 0; i < count; ++i) {
        if (lv_obj_t* found = findImageSource(lv_obj_get_child(root, static_cast<int32_t>(i)), src)) {
            return found;
        }
    }
    return nullptr;
}

internal::RemovableVolume fakeVolume(const fs::path& target, uint64_t id = 424242)
{
    internal::RemovableVolume volume;
    volume.mount.id           = id;
    volume.mount.deviceNumber = "8:1";
    volume.mount.root         = "/";
    volume.mount.target       = target.string();
    volume.mount.source       = "/dev/sda1";
    volume.disk               = "/dev/sda";
    volume.name               = "USB";
    return volume;
}

void selectEntryByName(FileBrowserModel& browser, const std::string& name)
{
    for (size_t i = 0; i < browser.entries().get().size(); ++i) {
        const FileEntry* entry = browser.selectedEntry();
        if (entry && entry->name == name) {
            return;
        }
        browser.selectNext();
    }
    require(false, "missing entry " + name);
}

void runInfo(Fixture& fixture)
{
    fixture.writeTestFile("doc.pdf", std::string("%PDF-1.4\n\0\1\2", 13));
    FilesApp app(FilesConfig{fixture.files.string(), true});
    app.start();
    pump(app, 80);
    const int index = app._browser_vm.selectedIndex().get();
    tap(app, LV_KEY_NEXT);
    pump(app, 20);
    require(app._browser_vm.actionMenuOpen().get(), "action menu opens for unclaimed file");
    for (int i = 0; i < app._browser_vm.actionCount(); ++i) {
        require(app._browser_vm.actionAt(i) != BrowserAction::OpenWith, "no Open with without handlers");
        require(app._browser_vm.actionAt(i) != BrowserAction::ForgetDefault, "no Forget default without default");
    }
    tap(app, LV_KEY_ESC);
    pump(app, 20);
    require(!app._browser_vm.actionMenuOpen().get(), "Esc closes action menu");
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

void runChooserSingle(Fixture& fixture)
{
    fixture.writeDesktop("only.desktop",
                         "[Desktop Entry]\nName=Only App\nExec=bin/handler %f\nTerminal=false\nType=Application\n"
                         "X-Files-Extensions=.pr6test;\n");
    fixture.writeTestFile("doc.pr6test");
    setenv("TEST_SLEEP", "0.15", 1);

    FilesApp app(FilesConfig{fixture.files.string(), true});
    app.start();
    pump(app, 80);
    require(app._router.page() == PageId::Browser, "starts on browser");

    tap(app, LV_KEY_ENTER);
    pump(app, 30);
    require(app._router.page() == PageId::Browser, "single handler asks instead of opening directly");
    PendingOpenWith state = app._browser_vm.pendingOpenWith().get();
    require(state.active, "open with chooser active");
    require(state.labels.size() == 2 && state.labels[0] == "Only App" && state.labels[1] == "Built-in preview",
            "single app chooser labels");
    require(state.selected_index == 0, "first app highlighted");
    require(screenLabelContains(lv_screen_active(), "Open with .pr6test"), "chooser title rendered");
    require(screenLabelContains(lv_screen_active(), "Only App"), "app label rendered");
    require(screenLabelContains(lv_screen_active(), "Built-in preview"), "builtin label rendered");
    require(screenLabelContains(lv_screen_active(), "Enter: Just once"), "just once hint rendered");
    require(screenLabelContains(lv_screen_active(), "Tab: Always"), "always hint rendered");
    require(screenLabelContains(lv_screen_active(), "Esc: Cancel"), "cancel hint rendered");

    tap(app, LV_KEY_UP);
    pump(app, 10);
    require(app._browser_vm.pendingOpenWith().get().selected_index == 1, "Up wraps to last row");
    tap(app, LV_KEY_DOWN);
    pump(app, 10);
    require(app._browser_vm.pendingOpenWith().get().selected_index == 0, "Down moves back to first row");
    tap(app, LV_KEY_RIGHT);
    pump(app, 10);
    require(app._browser_vm.pendingOpenWith().get().active &&
                app._browser_vm.pendingOpenWith().get().selected_index == 0,
            "unhandled key in chooser is ignored");

    tap(app, LV_KEY_ESC);
    pump(app, 30);
    require(!app._browser_vm.pendingOpenWith().get().active, "Esc closes chooser");
    require(app._router.page() == PageId::Browser && !fs::exists(fixture.log), "Esc does not open handler");
    require(!fs::exists(fixture.config), "Esc does not create default config");

    tap(app, LV_KEY_ENTER);
    pump(app, 30);
    require(app._browser_vm.pendingOpenWith().get().active, "chooser opens again without default");
    tap(app, LV_KEY_ENTER);
    pump(app, 20);
    require(app._router.page() == PageId::Preview, "Just once opens chosen app");
    require(app._current_vm && app._current_vm->capturesInput(), "external preview active");
    require(waitUntil(app, [&]() { return fs::exists(fixture.log); }), "handler started");
    require(readFile(fixture.log).find("arg=" + (fixture.files / "doc.pr6test").string()) != std::string::npos,
            "handler receives file path");
    require(!fs::exists(fixture.config), "Just once does not save default");
    require(waitUntil(app, [&]() { return app._router.page() == PageId::Browser; }), "returns after handler exits");

    tap(app, LV_KEY_ENTER);
    pump(app, 30);
    require(app._browser_vm.pendingOpenWith().get().active, "without default asks again");
    tap(app, LV_KEY_ESC);
    pump(app, 20);
}

void runChooserAlways(Fixture& fixture)
{
    fixture.writeDesktop("a.desktop", taggedDesktop("Alpha", "alpha", ".pr6test"));
    fixture.writeDesktop("b.desktop", taggedDesktop("Beta", "beta", ".pr6test"));
    fixture.writeTestFile("doc.pr6test");
    setenv("TEST_SLEEP", "0.1", 1);

    FilesApp app(FilesConfig{fixture.files.string(), true});
    app.start();
    pump(app, 80);
    tap(app, LV_KEY_ENTER);
    pump(app, 30);
    PendingOpenWith state = app._browser_vm.pendingOpenWith().get();
    require(state.active && state.labels.size() == 3, "multiple app chooser has all apps and builtin");
    require(state.labels[0] == "Alpha" && state.labels[1] == "Beta" && state.labels[2] == "Built-in preview",
            "apps sorted by desktop filename before builtin");
    require(state.selected_index == 0, "first app highlighted without default");

    tap(app, LV_KEY_DOWN);
    pump(app, 20);
    require(app._browser_vm.pendingOpenWith().get().selected_index == 1, "Down selects second app");
    tap(app, LV_KEY_NEXT);
    pump(app, 20);
    require(app._router.page() == PageId::Preview, "Always opens selected app");
    require(readFile(fixture.config) == ".pr6test=b.desktop\n", "Always saves selected desktop entry as default");
    require(waitUntil(app, [&]() { return fs::exists(fixture.log); }), "beta handler started");
    require(readFile(fixture.log).find("arg=--app=beta") != std::string::npos, "selected beta handler ran");
    require(waitUntil(app, [&]() { return app._router.page() == PageId::Browser; }), "returns after beta exits");

    fs::remove(fixture.log);
    tap(app, LV_KEY_ENTER);
    pump(app, 30);
    require(!app._browser_vm.pendingOpenWith().get().active, "saved default skips chooser");
    require(app._router.page() == PageId::Preview, "saved default opens app directly");
    require(waitUntil(app, [&]() { return fs::exists(fixture.log); }), "default handler started");
    require(readFile(fixture.log).find("arg=--app=beta") != std::string::npos, "saved default opens beta");
    require(waitUntil(app, [&]() { return app._router.page() == PageId::Browser; }), "returns after default exits");
}

void runDefaultBuiltin(Fixture& fixture)
{
    fixture.writeDesktop("only.desktop", taggedDesktop("Only App", "alpha", ".pr6test"));
    fixture.writeTestFile("note.pr6test", "plain text");
    fixture.writeDefault(".pr6test", "builtin");
    setenv("TEST_SLEEP", "0.1", 1);

    FilesApp app(FilesConfig{fixture.files.string(), true});
    app.start();
    pump(app, 80);
    tap(app, LV_KEY_ENTER);
    pump(app, 30);
    require(!app._browser_vm.pendingOpenWith().get().active, "builtin default skips chooser");
    require(app._router.page() == PageId::Preview, "builtin default opens built-in preview");
    require(app._current_vm && !app._current_vm->capturesInput() && !app._current_vm->suspendsHostRendering(),
            "builtin preview is not external capture");
    require(!fs::exists(fixture.log), "external handler not launched for builtin default");
    require(app._model.preview().page().get() != nullptr, "builtin preview page exists");
    tap(app, LV_KEY_ESC);
    pump(app, 30);
    require(app._router.page() == PageId::Browser, "Esc returns from builtin preview");
}

void runTabMenu(Fixture& fixture)
{
    fixture.writeDesktop("a.desktop", taggedDesktop("Alpha", "alpha", ".pr6test"));
    fixture.writeDesktop("b.desktop", taggedDesktop("Beta", "beta", ".pr6test"));
    fixture.writeTestFile("doc.pr6test");
    fixture.writeDefault(".pr6test", "b.desktop");
    setenv("TEST_SLEEP", "0.1", 1);

    FilesApp app(FilesConfig{fixture.files.string(), true});
    app.start();
    pump(app, 80);
    tap(app, LV_KEY_NEXT);
    pump(app, 20);
    require(app._browser_vm.actionMenuOpen().get(), "Tab opens action menu");
    const std::vector<BrowserAction> expected_actions = {
        BrowserAction::Open,   BrowserAction::OpenWith, BrowserAction::ForgetDefault,
        BrowserAction::Info,   BrowserAction::Copy,     BrowserAction::Cut,
        BrowserAction::Rename, BrowserAction::Delete,   BrowserAction::Places,
    };
    require(app._browser_vm.actionCount() == static_cast<int>(expected_actions.size()),
            "action menu has exact number of actions");
    for (size_t i = 0; i < expected_actions.size(); ++i) {
        require(app._browser_vm.actionAt(static_cast<int>(i)) == expected_actions[i],
                "action menu order matches expected");
    }
    require(screenLabelContains(lv_screen_active(), "Open with"), "Open with label visible");
    require(screenLabelContains(lv_screen_active(), "Forget default"), "Forget default label visible");

    tap(app, LV_KEY_DOWN);
    pump(app, 10);
    tap(app, LV_KEY_ENTER);
    pump(app, 30);
    require(!app._browser_vm.actionMenuOpen().get(), "action menu closes after Open with");
    PendingOpenWith state = app._browser_vm.pendingOpenWith().get();
    require(state.active && state.selected_index == 1, "chooser starts on saved second app default");
    tap(app, LV_KEY_UP);
    pump(app, 10);
    require(app._browser_vm.pendingOpenWith().get().selected_index == 0, "Up selects first app");
    tap(app, LV_KEY_NEXT);
    pump(app, 20);
    require(app._router.page() == PageId::Preview, "Always from Open with opens selected app");
    require(readFile(fixture.config) == ".pr6test=a.desktop\n", "Always changes default to alpha");
    require(waitUntil(app, [&]() { return fs::exists(fixture.log); }), "alpha handler started");
    require(readFile(fixture.log).find("arg=--app=alpha") != std::string::npos, "alpha opened from Open with");
    require(waitUntil(app, [&]() { return app._router.page() == PageId::Browser; }), "returns to browser");

    tap(app, LV_KEY_NEXT);
    pump(app, 20);
    tap(app, LV_KEY_DOWN);
    pump(app, 10);
    tap(app, LV_KEY_DOWN);
    pump(app, 10);
    tap(app, LV_KEY_ENTER);
    pump(app, 30);
    require(!app._browser_vm.actionMenuOpen().get(), "action menu closes after Forget default");
    require(readFile(fixture.config).find(".pr6test") == std::string::npos, "Forget default clears saved entry");
    tap(app, LV_KEY_ENTER);
    pump(app, 30);
    require(app._browser_vm.pendingOpenWith().get().active, "after Forget default asks again");
    tap(app, LV_KEY_ESC);
    pump(app, 20);
}

void runStaleDefault(Fixture& fixture)
{
    fixture.writeDesktop("only.desktop", taggedDesktop("Only App", "alpha", ".pr6test"));
    fixture.writeTestFile("doc.pr6test");
    fixture.writeDefault(".pr6test", "gone.desktop");
    setenv("TEST_SLEEP", "0.1", 1);

    FilesApp app(FilesConfig{fixture.files.string(), true});
    app.start();
    pump(app, 80);
    tap(app, LV_KEY_ENTER);
    pump(app, 30);
    PendingOpenWith state = app._browser_vm.pendingOpenWith().get();
    require(state.active, "stale default is ignored and asks even with one app");
    require(state.labels.size() == 2 && state.labels[0] == "Only App", "stale default falls back to chooser");
    require(state.selected_index == 0, "no valid default highlights first app");
    tap(app, LV_KEY_ESC);
    pump(app, 20);
}

void runSaveFail(Fixture& fixture)
{
    fixture.writeDesktop("only.desktop", taggedDesktop("Only App", "alpha", ".pr6test"));
    fixture.writeTestFile("doc.pr6test");
    setenv("FILES_OPEN_WITH_CONFIG", fixture.root.c_str(), 1);
    setenv("TEST_SLEEP", "0.3", 1);

    FilesApp app(FilesConfig{fixture.files.string(), true});
    app.start();
    pump(app, 80);
    tap(app, LV_KEY_ENTER);
    pump(app, 30);
    require(app._browser_vm.pendingOpenWith().get().active, "chooser opens before failed save");
    tap(app, LV_KEY_NEXT);
    pump(app, 20);
    require(app._router.page() == PageId::Preview, "chosen app still opens when saving default fails");
    require(app._browser_vm.status().get() == "Could not save default", "save failure reports status");
    require(waitUntil(app, [&]() { return fs::exists(fixture.log); }), "handler started after save failure");
    require(waitUntil(app, [&]() { return app._router.page() == PageId::Browser; }), "returns after handler exits");
    pump(app, 550);
    require(app._browser_vm.status().get() == "Could not save default",
            "save failure status survives returning to browser");
    require(labelVisibleInsideScreen("Could not save default"),
            "save failure message visible on screen after returning to browser");

    tap(app, LV_KEY_ENTER);
    pump(app, 30);
    require(app._browser_vm.pendingOpenWith().get().active, "chooser opens again for builtin save failure");
    tap(app, LV_KEY_DOWN);
    pump(app, 10);
    require(app._browser_vm.pendingOpenWith().get().selected_index == 1, "Built-in preview selected");
    tap(app, LV_KEY_NEXT);
    pump(app, 20);
    require(app._router.page() == PageId::Preview && app._current_vm && !app._current_vm->capturesInput(),
            "chosen builtin preview still opens when saving default fails");
    tap(app, LV_KEY_ESC);
    pump(app, 550);
    require(app._router.page() == PageId::Browser, "returns from builtin preview");
    require(app._browser_vm.status().get() == "Could not save default",
            "builtin save failure status survives returning to browser");
    require(labelVisibleInsideScreen("Could not save default"),
            "builtin save failure message visible on screen after returning to browser");
}

void runChooserBuiltin(Fixture& fixture)
{
    fixture.writeDesktop("only.desktop", taggedDesktop("Only App", "alpha", ".pr6test"));
    fixture.writeTestFile("note.pr6test", "plain text");
    setenv("TEST_SLEEP", "0.1", 1);

    FilesApp app(FilesConfig{fixture.files.string(), true});
    app.start();
    pump(app, 80);
    tap(app, LV_KEY_ENTER);
    pump(app, 30);
    require(app._browser_vm.pendingOpenWith().get().active, "chooser opens before builtin selection");
    tap(app, LV_KEY_DOWN);
    pump(app, 10);
    require(app._browser_vm.pendingOpenWith().get().selected_index == 1, "Built-in preview highlighted");
    tap(app, LV_KEY_NEXT);
    pump(app, 20);
    require(readFile(fixture.config) == ".pr6test=builtin\n", "Always saves builtin as default");
    require(app._router.page() == PageId::Preview && app._current_vm && !app._current_vm->capturesInput(),
            "Always on builtin opens builtin preview");
    require(!fs::exists(fixture.log), "external handler not started for builtin choice");
    tap(app, LV_KEY_ESC);
    pump(app, 30);
    require(app._router.page() == PageId::Browser, "Esc returns from builtin preview");

    tap(app, LV_KEY_ENTER);
    pump(app, 30);
    require(!app._browser_vm.pendingOpenWith().get().active, "saved builtin default skips chooser");
    require(app._router.page() == PageId::Preview && app._current_vm && !app._current_vm->capturesInput(),
            "saved builtin default opens builtin preview");
    tap(app, LV_KEY_ESC);
    pump(app, 30);
    require(app._router.page() == PageId::Browser, "returns to browser after builtin preview");

    tap(app, LV_KEY_NEXT);
    pump(app, 20);
    require(app._browser_vm.actionMenuOpen().get(), "action menu opens with builtin default");
    tap(app, LV_KEY_DOWN);
    pump(app, 10);
    tap(app, LV_KEY_ENTER);
    pump(app, 30);
    PendingOpenWith state = app._browser_vm.pendingOpenWith().get();
    require(state.active && state.selected_index == 1 && state.labels.size() == 2 &&
                state.labels[0] == "Only App" && state.labels[1] == "Built-in preview",
            "Open with highlights saved builtin default");
    tap(app, LV_KEY_ESC);
    pump(app, 20);
    require(!app._browser_vm.pendingOpenWith().get().active, "Esc closes Open with chooser");

    tap(app, LV_KEY_NEXT);
    pump(app, 20);
    tap(app, LV_KEY_DOWN);
    pump(app, 10);
    tap(app, LV_KEY_DOWN);
    pump(app, 10);
    tap(app, LV_KEY_ENTER);
    pump(app, 30);
    require(!app._browser_vm.actionMenuOpen().get(), "Forget default closes action menu");
    require(readFile(fixture.config).find(".pr6test") == std::string::npos, "Forget default clears builtin default");
    tap(app, LV_KEY_ENTER);
    pump(app, 30);
    require(app._browser_vm.pendingOpenWith().get().active, "after Forget default asks again");
    tap(app, LV_KEY_ESC);
    pump(app, 20);
}

void runClearFail(Fixture& fixture)
{
    fixture.writeDesktop("only.desktop", taggedDesktop("Only App", "alpha", ".pr6test"));
    fixture.writeTestFile("doc.pr6test");
    fixture.writeDefault(".pr6test", "only.desktop");
    fs::create_directories(fixture.config.string() + ".tmp");
    setenv("TEST_SLEEP", "0.1", 1);

    FilesApp app(FilesConfig{fixture.files.string(), true});
    app.start();
    pump(app, 80);
    tap(app, LV_KEY_NEXT);
    pump(app, 20);
    require(app._browser_vm.actionMenuOpen().get(), "action menu opens with default");
    tap(app, LV_KEY_DOWN);
    pump(app, 10);
    tap(app, LV_KEY_DOWN);
    pump(app, 10);
    tap(app, LV_KEY_ENTER);
    pump(app, 30);
    require(!app._browser_vm.actionMenuOpen().get(), "action menu closes after Forget default attempt");
    require(app._browser_vm.status().get() == "Could not clear default", "clear failure reports status");
    require(readFile(fixture.config).find(".pr6test=only.desktop") != std::string::npos,
            "clear failure keeps saved default");

    tap(app, LV_KEY_ENTER);
    pump(app, 30);
    require(!app._browser_vm.pendingOpenWith().get().active, "saved default still opens directly");
    require(app._router.page() == PageId::Preview, "default still opens its app");
    require(waitUntil(app, [&]() { return fs::exists(fixture.log); }), "default handler started");
    require(readFile(fixture.log).find("arg=--app=alpha") != std::string::npos, "default alpha handler ran");
    require(waitUntil(app, [&]() { return app._router.page() == PageId::Browser; }), "returns after handler exits");
}

void runChooserScroll(Fixture& fixture)
{
    fixture.writeDesktop("a.desktop", taggedDesktop("App A", "a", ".pr6test"));
    fixture.writeDesktop("b.desktop", taggedDesktop("App B", "b", ".pr6test"));
    fixture.writeDesktop("c.desktop", taggedDesktop("App C", "c", ".pr6test"));
    fixture.writeDesktop("d.desktop", taggedDesktop("App D", "d", ".pr6test"));
    fixture.writeDesktop("e.desktop", taggedDesktop("App E", "e", ".pr6test"));
    fixture.writeTestFile("doc.pr6test");
    setenv("TEST_SLEEP", "0.1", 1);

    FilesApp app(FilesConfig{fixture.files.string(), true});
    app.start();
    pump(app, 80);
    tap(app, LV_KEY_ENTER);
    pump(app, 30);
    require(app._browser_vm.pendingOpenWith().get().labels.size() == 6, "five apps and builtin listed");
    key(app, LV_KEY_DOWN, "", true);
    app.tick(1000);
    app.tick(1320);
    key(app, LV_KEY_DOWN, "", false);
    pump(app, 10);
    require(app._browser_vm.pendingOpenWith().get().selected_index == 2,
            "held Down repeats through FilesApp key entry");
    key(app, LV_KEY_UP, "", true);
    app.tick(2000);
    app.tick(2320);
    key(app, LV_KEY_UP, "", false);
    pump(app, 10);
    require(app._browser_vm.pendingOpenWith().get().selected_index == 0,
            "held Up repeats through FilesApp key entry");
    for (int i = 0; i < 4; ++i) {
        tap(app, LV_KEY_DOWN);
        pump(app, 10);
    }
    pump(app, 20);
    require(app._browser_vm.pendingOpenWith().get().selected_index == 4, "fifth app selected");
    require(screenLabelContains(lv_screen_active(), "App C"), "scrolled window shows App C");
    require(screenLabelContains(lv_screen_active(), "App E"), "scrolled window shows App E");
    require(screenLabelContains(lv_screen_active(), "Built-in preview"), "scrolled window keeps builtin row");
    require(!screenLabelContains(lv_screen_active(), "App A"), "scrolled window hides top row");
    tap(app, LV_KEY_ENTER);
    pump(app, 20);
    require(app._router.page() == PageId::Preview, "Just once opens fifth app");
    require(!fs::exists(fixture.config), "Just once still does not save default");
    require(waitUntil(app, [&]() { return fs::exists(fixture.log); }), "fifth handler started");
    require(readFile(fixture.log).find("arg=--app=e") != std::string::npos, "fifth app handler ran");
    require(waitUntil(app, [&]() { return app._router.page() == PageId::Browser; }), "returns after handler exits");
}

void runStaleNoHandlers(Fixture& fixture)
{
    fixture.writeTestFile("doc.pr6test", "plain text");
    fixture.writeDefault(".pr6test", "gone.desktop");

    FilesApp app(FilesConfig{fixture.files.string(), true});
    app.start();
    pump(app, 80);

    tap(app, LV_KEY_NEXT);
    pump(app, 20);
    require(app._browser_vm.actionMenuOpen().get(), "action menu opens for stale default without handlers");
    bool has_open_with = false;
    bool has_forget   = false;
    for (int i = 0; i < app._browser_vm.actionCount(); ++i) {
        const BrowserAction action = app._browser_vm.actionAt(i);
        has_open_with              = has_open_with || action == BrowserAction::OpenWith;
        has_forget                 = has_forget || action == BrowserAction::ForgetDefault;
    }
    require(!has_open_with && has_forget, "stale default keeps Forget default but hides Open with");
    tap(app, LV_KEY_ESC);
    pump(app, 20);
    require(!app._browser_vm.actionMenuOpen().get(), "Esc closes action menu");

    tap(app, LV_KEY_ENTER);
    pump(app, 30);
    require(!app._browser_vm.pendingOpenWith().get().active, "stale default with no handlers skips chooser");
    require(app._router.page() == PageId::Preview, "stale default with no handlers opens builtin preview");
    require(app._current_vm && !app._current_vm->capturesInput() && !app._current_vm->suspendsHostRendering(),
            "builtin preview is not external capture");
    require(app._model.preview().page().get() != nullptr, "builtin preview page exists");
    require(app._browser_vm.status().get() != "No preview available", "no preview error for stale no-handler file");
    tap(app, LV_KEY_ESC);
    pump(app, 30);
    require(app._router.page() == PageId::Browser, "Esc returns from builtin preview");
}

void runChooserRootEsc(Fixture& fixture)
{
    fixture.writeDesktop("only.desktop", taggedDesktop("Only App", "alpha", ".pr6test"));
    setenv("TEST_SLEEP", "0.1", 1);

    FilesApp app(FilesConfig{"/", true});
    app.start();
    pump(app, 80);
    app._model.browser().showPlaces();
    pump(app, 20);
    require(app._router.page() == PageId::Browser, "Places browser opened");
    require(!app._browser_vm.canGoBack(), "Places cannot go back");

    FileEntry file;
    file.path      = (fixture.files / "ghost.pr6test").string();
    file.name      = "ghost.pr6test";
    file.extension = ".pr6test";
    std::vector<ExternalHandler> handlers = findExternalHandlers(".pr6test");
    require(!handlers.empty(), "root chooser test has a handler");
    app._browser_vm.showOpenWith(file, handlers);
    pump(app, 20);
    require(app._browser_vm.pendingOpenWith().get().active, "chooser opened at root");

    tap(app, LV_KEY_ESC);
    pump(app, 40);
    require(!app._browser_vm.pendingOpenWith().get().active, "short Esc cancels chooser at root");
    require(!app.quitRequested(), "short Esc in chooser at root does not quit");

    app._browser_vm.showOpenWith(file, handlers);
    pump(app, 20);
    require(app._browser_vm.pendingOpenWith().get().active, "chooser reopened at root");
    g_esc_down = true;
    key(app, LV_KEY_ESC, "", true);
    require(!app._esc_exit_armed, "Esc long press not armed while chooser open at root");
    pump(app, 550);
    require(!app.quitRequested(), "Esc held while chooser open at root does not quit");
    require(app._browser_vm.pendingOpenWith().get().active, "chooser stays open while Esc held");
    g_esc_down = false;
    key(app, LV_KEY_ESC, "", false);
    pump(app, 40);
    require(!app._browser_vm.pendingOpenWith().get().active, "releasing Esc cancels chooser at root");
    require(!app.quitRequested(), "releasing Esc after long hold at root does not quit");
}

void runOpenWithGone(Fixture& fixture)
{
    fixture.writeDesktop("only.desktop", taggedDesktop("Only App", "alpha", ".pr6test"));
    fixture.writeTestFile("doc.pr6test");
    setenv("TEST_SLEEP", "0.1", 1);

    FilesApp app(FilesConfig{fixture.files.string(), true});
    app.start();
    pump(app, 80);
    tap(app, LV_KEY_NEXT);
    pump(app, 20);
    require(app._browser_vm.actionMenuOpen().get(), "action menu opens");
    tap(app, LV_KEY_DOWN);
    pump(app, 10);
    require(app._browser_vm.actionAt(app._browser_vm.actionMenuSelectedIndex().get()) == BrowserAction::OpenWith,
            "Open with selected");
    fs::remove(fixture.apps / "only.desktop");
    tap(app, LV_KEY_ENTER);
    pump(app, 30);
    require(!app._browser_vm.actionMenuOpen().get(), "action menu closes after vanished Open with");
    require(!app._browser_vm.pendingOpenWith().get().active, "vanished app does not open chooser");
    require(app._router.page() == PageId::Browser, "vanished app stays on browser");
    require(app._browser_vm.status().get() == "No applications available",
            "vanished app reports no applications available");
    pump(app, 550);
    require(labelVisibleInsideScreen("No applications available"),
            "vanished app message visible on screen");
}

void runChooserLong(Fixture& fixture)
{
    const std::string long_name =
        "Very Long Application Name That Should Be Truncated With Ellipsis In The Chooser Row";
    const std::string long_ext  = "." + std::string(80, 'a');
    fixture.writeDesktop("long.desktop",
                         "[Desktop Entry]\nName=" + long_name + "\nExec=bin/handler %f\nTerminal=false\n"
                         "Type=Application\nX-Files-Extensions=" + long_ext + ";\n");
    fixture.writeTestFile("doc" + long_ext, "content");
    setenv("TEST_SLEEP", "0.1", 1);

    FilesApp app(FilesConfig{fixture.files.string(), true});
    app.start();
    pump(app, 80);
    tap(app, LV_KEY_ENTER);
    pump(app, 30);
    PendingOpenWith state = app._browser_vm.pendingOpenWith().get();
    require(state.active && state.labels.size() == 2 && state.labels[0] == long_name,
            "long name and extension chooser opened");
    require(state.extension == long_ext, "long extension preserved in chooser state");

    lv_obj_t* title = findLabelContaining(lv_screen_active(), "Open with ");
    lv_obj_t* row   = findLabelContaining(lv_screen_active(), "Very Long Application Name");
    require(title != nullptr && row != nullptr, "long title and row labels rendered");
    lv_area_t title_area{};
    lv_area_t row_area{};
    lv_obj_get_coords(title, &title_area);
    lv_obj_get_coords(row, &row_area);
    const int32_t title_height = lv_area_get_height(&title_area);
    const int32_t row_height   = lv_area_get_height(&row_area);
    require(title_height <= lv_font_get_line_height(uiFont10()), "long title is single line");
    require(row_height <= lv_font_get_line_height(uiFont14()), "long app name is single line");
    require(title_area.x1 >= 0 && title_area.x2 < 320 && title_area.y1 >= 0 && title_area.y2 < 21,
            "long title fits header bar");
    require(row_area.x1 >= 0 && row_area.x2 < 320 && row_area.y1 >= 21 && row_area.y2 < 170,
            "long app row fits screen");
    lv_obj_t* builtin = findLabelContaining(lv_screen_active(), "Built-in preview");
    require(builtin != nullptr, "builtin row rendered");
    lv_area_t builtin_area{};
    lv_obj_get_coords(builtin, &builtin_area);
    require(row_area.y2 <= builtin_area.y1, "long app row does not overlap next row");
    auto checkHint = [&](const char* text) {
        lv_obj_t* label = findLabelContaining(lv_screen_active(), text);
        require(label != nullptr, std::string("chooser button label present: ") + text);
        lv_obj_t* box = lv_obj_get_parent(label);
        require(box != nullptr, std::string("chooser button box present: ") + text);
        lv_area_t box_area{};
        lv_area_t label_area{};
        lv_obj_get_coords(box, &box_area);
        lv_obj_get_coords(label, &label_area);
        require(box_area.x1 >= 0 && box_area.x2 < 320 && box_area.y1 >= 0 && box_area.y2 < 170,
                std::string("chooser button box inside screen: ") + text);
        require(label_area.x1 >= box_area.x1 && label_area.x2 <= box_area.x2 && label_area.y1 >= box_area.y1 &&
                    label_area.y2 <= box_area.y2,
                std::string("chooser button text inside its box: ") + text);
        return box_area;
    };
    const lv_area_t cancel_box   = checkHint("Esc: Cancel");
    const lv_area_t just_box     = checkHint("Enter: Just once");
    const lv_area_t always_box   = checkHint("Tab: Always");
    require(cancel_box.x2 < just_box.x1 && just_box.x2 < always_box.x1,
            "chooser buttons do not overlap horizontally");
    tap(app, LV_KEY_ESC);
    pump(app, 20);
    require(!app._browser_vm.pendingOpenWith().get().active, "Esc closes long chooser");
}

void runLongEsc(Fixture& fixture)
{
    (void)fixture;
    FilesApp app(FilesConfig{"/", true});
    app.start();
    pump(app, 80);
    app._model.browser().showPlaces();
    pump(app, 20);
    require(app._router.page() == PageId::Browser, "Places browser opened");
    require(!app._browser_vm.canGoBack(), "Places cannot go back");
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

void runChooserVolume(Fixture& fixture)
{
    fixture.writeDesktop("viewer.desktop", taggedDesktop("Viewer", "v", ".pr6test"));
    fixture.writeTestFile("doc.pr6test");
    setenv("TEST_SLEEP", "0.1", 1);

    const auto fake = fakeVolume(fixture.files);
    FilesApp app(FilesConfig{fixture.files.string(), true});
    app.start();
    pump(app, 80);
    auto& browser = app._model.browser();
    browser.updateVolumes({fake});
    browser._current_mount_id = fake.mount.id;
    app._browser_vm._last_volume_check = realMs();
    pump(app, 20);

    auto* cursor = findImageSource(lv_screen_active(), &image_cursor_hover);
    require(cursor != nullptr, "menu cursor image exists");
    require(!lv_obj_has_flag(cursor, LV_OBJ_FLAG_HIDDEN), "menu cursor visible on browser");

    tap(app, LV_KEY_ENTER);
    pump(app, 20);
    require(app._browser_vm.pendingOpenWith().get().active, "chooser opens with removable volume present");
    require(lv_obj_has_flag(cursor, LV_OBJ_FLAG_HIDDEN), "menu cursor hidden while chooser open");
    require(!app._browser_vm.canOpenUsb(), "U disabled while chooser open");

    const std::string directory = app._browser_vm.currentDirectory().get();
    key(app, 'u', "u", true);
    key(app, 'u', "u", false);
    pump(app, 20);
    require(app._browser_vm.pendingOpenWith().get().active, "U ignored while chooser open");
    require(!app._model.browser().inPlaces(), "U does not leave the directory while chooser open");
    require(app._browser_vm.currentDirectory().get() == directory, "directory unchanged after U in chooser");
    require(app._browser_vm.volumeNotice().get().text.empty(), "U does not raise a volume notice in chooser");

    require(!app._browser_vm.ejectUsb(), "eject rejected while chooser open");
    require(!app._browser_vm.packageDialogOpen(), "rejected eject does not open package dialog");
    key(app, 'e', "e", true);
    key(app, 'e', "e", false);
    pump(app, 20);
    require(app._browser_vm.pendingOpenWith().get().active, "E ignored while chooser open");
    require(!app._browser_vm.packageDialogOpen(), "E does not open eject dialog in chooser");
    require(app._browser_vm.currentDirectory().get() == directory, "directory unchanged after E in chooser");

    tap(app, LV_KEY_ESC);
    pump(app, 20);
    require(!app._browser_vm.pendingOpenWith().get().active, "Esc closes chooser");
    require(app._browser_vm.canOpenUsb(), "U re-enabled after chooser closes");
    require(!lv_obj_has_flag(cursor, LV_OBJ_FLAG_HIDDEN), "menu cursor visible after chooser closes");

    FileEntry ghost;
    ghost.path      = (fixture.files / "ghost.pr6test").string();
    ghost.name      = "ghost.pr6test";
    ghost.extension = ".pr6test";
    std::vector<ExternalHandler> handlers = findExternalHandlers(".pr6test");
    require(!handlers.empty(), "chooser volume test has a handler");

    browser.showPlaces();
    pump(app, 20);
    require(browser.inPlaces(), "Places shown for volume change");
    app._browser_vm.showOpenWith(ghost, handlers);
    pump(app, 10);
    require(app._browser_vm.pendingOpenWith().get().active, "chooser opened in Places");
    app.tick(realMs() + 2000);
    pump(app, 10);
    require(!app._browser_vm.pendingOpenWith().get().active, "volume change cancels chooser");
    require(app._router.page() == PageId::Browser, "volume change keeps browser page");
    require(browser.inPlaces(), "volume change stays in Places");

    browser.updateVolumes({fakeVolume(fixture.files, 424243)});
    app._browser_vm._last_volume_check = realMs();
    pump(app, 10);
    selectEntryByName(browser, "Home");
    app._browser_vm.showOpenWith(ghost, handlers);
    pump(app, 10);
    require(app._browser_vm.pendingOpenWith().get().active, "chooser reopened before Enter hold");
    key(app, LV_KEY_ENTER, "", true);
    pump(app, 10);
    require(app._enter_pressed, "Enter press recorded while chooser open");
    require(app._browser_vm.pendingOpenWith().get().active, "holding Enter keeps chooser open");
    app.tick(realMs() + 4000);
    pump(app, 10);
    require(!app._browser_vm.pendingOpenWith().get().active, "volume change cancels chooser while Enter held");
    key(app, LV_KEY_ENTER, "", false);
    pump(app, 20);
    require(app._router.page() == PageId::Browser, "releasing Enter after cancel stays on browser");
    require(browser.inPlaces(), "releasing Enter after chooser cancel stays in Places");
    require(app._browser_vm.currentDirectory().get().empty(), "stale Enter release does not open selected location");
}

void runPlacesActions(Fixture& fixture)
{
    fixture.writeTestFile("doc.pr6test");
    const auto fake = fakeVolume(fixture.files);

    FilesApp app(FilesConfig{fixture.files.string(), true});
    app.start();
    pump(app, 80);
    auto& browser = app._model.browser();
    browser.updateVolumes({fake});
    browser.showPlaces();
    pump(app, 20);
    require(browser.inPlaces(), "Places shown");

    selectEntryByName(browser, "USB");
    require(browser.selectedEntry() != nullptr && browser.selectedEntry()->mountRoot, "USB is a mount root");
    app._browser_vm.openActionMenu();
    require(app._browser_vm.actionCount() == 2, "drive in Places has two actions");
    require(app._browser_vm.actionAt(0) == BrowserAction::Eject, "drive in Places offers Eject first");
    require(app._browser_vm.actionAt(1) == BrowserAction::Open, "drive in Places offers Open second");
    app._browser_vm.closeActionMenu();

    selectEntryByName(browser, "Home");
    app._browser_vm.openActionMenu();
    require(app._browser_vm.actionCount() == 1, "Home in Places has one action");
    require(app._browser_vm.actionAt(0) == BrowserAction::Open, "Home in Places offers only Open");
    app._browser_vm.closeActionMenu();

    FilesApp app2(FilesConfig{fixture.files.string(), true});
    app2.start();
    pump(app2, 80);
    app2._model.browser().updateVolumes({fake});
    app2._model.browser()._current_mount_id = fake.mount.id;
    app2._browser_vm.openActionMenu();
    const std::vector<BrowserAction> expected = {BrowserAction::Eject, BrowserAction::Open, BrowserAction::Info,
                                                 BrowserAction::Copy,  BrowserAction::Cut,  BrowserAction::Rename,
                                                 BrowserAction::Delete, BrowserAction::Places};
    require(app2._browser_vm.actionCount() == static_cast<int>(expected.size()),
            "drive directory has expected action count");
    for (size_t i = 0; i < expected.size(); ++i) {
        require(app2._browser_vm.actionAt(static_cast<int>(i)) == expected[i],
                "drive directory action order matches expected");
    }
    app2._browser_vm.closeActionMenu();
}

void runOpenWithVolumeRemove(Fixture& fixture)
{
    fixture.writeDesktop("viewer.desktop", taggedDesktop("Viewer", "v", ".pr6test"));
    fixture.writeDefault(".pr6test", "viewer.desktop");
    fixture.writeTestFile("doc.pr6test");
    setenv("TEST_SLEEP", "2.0", 1);

    const auto fake = fakeVolume(fixture.files);
    FilesApp app(FilesConfig{fixture.files.string(), true});
    app.start();
    pump(app, 80);
    auto& browser = app._model.browser();
    browser.updateVolumes({fake});
    browser._current_mount_id = fake.mount.id;
    app._browser_vm._last_volume_check = realMs();

    tap(app, LV_KEY_ENTER);
    pump(app, 20);
    require(app._router.page() == PageId::Preview && app._current_vm && app._current_vm->capturesInput(),
            "external app running before volume removal");
    require(waitUntil(app, [&]() { return fs::exists(fixture.log); }), "handler started");
    const std::string log = readFile(fixture.log);
    const size_t pid_pos  = log.find("pid=");
    require(pid_pos != std::string::npos, "handler pid logged");
    const pid_t pid = static_cast<pid_t>(std::atoi(log.c_str() + pid_pos + 4));
    require(pid > 0, "valid handler pid");

    pump(app, 1000);
    require(app._router.page() == PageId::Preview, "stays on Preview after current volume removal");
    require(app._current_vm && app._current_vm->capturesInput(), "external app still captures input after removal");
    require(::kill(pid, 0) == 0, "external app child still alive after current volume removal");
    require(browser.inPlaces(), "browser model moved to Places after volume removal");

    require(waitUntil(app, [&]() { return app._router.page() == PageId::Browser; }, 4000),
            "returns to browser after external app exits");
    require(browser.inPlaces(), "returns to Places after external app exits");
    require(app._browser_vm.currentDirectory().get().empty(), "Places root shown after return");
}

void runBuiltinVolumeRemove(Fixture& fixture)
{
    fixture.writeDefault(".txt", "builtin");
    fixture.writeTestFile("doc.txt", "plain text content");

    const auto fake = fakeVolume(fixture.files);
    FilesApp app(FilesConfig{fixture.files.string(), true});
    app.start();
    pump(app, 80);
    auto& browser = app._model.browser();
    browser.updateVolumes({fake});
    browser._current_mount_id = fake.mount.id;
    app._browser_vm._last_volume_check = realMs();

    tap(app, LV_KEY_ENTER);
    pump(app, 20);
    require(app._router.page() == PageId::Preview, "built-in preview opened");
    require(app._current_vm && !app._current_vm->capturesInput(), "built-in preview does not capture input");

    app.tick(realMs() + 2000);
    pump(app, 10);
    require(app._router.page() == PageId::Browser, "built-in preview returns on current volume removal");
    require(browser.inPlaces(), "built-in preview return lands in Places");
    require(app._browser_vm.currentDirectory().get().empty(), "Places root shown after built-in preview return");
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
    require(argc >= 2,
            "usage: files_app_input_tests <capture|xfiles|esccross|sdlqueue|info|longesc|chooser_single|"
            "chooser_always|default_builtin|tabmenu|stale_default|save_fail|chooser_builtin|clear_fail|"
            "chooser_scroll|stale_no_handlers|chooser_root_esc|openwith_gone|chooser_long|chooser_volume|"
            "places_actions|openwith_volume_remove|builtin_volume_remove>");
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
    } else if (mode == "chooser_single") {
        runChooserSingle(fixture);
    } else if (mode == "chooser_always") {
        runChooserAlways(fixture);
    } else if (mode == "default_builtin") {
        runDefaultBuiltin(fixture);
    } else if (mode == "tabmenu") {
        runTabMenu(fixture);
    } else if (mode == "stale_default") {
        runStaleDefault(fixture);
    } else if (mode == "save_fail") {
        runSaveFail(fixture);
    } else if (mode == "chooser_builtin") {
        runChooserBuiltin(fixture);
    } else if (mode == "clear_fail") {
        runClearFail(fixture);
    } else if (mode == "chooser_scroll") {
        runChooserScroll(fixture);
    } else if (mode == "stale_no_handlers") {
        runStaleNoHandlers(fixture);
    } else if (mode == "chooser_root_esc") {
        runChooserRootEsc(fixture);
    } else if (mode == "openwith_gone") {
        runOpenWithGone(fixture);
    } else if (mode == "chooser_long") {
        runChooserLong(fixture);
    } else if (mode == "chooser_volume") {
        runChooserVolume(fixture);
    } else if (mode == "places_actions") {
        runPlacesActions(fixture);
    } else if (mode == "openwith_volume_remove") {
        runOpenWithVolumeRemove(fixture);
    } else if (mode == "builtin_volume_remove") {
        runBuiltinVolumeRemove(fixture);
    } else {
        require(false, "unknown mode " + mode);
    }

#if LV_USE_SDL
    SDL_QuitSubSystem(SDL_INIT_EVENTS);
#endif
    std::cout << "Files app input tests passed: " << mode << '\n';
    return 0;
}
