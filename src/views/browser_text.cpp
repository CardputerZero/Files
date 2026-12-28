#include "views/browser_text.hpp"

#include <iomanip>
#include <sstream>

#include "assets/font_assets.hpp"
#include "src/misc/lv_text_private.h"
#include <algorithm>
#include <filesystem>
#include <vector>

namespace files {
namespace {

constexpr char kEllipsis[]  = "…";
constexpr char kSeparator[] = " · ";

int textWidth(const std::string& text, const lv_font_t* font = uiFont14())
{
    lv_point_t size{};
    lv_text_get_size(&size, text.c_str(), font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    return size.x;
}

}  // namespace

std::string browserRowText(const FileEntry& entry, int width)
{
    std::string name = entry.name.empty() ? "(unnamed)" : entry.name;
    std::replace_if(name.begin(), name.end(), [](char c) { return c == '\r' || c == '\n' || c == '\t'; }, ' ');
    std::string freeSpace;
    if (entry.freeBytes) {
        double available    = static_cast<double>(*entry.freeBytes);
        const char* units[] = {"B", "KiB", "MiB", "GiB", "TiB"};
        size_t unit         = 0;
        while (available >= 1024 && unit < 4) {
            available /= 1024;
            ++unit;
        }
        std::ostringstream label;
        label << "  |  " << std::fixed << std::setprecision(unit == 0 ? 0 : 1) << available << ' ' << units[unit]
              << " free";
        freeSpace = label.str();
    }
    const std::string full = name + freeSpace;
    if (textWidth(full) <= width) {
        return full;
    }

    const auto extension = entry.directory ? std::string{} : std::filesystem::path(name).extension().string();
    size_t stemEnd       = name.size() - extension.size();
    std::string suffix   = extension + freeSpace;
    uint32_t firstLetter = 0;
    lv_text_encoded_next(name.c_str(), &firstLetter);
    if (textWidth(name.substr(0, firstLetter) + kEllipsis + suffix) > width) {
        stemEnd = name.size();
        suffix  = freeSpace;
    }

    std::vector<size_t> boundaries{0};
    for (uint32_t offset = 0; offset < stemEnd;) {
        lv_text_encoded_next(name.c_str(), &offset);
        boundaries.push_back(offset);
    }
    const size_t characters = boundaries.size() - 1;
    size_t left             = 0;
    size_t right            = characters;
    const auto prefix       = [&](size_t count) { return name.substr(0, boundaries[count]); };
    const auto shortened    = [&](size_t first, size_t tail) {
        return prefix(first) + kEllipsis + name.substr(boundaries[tail], stemEnd - boundaries[tail]) + suffix;
    };

    const int leftBudget = (width - textWidth(kEllipsis + suffix)) * 2 / 3;
    if (characters > 1 && textWidth(shortened(1, right)) <= width) {
        left = 1;
    }
    if (left + 1 < characters) {
        size_t low  = left + 1;
        size_t high = characters - 1;
        while (low <= high) {
            const size_t mid = low + (high - low) / 2;
            if (textWidth(prefix(mid)) <= leftBudget) {
                left = mid;
                low  = mid + 1;
            } else {
                if (mid == 0) {
                    break;
                }
                high = mid - 1;
            }
        }
    }
    if (left + 1 < right) {
        size_t low  = left + 1;
        size_t high = right;
        while (low < high) {
            const size_t mid = low + (high - low) / 2;
            if (textWidth(shortened(left, mid)) <= width) {
                high = mid;
            } else {
                low = mid + 1;
            }
        }
        right = low;
    }
    if (left + 1 < right) {
        size_t low  = left + 1;
        size_t high = right - 1;
        size_t best = left;
        while (low <= high) {
            const size_t mid = low + (high - low) / 2;
            if (textWidth(shortened(mid, right)) <= width) {
                best = mid;
                low  = mid + 1;
            } else {
                if (mid == 0) {
                    break;
                }
                high = mid - 1;
            }
        }
        left = best;
    }
    return shortened(left, right);
}

std::string browserKeyHint(bool places, bool eject, bool usb, bool selected, bool canMove, bool menu)
{
    std::vector<std::string> parts;
    if (menu) {
        parts.push_back("Esc Back");
        if (canMove) {
            parts.push_back("F↑ X↓");
        }
        parts.push_back("Enter Select");
    } else if (places && eject) {
        parts.push_back("Hold Esc Exit");
        if (canMove) {
            parts.push_back("F↑ X↓");
        }
        parts.push_back("E Eject");
        parts.push_back("Tab Menu");
    } else {
        parts.push_back(places ? "Hold Esc Exit" : "Esc Back");
        if (canMove) {
            parts.push_back("F↑ X↓");
        }
        if (eject) {
            parts.push_back("E Eject");
        } else if (selected) {
            parts.push_back("Enter Open");
        }
        parts.push_back("Tab Menu");
    }
    if (usb) {
        parts.push_back("U USB");
    }
    const auto join = [](const std::vector<std::string>& items) {
        std::string text;
        for (const auto& item : items) {
            if (!text.empty()) {
                text += kSeparator;
            }
            text += item;
        }
        return text;
    };

    std::string hint = join(parts);
    if (textWidth(hint, uiFont12()) > 300 && usb) {
        parts.pop_back();
        hint = join(parts);
    }
    if (textWidth(hint, uiFont12()) > 300) {
        const auto move = std::find(parts.begin(), parts.end(), "F↑ X↓");
        if (move != parts.end()) {
            parts.erase(move);
            hint = join(parts);
        }
    }
    return hint;
}

}  // namespace files
