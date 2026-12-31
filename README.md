# CardputerZero Files

File browser and preview app for M5Stack CardputerZero.

## Features

- Browse folders with animated file menu and long-name scrolling
- Copy, cut, paste, rename, delete, and inspect file metadata
- Browse mounted removable drives and safely eject them from Places
- Preview text files with CJK-capable Noto Sans fonts and scroll progress
- Preview images with pan, zoom, counter-clockwise rotation, fullscreen, and GIF support
- Play audio files with seek and 1x/2x/5x speed controls
- Play video files fullscreen through `ffmpeg` on the device framebuffer
- Open files in other installed APPLaunch apps that declare the file type
- Fall back to an info preview for unsupported file types

## Dependencies

Run the bootstrap script once after cloning this repository:

```bash
./bootstrap.sh
```

It creates `.venv/`, installs the Python build tools, fetches dependencies from
`repos.json`, and keeps all third-party source under `dependencies/`.

System packages expected by the build:

- CMake and a C/C++ compiler
- SDL2 development files for `FILES_USE_SDL=ON`
- `python3-venv` so `bootstrap.sh` can create `.venv/`
- `aarch64-linux-gnu-gcc/g++` for cross-building the CardputerZero package
- `ffmpeg` on the target device for video preview playback
- `udisks2` on the target device for ejecting mounted removable drives

On macOS, install the desktop build tools with Homebrew:

```bash
brew install cmake pkg-config sdl2
```

macOS supports the SDL desktop build only. Device framebuffer and Debian
packaging are Linux/CardputerZero targets.

Project dependencies pulled from `repos.json`:

- `lvgl`
- `spdlog`
- `smooth_ui_toolkit`
- `miniaudio`

Image asset conversion runs during build and uses LVGL's Python converter. If
the converter dependencies are missing, install them in your Python environment:

```bash
./.venv/bin/python -m pip install pypng lz4 Pillow
```

Font conversion is not part of the normal build. To regenerate the checked-in
fonts, run the following from the repository root after bootstrapping dependencies.

```bash
npm install -g lv_font_conv@1.5.3
python3 src/assets/convert_fonts.py
```

