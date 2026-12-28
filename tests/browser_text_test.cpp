#include "views/browser_text.hpp"

#include "assets/font_assets.hpp"
#include <cstdlib>
#include <iostream>
#include <lvgl.h>
#include <string>

namespace {

constexpr int kRowWidth  = 280 - 38 - 11;
constexpr int kHintWidth = 320 - 10 * 2;

void require(bool condition, const std::string& message)
{
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(1);
    }
}

int textWidth(const std::string& text, const lv_font_t* font)
{
    lv_point_t size{};
    lv_text_get_size(&size, text.c_str(), font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    return size.x;
}

files::FileEntry rowEntry(std::string name, bool directory = false, uint64_t freeBytes = 0)
{
    files::FileEntry entry;
    entry.name      = std::move(name);
    entry.directory = directory;
    if (freeBytes) {
        entry.freeBytes = freeBytes;
    }
    return entry;
}

void testRowText()
{
    require(files::browserRowText(rowEntry("note.txt"), kRowWidth) == "note.txt",
            "short row name should stay unchanged");

    const auto longName = files::browserRowText(
        rowEntry(u8"Příliš žluťoučký kůň úpěl ďábelské ódy.txt", false, 2ULL * 1024 * 1024 * 1024), kRowWidth);
    require(longName.find("…") != std::string::npos, "long row name should be shortened with an ellipsis");
    require(longName.find("Příliš") == 0, "long row name should keep the beginning");
    require(longName.find(".txt  |  2.0 GiB free") != std::string::npos,
            "long row name should keep the extension and free space");
    require(textWidth(longName, files::uiFont14()) <= kRowWidth, "shortened row name exceeds the row width");

    const auto drive = files::browserRowText(rowEntry("USB", true, 123ULL * 1024 * 1024 * 1024), kRowWidth);
    require(drive == "USB  |  123.0 GiB free", "drive row should show the drive name and free space");
    require(textWidth(drive, files::uiFont14()) <= kRowWidth, "drive row exceeds the row width");

    const auto cjk = files::browserRowText(
        rowEntry(u8"这是一个非常长的中文文件名用来检查截断和剩余空间显示是否正确.txt", false, 1024ULL * 1024 * 1024),
        kRowWidth);
    require(cjk.find("…") != std::string::npos && cjk.find("free") != std::string::npos,
            "long CJK row should keep the ellipsis and free space");
    require(textWidth(cjk, files::uiFont14()) <= kRowWidth, "CJK row exceeds the row width");

    const auto sanitized = files::browserRowText(rowEntry("a\nb\tc"), kRowWidth);
    require(sanitized.find('\n') == std::string::npos && sanitized.find('\t') == std::string::npos,
            "row text should replace control characters");
}

void testKeyHints()
{
    for (const bool places : {false, true}) {
        for (const bool eject : {false, true}) {
            for (const bool usb : {false, true}) {
                for (const bool selected : {false, true}) {
                    for (const bool canMove : {false, true}) {
                        for (const bool menu : {false, true}) {
                            const auto hint = files::browserKeyHint(places, eject, usb, selected, canMove, menu);
                            require(textWidth(hint, files::uiFont12()) <= kHintWidth,
                                    "key hint exceeds the screen width: " + hint);
                        }
                    }
                }
            }
        }
    }

    const auto placesDrive = files::browserKeyHint(true, true, true, true, true, false);
    require(placesDrive.find("Hold Esc Exit") != std::string::npos, "Places drive hint should keep the exit hint");
    require(placesDrive.find("F↑ X↓") != std::string::npos, "Places drive hint should keep the move hint");
    require(placesDrive.find("E Eject") != std::string::npos, "Places drive hint should mention eject");
    require(placesDrive.find("Tab Menu") != std::string::npos, "Places drive hint should mention the menu");
    require(placesDrive.find("U USB") != std::string::npos, "Places drive hint should keep U USB when it fits");

    const auto placesHome = files::browserKeyHint(true, false, true, true, true, false);
    require(placesHome.find("Hold Esc Exit") != std::string::npos && placesHome.find("F↑ X↓") != std::string::npos,
            "Places home hint should keep the exit and move hints");
    require(placesHome.find("U USB") == std::string::npos,
            "Places home hint should drop U USB before dropping the move hint");

    const auto menu = files::browserKeyHint(false, false, true, true, true, true);
    require(menu.find("Esc Back") != std::string::npos && menu.find("F↑ X↓") != std::string::npos &&
                menu.find("Enter Select") != std::string::npos && menu.find("U USB") != std::string::npos,
            "menu hint should describe back, move, select and USB");
    const auto folderEjectUsb = files::browserKeyHint(false, true, true, true, true, false);
    require(folderEjectUsb.find("E Eject") != std::string::npos && folderEjectUsb.find("U USB") != std::string::npos,
            "drive folder hint should mention eject and USB");

    const auto folderEject = files::browserKeyHint(false, true, false, true, true, false);
    require(folderEject.find("E Eject") != std::string::npos, "drive folder hint should mention eject");
    const auto folderOpen = files::browserKeyHint(false, false, false, true, true, false);
    require(folderOpen.find("Enter Open") != std::string::npos, "folder hint should mention open");
}

}  // namespace

int main()
{
    lv_init();
    files::initFontAssets();
    testRowText();
    testKeyHints();
    return 0;
}
