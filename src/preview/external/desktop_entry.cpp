#include "preview/external/desktop_entry.hpp"

#include "models/file_type_registry.hpp"
#include <algorithm>
#include <cctype>
#include <utility>

namespace files {
namespace {

struct MimeExtension {
    const char* extension;
    const char* mime;
};

// Document types an installed app may claim through MimeType=. Types Files
// previews itself (images, audio, video, text) can still be claimed with an
// explicit X-Files-Extensions= entry.
constexpr MimeExtension kMimeExtensions[] = {
    {".pdf", "application/pdf"},
    {".xps", "application/oxps"},
    {".oxps", "application/oxps"},
    {".xps", "application/vnd.ms-xpsdocument"},
    {".epub", "application/epub+zip"},
    {".fb2", "application/x-fictionbook+xml"},
    {".mobi", "application/x-mobipocket-ebook"},
    {".cbz", "application/vnd.comicbook+zip"},
    {".djvu", "image/vnd.djvu"},
    {".docx", "application/vnd.openxmlformats-officedocument.wordprocessingml.document"},
    {".xlsx", "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet"},
    {".pptx", "application/vnd.openxmlformats-officedocument.presentationml.presentation"},
    {".odt", "application/vnd.oasis.opendocument.text"},
    {".ods", "application/vnd.oasis.opendocument.spreadsheet"},
    {".odp", "application/vnd.oasis.opendocument.presentation"},
};

std::string trim(const std::string& value)
{
    size_t begin = 0;
    size_t end   = value.size();
    while (begin < end && std::isspace(static_cast<unsigned char>(value[begin]))) {
        ++begin;
    }
    while (end > begin && std::isspace(static_cast<unsigned char>(value[end - 1]))) {
        --end;
    }
    return value.substr(begin, end - begin);
}

std::string lower(std::string value)
{
    std::transform(value.begin(), value.end(), value.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return value;
}

bool desktopBool(const std::string& value)
{
    return value == "1" || lower(value) == "true";
}

std::vector<std::string> splitList(const std::string& value)
{
    std::vector<std::string> out;
    std::string item;
    for (char c : value) {
        if (c == ';' || c == ',') {
            item = trim(item);
            if (!item.empty()) {
                out.push_back(item);
            }
            item.clear();
        } else {
            item.push_back(c);
        }
    }
    item = trim(item);
    if (!item.empty()) {
        out.push_back(item);
    }
    return out;
}

void addExtension(std::vector<std::string>& extensions, const std::string& extension)
{
    if (extension.empty() || extension == ".") {
        return;
    }
    if (std::find(extensions.begin(), extensions.end(), extension) == extensions.end()) {
        extensions.push_back(extension);
    }
}

bool fileCode(char c)
{
    return c == 'f' || c == 'F' || c == 'u' || c == 'U';
}

bool droppedFieldCode(char c)
{
    switch (c) {
        case 'i':
        case 'c':
        case 'k':
        case 'd':
        case 'D':
        case 'n':
        case 'N':
        case 'v':
        case 'm':
            return true;
        default:
            return false;
    }
}

ExecArgument makeArgument(const std::string& token)
{
    ExecArgument arg;
    std::string literal;
    const auto flushLiteral = [&]() {
        if (!literal.empty()) {
            arg.parts.push_back(ExecArgument::Part{false, literal});
            literal.clear();
        }
    };
    for (size_t i = 0; i < token.size();) {
        const char c = token[i];
        if (c == '%' && i + 1 < token.size()) {
            const char next = token[i + 1];
            if (next == '%') {
                literal.push_back('%');
                i += 2;
                continue;
            }
            if (fileCode(next)) {
                flushLiteral();
                arg.parts.push_back(ExecArgument::Part{true, {}});
                i += 2;
                continue;
            }
            if (droppedFieldCode(next)) {
                i += 2;
                continue;
            }
            literal.push_back('%');
            ++i;
            continue;
        }
        literal.push_back(c);
        ++i;
    }
    flushLiteral();
    if (token.empty()) {
        arg.parts.push_back(ExecArgument::Part{false, {}});
    }
    return arg;
}

bool hasFilePart(const ExecArgument& arg)
{
    return std::any_of(arg.parts.begin(), arg.parts.end(), [](const ExecArgument::Part& part) { return part.file; });
}

bool isSingleTextPart(const ExecArgument& arg, const std::string& text)
{
    return arg.parts.size() == 1 && !arg.parts[0].file && arg.parts[0].text == text;
}

std::string expandArgument(const ExecArgument& arg, const std::string& filePath)
{
    std::string out;
    for (const ExecArgument::Part& part : arg.parts) {
        out += part.file ? filePath : part.text;
    }
    return out;
}

}  // namespace

std::vector<std::string> extensionsForMimeType(const std::string& mime)
{
    const std::string key = lower(trim(mime));
    std::vector<std::string> out;
    for (const MimeExtension& known : kMimeExtensions) {
        if (key == known.mime) {
            addExtension(out, known.extension);
        }
    }
    return out;
}

bool splitDesktopExec(const std::string& exec, std::vector<ExecArgument>& argv)
{
    std::vector<std::string> tokens;
    std::string token;
    bool inToken = false;
    bool quoted  = false;
    for (size_t i = 0; i < exec.size(); ++i) {
        const char c = exec[i];
        if (quoted) {
            if (c == '\\' && i + 1 < exec.size()) {
                token.push_back(exec[++i]);
            } else if (c == '"') {
                quoted = false;
            } else {
                token.push_back(c);
            }
            continue;
        }
        if (c == '"') {
            quoted  = true;
            inToken = true;
        } else if (std::isspace(static_cast<unsigned char>(c))) {
            if (inToken) {
                tokens.push_back(token);
                token.clear();
                inToken = false;
            }
        } else {
            token.push_back(c);
            inToken = true;
        }
    }
    if (quoted) {
        return false;
    }
    if (inToken) {
        tokens.push_back(token);
    }

    std::vector<ExecArgument> out;
    bool hasFileCode = false;
    for (const std::string& token : tokens) {
        ExecArgument arg = makeArgument(token);
        if (arg.parts.empty()) {
            continue;
        }
        hasFileCode = hasFileCode || hasFilePart(arg);
        out.push_back(std::move(arg));
    }
    if (out.empty() || hasFilePart(out.front()) || isSingleTextPart(out.front(), "")) {
        return false;
    }
    if (!hasFileCode) {
        ExecArgument file;
        file.parts.push_back(ExecArgument::Part{true, {}});
        out.push_back(std::move(file));
    }
    argv = std::move(out);
    return true;
}

std::vector<std::string> expandDesktopExec(const std::vector<ExecArgument>& argv, const std::string& filePath)
{
    std::vector<std::string> out;
    out.reserve(argv.size());
    for (const ExecArgument& arg : argv) {
        out.push_back(expandArgument(arg, filePath));
    }
    return out;
}

bool expandDesktopExec(const std::string& exec, const std::string& filePath, std::vector<std::string>& argv)
{
    std::vector<ExecArgument> parsed;
    if (!splitDesktopExec(exec, parsed)) {
        return false;
    }
    argv = expandDesktopExec(parsed, filePath);
    return true;
}

bool parseDesktopEntry(std::istream& in, DesktopEntry& entry)
{
    if (!in) {
        return false;
    }
    bool inEntry = false;
    std::string line;
    while (std::getline(in, line)) {
        line = trim(line);
        if (line.empty() || line[0] == '#') {
            continue;
        }
        if (line[0] == '[') {
            inEntry = line == "[Desktop Entry]";
            continue;
        }
        if (!inEntry) {
            continue;
        }
        const size_t eq = line.find('=');
        if (eq == std::string::npos) {
            continue;
        }
        const std::string key   = trim(line.substr(0, eq));
        const std::string value = trim(line.substr(eq + 1));
        if (key == "Name") {
            entry.name = value;
        } else if (key == "Exec") {
            entry.exec = value;
        } else if (key == "Type") {
            entry.application = value == "Application";
        } else if (key == "Hidden") {
            entry.hidden = entry.hidden || desktopBool(value);
        } else if (key == "NoDisplay") {
            entry.no_display = entry.no_display || desktopBool(value);
        } else if (key == "Terminal") {
            entry.terminal = desktopBool(value);
        } else if (key == "MimeType") {
            for (const std::string& mime : splitList(value)) {
                for (const std::string& extension : extensionsForMimeType(mime)) {
                    addExtension(entry.extensions, extension);
                }
            }
        } else if (key == "X-Files-Extensions") {
            for (const std::string& extension : splitList(value)) {
                addExtension(entry.extensions, normalizedExtension(extension));
            }
        }
    }
    return true;
}

}  // namespace files
