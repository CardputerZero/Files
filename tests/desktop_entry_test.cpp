#include "preview/external/desktop_entry.hpp"

#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace {

void require(bool condition, const char* message)
{
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(1);
    }
}

std::vector<std::string> expand(const std::string& exec, const std::string& path)
{
    std::vector<std::string> argv;
    require(files::expandDesktopExec(exec, path, argv), exec.c_str());
    return argv;
}

bool contains(const std::vector<std::string>& values, const std::string& value)
{
    return std::find(values.begin(), values.end(), value) != values.end();
}

files::DesktopEntry parse(const std::string& text)
{
    std::istringstream in(text);
    files::DesktopEntry entry;
    require(files::parseDesktopEntry(in, entry), "parse desktop entry");
    return entry;
}

}  // namespace

int main()
{
    using Args = std::vector<std::string>;
    const std::string file = "/home/pi/doc.pdf";

    // Exec splitting and field-code expansion
    require(expand("bin/czpdf", file) == Args({"bin/czpdf", file}), "path appended when no field code");
    require(expand("bin/viewer --page 1 %f", file) == Args({"bin/viewer", "--page", "1", file}), "%f kept in place");
    require(expand("bin/viewer %U --fit", file) == Args({"bin/viewer", file, "--fit"}),
            "%U becomes the file slot");
    require(expand("bin/viewer %f %F", file) == Args({"bin/viewer", file, file}),
            "every field code position gets the file");
    require(expand("bin/viewer --file=%f", file) == Args({"bin/viewer", "--file=" + file}),
            "field code inside an argument");
    require(expand("bin/viewer \"--file=%f\"", file) == Args({"bin/viewer", "--file=" + file}),
            "field code inside a quoted argument");
    require(expand("bin/viewer --copy=%f --also=%F", file) ==
                Args({"bin/viewer", "--copy=" + file, "--also=" + file}),
            "several embedded field codes");
    require(expand("bin/viewer %i %c %k %f", file) == Args({"bin/viewer", file}), "other field codes dropped");
    require(expand("bin/viewer %d %D %n %N %v %m %f", file) == Args({"bin/viewer", file}),
            "deprecated field codes dropped");
    require(expand("bin/viewer --title=%c", file) == Args({"bin/viewer", "--title=", file}),
            "embedded non-file field code dropped");
    require(expand("bin/viewer --label=100%%", file) == Args({"bin/viewer", "--label=100%", file}), "%% unescaped");
    require(expand("bin/viewer %%f", file) == Args({"bin/viewer", "%f", file}),
            "%%f is a literal percent-f, not a file code");
    require(expand("bin/viewer \"%%f\"", file) == Args({"bin/viewer", "%f", file}),
            "quoted %%f is a literal percent-f");
    require(expand("bin/viewer %", file) == Args({"bin/viewer", "%", file}), "trailing percent is literal");
    require(expand("bin/viewer --ratio=50%z", file) == Args({"bin/viewer", "--ratio=50%z", file}),
            "unknown percent sequence stays literal");
    require(expand("  \"/opt/My App/run\"  \"a \\\"b\\\"\"  ", file) == Args({"/opt/My App/run", "a \"b\"", file}),
            "quotes and escapes");
    require(expand("\"\"bin/x", file) == Args({"bin/x", file}), "empty quotes join the token");
    require(expand("bin/viewer \"\" %f", file) == Args({"bin/viewer", "", file}), "empty quoted argument kept");

    std::vector<std::string> argv = {"untouched"};
    require(!files::expandDesktopExec("", file, argv), "empty Exec");
    require(!files::expandDesktopExec("   ", file, argv), "blank Exec");
    require(!files::expandDesktopExec("%f", file, argv), "Exec without a program");
    require(!files::expandDesktopExec("\"bin/x", file, argv), "unterminated quote");
    require(!files::expandDesktopExec("\"\" %f", file, argv), "empty program");
    require(!files::expandDesktopExec("--file=%f %f", file, argv), "program cannot contain a file code");
    require(argv == Args({"untouched"}), "argv left alone on failure");

    std::vector<files::ExecArgument> template_argv;
    require(files::splitDesktopExec("bin/viewer --file=%f", template_argv), "split embedded field code");
    require(files::expandDesktopExec(template_argv, file) == Args({"bin/viewer", "--file=" + file}),
            "expand parsed template");

    // MimeType table
    require(files::extensionsForMimeType("application/pdf") == Args({".pdf"}), "pdf");
    require(files::extensionsForMimeType(" Application/PDF ") == Args({".pdf"}), "mime is case-insensitive");
    require(files::extensionsForMimeType("application/oxps") == Args({".xps", ".oxps"}), "oxps");
    require(files::extensionsForMimeType("application/epub+zip") == Args({".epub"}), "epub");
    require(files::extensionsForMimeType("image/vnd.djvu") == Args({".djvu"}), "djvu");
    require(files::extensionsForMimeType("image/png").empty(), "types Files previews itself are not mapped");
    require(files::extensionsForMimeType("").empty(), "empty mime");

    // Desktop entry parsing
    const files::DesktopEntry pdf = parse(
        "# comment\n"
        "[Desktop Entry]\n"
        "Name=PDF Viewer\n"
        "Exec=bin/czpdf\n"
        "Type=Application\n"
        "MimeType=application/pdf;application/x-unknown;application/oxps;\n"
        "X-Files-Extensions=PDF; .cbz ,txt\n"
        "\n"
        "[Desktop Action Other]\n"
        "Name=Ignored\n"
        "Exec=bin/other\n");
    require(pdf.name == "PDF Viewer", "Name");
    require(pdf.exec == "bin/czpdf", "Exec");
    require(pdf.application && !pdf.hidden && !pdf.no_display && !pdf.terminal, "Type and flags defaults");
    require(pdf.extensions == Args({".pdf", ".xps", ".oxps", ".cbz", ".txt"}),
            "extensions merged without duplicates");

    const files::DesktopEntry defaults = parse("[Desktop Entry]\nName=Viewer\nExec=bin/x\n");
    require(defaults.application && !defaults.hidden && !defaults.no_display && !defaults.terminal,
            "missing Type defaults to Application");

    const files::DesktopEntry hidden = parse("[Desktop Entry]\nHidden=True\nType=Link\nMimeType=\n");
    require(hidden.hidden, "Hidden=True");
    require(!hidden.application, "Type=Link");
    require(hidden.extensions.empty(), "empty MimeType");

    const files::DesktopEntry hidden_one = parse("[Desktop Entry]\nHidden=1\n");
    require(hidden_one.hidden, "Hidden=1");
    const files::DesktopEntry hidden_upper = parse("[Desktop Entry]\nHidden=TRUE\n");
    require(hidden_upper.hidden, "Hidden=TRUE");
    const files::DesktopEntry hidden_sticky = parse("[Desktop Entry]\nHidden=true\nHidden=false\n");
    require(hidden_sticky.hidden, "Hidden stays true after a later false");
    const files::DesktopEntry no_display = parse("[Desktop Entry]\nNoDisplay=true\n");
    require(no_display.no_display, "NoDisplay=true");
    const files::DesktopEntry no_display_one = parse("[Desktop Entry]\nNoDisplay=1\n");
    require(no_display_one.no_display, "NoDisplay=1");
    const files::DesktopEntry terminal = parse("[Desktop Entry]\nTerminal=true\n");
    require(terminal.terminal, "Terminal=true");
    const files::DesktopEntry terminal_one = parse("[Desktop Entry]\nTerminal=1\n");
    require(terminal_one.terminal, "Terminal=1");

    const files::DesktopEntry outside = parse("Exec=bin/x\nMimeType=application/pdf;\n");
    require(outside.exec.empty() && !contains(outside.extensions, ".pdf"), "keys outside [Desktop Entry] ignored");

    std::cout << "Desktop entry tests passed\n";
    return 0;
}