Files uses Noto Sans SemiBold for 12 px and 14 px UI text, with Noto Sans SC
and JP SemiBold for CJK coverage. It uses Noto Sans Mono SemiBold for
monospaced text and Montserrat Medium 14 px for the LVGL default.
The Noto builds supplement the missing Latin glyphs with
[Noto Sans SemiBold](https://github.com/notofonts/noto-fonts/blob/ffebf8c1ee449e544955a7e813c54f9b73848eac/hinted/ttf/NotoSans/NotoSans-SemiBold.ttf).
The Montserrat build uses the same source and Font Awesome 5 symbols as LVGL.
The generated fonts cover U+00A0–U+017F. The upstream license notices are in
[`src/assets/fonts/NotoSans`](src/assets/fonts/NotoSans) and
[`src/assets/fonts/Montserrat`](src/assets/fonts/Montserrat).

## Build

For Linux SDL testing:

```bash
cmake -S . -B build/sdl -DFILES_USE_SDL=ON
cmake --build build/sdl -j8
```

For macOS SDL testing:

```bash
cmake -S . -B build/macos-sdl -DFILES_USE_SDL=ON
cmake --build build/macos-sdl -j8
```

For CardputerZero framebuffer build:

```bash
cmake -S . -B build/cp0 -DFILES_USE_SDL=OFF
cmake --build build/cp0 -j8
```

For cross build from x86 Linux with the GNU aarch64 toolchain:

```bash
cmake -S . -B build/cp0 \
  -DFILES_USE_SDL=OFF \
  -DCMAKE_TOOLCHAIN_FILE=cmake/aarch64-linux-gnu.cmake
cmake --build build/cp0 -j8
```

The output binary is `dist/M5CardputerZero-Files`.

## Usage

Run the SDL build:

```bash
./dist/M5CardputerZero-Files
```

Without a mounted removable drive, SDL builds start in `$HOME`; packaged CardputerZero
launches also start in `$HOME`. Override the initial folder with:

```bash
FILES_START_DIR=/path/to/folder ./dist/M5CardputerZero-Files
```

On Linux, Files starts at **Places** instead of `$HOME` when a removable drive
is mounted and `FILES_START_DIR` is not set. An explicit `FILES_START_DIR`
always takes precedence over Places.

On hardware, `F`/`X`/`Z`/`C` are accepted as Up/Down/Left/Right.

Key controls:

- Browser page: Up/Down select, PgUp/PgDn page, Enter open, Tab action menu, Esc back
- Places: U open or choose a drive, E eject the selected drive, Hold Esc exit
- Action menu: Up/Down select, Enter confirm, Esc/Left/Tab close
- Open with: Up/Down select, Enter open once (`Just once`), Tab open and remember (`Always`), Esc/Left cancel
- Text preview: Up/Down scroll, PgUp/PgDn page, Esc or Left back
- Help: `Fn+H` on CardputerZero (`H` on desktop) opens the text help page; Esc or `Fn+H` closes it
- Image preview: arrows pan, `4` fullscreen, `5` zoom out, `7` zoom in, `8` rotate left, Esc back
- Audio preview: `5` back 10s, `6` play/pause, `7` forward 10s, `8` speed, Esc/Left back
- Video preview: Space pause/resume, Left/Right seek, Esc back

On Linux, Files shows mounted removable drives in **Places**; its available
space appears next to each drive above Home and File system. Files does not
mount drives itself, so the system must mount the drive first for example under
`/media/<user>`. You can reach Places with **Esc** or **Tab → Places**; from
`/`, Esc returns to Places. Hold **Esc** at Places to exit. When a drive appears
while Files is open, press **U** to open it; with
several drives connected, **U** opens Places with one drive selected. **E**
ejects the selected drive in Places or the current drive while browsing a
drive. To disconnect a drive, select it in Places and press **E**, or choose
**Tab → Eject** from inside the drive, then confirm. Files uses `udisksctl` to
unmount the drive and power off USB devices when safe.

Video preview uses `ffmpeg` directly on CardputerZero. Audio is sent to the
PulseAudio sink named by `FILES_VIDEO_PULSE_SINK`, or to `default` when unset.

An installed APPLaunch app can take over a file type by declaring it in its
`.desktop` entry under `/usr/share/APPLaunch/applications`:

```ini
[Desktop Entry]
Name=PDF Viewer
Exec=bin/czpdf
MimeType=application/pdf;
```

- `MimeType=` covers the document types Files maps: PDF, XPS/OXPS, EPUB, FB2,
  MOBI, CBZ, DjVu, DOCX/XLSX/PPTX and ODT/ODS/ODP.
- `X-Files-Extensions=.pdf;.xps;` claims extensions directly, including types
  Files previews itself.
- Every `%f`, `%F`, `%u` or `%U` field code in `Exec` is replaced by the file
  path, including inside an argument (for example `--file=%f`); `%%` is a
  literal `%`, recognized non-file field codes (`%i`, `%c`, `%k` and the
  deprecated ones) are dropped, and if there is no field code the path is
  appended as the last argument. The program is run
  directly without a shell, with `/usr/share/APPLaunch` (the parent of the
  applications folder) as its working directory. A relative `Exec` is resolved
  against that same folder. Files does not apply the launcher's `Exec`
  allowlist or shell-metacharacter policy: a non-absolute program is resolved
  against that folder (it is not searched on `PATH`; `..` and symlinks are not
  restricted), and shell metacharacters are passed literally because no shell
  is used. An entry without a `Name` uses its program path as the app name in
  chooser lists and log messages.
- Entries with `Hidden=true`/`Hidden=1`, `NoDisplay=true`, `Terminal=true`,
  a `Type` other than `Application`, no claimed extensions, an unusable
  `Exec`, a program that is not a regular executable file, or a `Name` over
  128 bytes / `Exec` over 512 bytes (or control/NUL characters) are skipped.
  When several entries claim the same extension, all usable entries are
  listed in `.desktop` filename order.
- Opening a file whose extension has usable handlers with no saved default
  shows an `Open with` chooser even if there is only one handler. The chooser
  lists every usable handler (in `.desktop` filename order) and
  `Built-in preview` last. `Enter` opens the highlighted choice once
  (`Just once`) without saving a default; `Tab` opens it and saves it as the
  default for that extension (`Always`); `Esc` or Left cancels. When no
  handler claims the extension, or a saved default is the built-in preview,
  Files opens the built-in preview directly; a saved app default opens that
  app directly. A saved default whose `.desktop` entry has disappeared or no
  longer claims the extension is ignored and treated as no default.
- Defaults are stored per extension in
  `$XDG_CONFIG_HOME/cardputer-files/open-with.conf` (or
  `$HOME/.config/cardputer-files/open-with.conf` when `XDG_CONFIG_HOME` is
  unset): one `.ext=desktop-filename` or `.ext=builtin` per line. The file is
  read when Files starts and rewritten atomically when a default changes;
  malformed lines are ignored. Limits: at most 64 KiB, 64 entries and 512
  bytes per line; keys are limited to 128 bytes and values to 255 bytes.
  Whitespace around keys and values is trimmed when the file is loaded, while
  saving a value with leading or trailing spaces (for example a `.desktop`
  filename starting with a space) is rejected. An unreadable, non-regular or
  oversized file is ignored as a whole and is not overwritten, so saving a
  default fails until the file is fixed; a fixed file is read on the next
  Files start. `FILES_OPEN_WITH_CONFIG` overrides the path for testing.
- The browser action menu (`Tab`) adds `Open with` for files with usable
  handlers and `Forget default` when the extension has a saved default.
  `Forget default` removes the saved default so the next open asks again.
  The chooser is also reachable from `Open with` even when one app exists.
- Files stops drawing and ignores the keyboard until the app exits, then
  returns to the file list. The app inherits Files's environment and sees
  `FILES_OPENED_FROM=1`; an app wrapped in `sudo` on the device may not receive
  that variable or file arguments (whether appended or substituted for a
  field code), because the device's `sudo` resets the environment and its
  rules allow only exact commands with no arguments.
- Files waits for and stops only the app process it started; processes the app
  starts itself are not tracked. Keep these apps single-process. On
  CardputerZero the app stays in Files's process group, so holding Esc on the
  launcher still stops both Files and the app.
- `FILES_KEYBOARD_GRAB=1` grabs the keyboard for Files, so the app and the
  launcher's hold-Esc handling receive no keys. It is off by default and the
  packaged launch does not set it.
- The folder is read each time a file is opened. `FILES_APPLICATIONS_DIR`
  points it somewhere else for testing (relative paths and trailing slashes
  are normalized).

Keyboard input debug logs can be enabled with:

```bash
FILES_KEYBOARD_DEBUG=1 ./dist/M5CardputerZero-Files
```

## Package

Build the cp0/CardputerZero Debian package:

```bash
./packaging/deb/package_deb.sh
```

The package script is device-targeted only. It always configures the framebuffer
build and produces an `arm64` APPLaunch package. The generated package depends
on `ffmpeg` for video preview playback and recommends `udisks2` for ejecting
mounted removable drives.

The generated package is written to `dist/`:

```text
dist/m5cardputerzero-files_1.0.4_m5stack1_arm64.deb
```

## Tests

```bash
cmake -S . -B build/sdl -DFILES_USE_SDL=ON -DBUILD_TESTING=ON
cmake --build build/sdl -j8
ctest --test-dir build/sdl --output-on-failure
sudo unshare --mount --propagation private ./tests/check_loop_mount.sh ./build/sdl/storage_package_tests
sudo unshare --mount --propagation private ./tests/check_loop_mount.sh ./build/sdl/storage_package_tests vfat
sudo ./tests/check_storage_hardening.sh ./build/sdl/files_hardening_probe
xvfb-run -a python3 tests/check_copy_ui.py ./dist/M5CardputerZero-Files
```

CTest covers the model, transfer and command runner tests; the CI workflow runs
it on Ubuntu. The loop test uses a temporary ext4 image by
default. Pass `vfat` to run the same copy and disconnection checks on FAT. The
storage hardening script uses a private mount namespace to cover
cross-filesystem moves and errors. The SDL Escape test requires Xvfb, libXtst,
and Pillow.
