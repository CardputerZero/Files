#pragma once

#include <istream>
#include <string>
#include <vector>

namespace files {

// The parts of an APPLaunch .desktop file that Files needs to open a file in
// another app.
struct DesktopEntry {
    std::string name;
    std::string exec;
    bool hidden      = false;
    bool no_display  = false;
    bool terminal    = false;
    bool application = true;
    // Normalized extensions (".pdf") from MimeType= and X-Files-Extensions=.
    std::vector<std::string> extensions;
};

// One parsed argument of a Desktop Entry Exec value. Text and file-path slots
// may alternate when a field code is embedded in an argument (--file=%f).
struct ExecArgument {
    struct Part {
        bool file = false;
        std::string text;
    };

    std::vector<Part> parts;
};

// Reads the [Desktop Entry] group. Returns false if the stream can't be read.
// Hidden/NoDisplay are accumulated (once hidden, stays hidden); they and
// Terminal accept "true" case-insensitively or "1".
bool parseDesktopEntry(std::istream& in, DesktopEntry& entry);

// Splits a Desktop Entry Exec value into arguments. Whitespace separates
// arguments, double quotes group them and a backslash escapes the next
// character inside quotes. Every %f, %F, %u or %U field code becomes a file
// slot wherever it occurs; %% becomes a literal %; recognized non-file field
// codes (%i, %c, %k, %d, %D, %n, %N, %v, %m) are dropped and any other percent
// sequence is kept. An argument that becomes empty after dropping field codes
// is removed. If the result has no file slot, one is appended at the end.
// Returns false for an unterminated quote, an empty program or a program that
// contains a file slot. On failure argv is left unchanged.
bool splitDesktopExec(const std::string& exec, std::vector<ExecArgument>& argv);

// Expands a parsed Exec template with the file path.
std::vector<std::string> expandDesktopExec(const std::vector<ExecArgument>& argv, const std::string& filePath);

// Parses and expands Exec in one step. On failure argv is left unchanged.
bool expandDesktopExec(const std::string& exec, const std::string& filePath, std::vector<std::string>& argv);

// Extensions (".pdf") for a document MIME type an app may claim with
// MimeType=. Empty if Files doesn't map that type. Case-insensitive.
std::vector<std::string> extensionsForMimeType(const std::string& mime);

}  // namespace files
