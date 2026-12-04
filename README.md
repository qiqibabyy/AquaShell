<p align="center">
  <img src="assets/AquaShell.png" alt="AquaShell Logo" width="88" height="88" />
</p>

<h1 align="center">AquaShell</h1>

<p align="center">
  <strong>A lightweight, native macOS-style desktop shell for Windows 10 / 11</strong>
</p>

<p align="center">
  <a href="https://github.com/qiqibabyy/AquaShell/actions/workflows/ci.yml"><img src="https://github.com/qiqibabyy/AquaShell/actions/workflows/ci.yml/badge.svg" alt="Windows CI" /></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/License-PolyForm%20Noncommercial%201.0.0-orange.svg" alt="License: PolyForm Noncommercial 1.0.0" /></a>
  <img src="https://img.shields.io/badge/Platform-Windows%2010%20%2F%2011%20(x64)-0078D4.svg" alt="Platform: Windows 10/11 x64" />
  <img src="https://img.shields.io/badge/Built%20with-Zig%20%2B%20C17%2FC%2B%2B17%20%2B%20Win32-F7A41D.svg" alt="Built with Zig + C17/C++17 + Win32" />
</p>

<p align="center">
  <strong>English</strong> · <a href="README.zh-CN.md">简体中文</a>
</p>

---

**AquaShell** brings a cohesive, native macOS-inspired desktop experience to Windows 10 and 11 — integrating a **Dock, Top Menu Bar, System Tray & Control Center, Calendar Popover, Launchpad, Spotlight Search, Quick Look (Spacebar Preview), Native Notes, One-Click Installer, and In-App Live Updates**.

Built natively in **Zig + C17 / C++17 + Win32 / Direct2D / DirectWrite / DirectComposition / WIC** with **zero `.NET`, Electron, or third-party runtime dependencies**. The one-click installer is only **~1.05 MB**, runs under standard user privileges (`asInvoker`), supports per-monitor mixed DPI (`PerMonitorV2`), and automatically yields to fullscreen games and presentations.

---

## Feature Showcase

### Appearance, Materials & Live Preview (Light & Dark)
Switch between **macOS Classic, Liquid Glass, Acrylic, Windows 11, Minimal Transparent, and Pure Black** presets with real-time desktop wallpaper preview across both Light and Dark themes.

<table>
  <tr>
    <td align="center" width="50%">
      <img src="screenshots/settings-appearance.png" alt="AquaShell Appearance Settings (Light)" />
      <br /><sub><b>Light Mode — Live Menu Bar &amp; Dock Material Preview</b></sub>
    </td>
    <td align="center" width="50%">
      <img src="screenshots/settings-appearance-dark.png" alt="AquaShell Appearance Settings (Dark)" />
      <br /><sub><b>Dark Mode — Built-in Presets &amp; Liquid Glass</b></sub>
    </td>
  </tr>
</table>

### Quick Look (macOS-Style Spacebar Preview)
Select any file on the Desktop or in File Explorer and press **`Space`** for an instant floating preview without stealing focus. Use arrow keys to step through adjacent files seamlessly.

<table>
  <tr>
    <td align="center" width="50%">
      <img src="screenshots/quick-look-code.png" alt="Quick Look Code Syntax Highlighting" />
      <br /><sub><b>Multi-Language Syntax Highlighting &amp; Line Gutter</b></sub>
    </td>
    <td align="center" width="50%">
      <img src="screenshots/quick-look-markdown.png" alt="Quick Look Rendered Markdown" />
      <br /><sub><b>Rich Markdown Rendering with One-Click Source Toggle</b></sub>
    </td>
  </tr>
</table>

### Dock Customization & Native Notes
Fine-tune Dock icon size, smooth magnification, edge placement (`Bottom / Left / Right`), auto-hide, and macOS-style right-aligned desktop icons — paired with native **Mac Notes** and **Stickies**.

<table>
  <tr>
    <td align="center" width="50%">
      <img src="screenshots/settings-dock.png" alt="AquaShell Dock Settings" />
      <br /><sub><b>Dock Size, Magnification, Position &amp; Desktop Icon Alignment</b></sub>
    </td>
    <td align="center" width="50%">
      <img src="screenshots/notes.png" alt="AquaShell Native Notes" />
      <br /><sub><b>Native Mac-Style Notes with Folders, Checklists &amp; Stickies</b></sub>
    </td>
  </tr>
</table>

### One-Click Installer, In-App Live Updates & Calendar Popover
Zero-admin native installer with built-in SHA-256 verified **in-app live updates**, plus a crisp native monthly Calendar popover from the Menu Bar clock.

<table>
  <tr>
    <td align="center" width="38%">
      <img src="screenshots/installer.png" alt="AquaShell One-Click Installer" />
      <br /><sub><b>One-Click Native Installer (~1.05 MB, No Admin)</b></sub>
    </td>
    <td align="center" width="42%">
      <img src="screenshots/settings-about.png" alt="AquaShell In-App Software Update" />
      <br /><sub><b>In-App Live Software Updates &amp; About</b></sub>
    </td>
    <td align="center" width="20%">
      <img src="screenshots/calendar.png" alt="AquaShell Calendar Popover" />
      <br /><sub><b>Menu Bar Calendar</b></sub>
    </td>
  </tr>
</table>

---

## Key Features

- **Dock**
  - Dock freely to the **Bottom, Left, or Right** edge with automatic desktop-icon avoidance and optional macOS-style right-aligned desktop icons;
  - Smooth parabolic icon magnification, auto-hide, drag-to-reorder, and drag-and-drop pinning for apps, files, and folders;
  - Drag files onto the Dock Recycle Bin or pinned folders, stacked folder popovers, and custom folder icon tinting;
  - Windows Jump Lists, unread notification badges, click-to-minimize active windows, and GPU window transition effects (Scale / Genie / Fade).
- **Top Menu Bar, System Tray & Control Center**
  - Docked and floating layouts with rich surface materials (**Solid / Translucent / Blur / Acrylic / Liquid Glass** with rounded HostBackdrop blur);
  - System tray integration with drag-to-reorder, collapsible overflow drawer, live badge sync, and right-click Task Manager shortcut;
  - Native **Control Center** (Wi-Fi networks, Bluetooth, Do Not Disturb, Battery, Input Method, and customizable module ordering) and **Calendar** popover.
- **Quick Look (Spacebar Preview)**
  - **Images & Animations**: Static images (with EXIF orientation), animated GIF playback, transparency checkerboard, 25%–800% zoom, pan, 90° rotation, and copy-image;
  - **Native Audio & Video**: Hardware-accelerated Windows Media Foundation playback for `.mp3`, `.wav`, `.flac`, `.m4a`, `.mp4`, `.mkv`, `.mov`, `.webm`, etc., with transport scrubber, mute, and live audio level visualizer;
  - **Word / Office & PDF**: Native decoding for `.doc`, `.docx`, `.rtf`, `.wps`, `.xlsx`, and `.pptx`, plus automatic native Office layout via Windows `IPreviewHandler` (loaded through a read-only memory stream so original files are never locked, with one-click **Original Layout / Plain Text** toggle); crisp out-of-process PDF page rendering;
  - **Code, Markdown & Tables**: Multi-language syntax highlighting with line numbers, rendered/source Markdown toggle, and native CSV/TSV/Excel grid viewer;
  - **Folders, Archives, Fonts & Info Cards**: Folder drill-down navigation, in-memory ZIP entry preview (without extracting to disk), `.ttf`/`.otf`/`.ttc` live font specimens, and high-res thumbnail info cards.
- **Launchpad, Spotlight & Native Notes**
  - **Launchpad**: Full-screen app grid with instant Chinese Pinyin (initials & full) and English filtering, plus desktop shortcut & folder organization;
  - **Spotlight**: Instant local app launcher, file index search, notes search, and built-in live calculator;
  - **Native Notes**: Dual **Mac Notes** and **Desktop Stickies** modes with folders, always-on-top pinning, paper color themes, and automatic persistence.
- **One-Click Installer & In-App Live Updates**
  - Self-contained native installer (`AquaShell-Setup-v*-win64.exe`, ~1.05 MB) installing under `%LOCALAPPDATA%\Programs\AquaShell\` with Start Menu/Desktop shortcuts, optional autostart, and standard Windows Uninstall registration — no UAC admin prompt required;
  - Automatic background update checks + manual check from **Top-Left Menu → Check for Updates…** or **Settings → About → Software Update**; verifies `.sha256` via Windows CNG (`BCrypt`) and performs a seamless silent in-place upgrade and relaunch.
- **Fullscreen Avoidance, Multi-Monitor & Crash Watchdog**
  - Per-monitor fullscreen detection (exclusive fullscreen games, borderless fullscreen, `F11` browsers/presentations) automatically yields topmost/AppBar state and restores cleanly 300 ms after exit;
  - Ultra-lightweight out-of-process watchdog (`--watchdog`, ~1.2 MB RAM) guarantees automatic Windows Taskbar restoration if the main process terminates unexpectedly, alongside compact MiniDump crash diagnostics.

---

## Quick Start

### Option 1: One-Click Installer (Recommended)

1. Download `AquaShell-Setup-v*-win64.exe` (~**1.05 MB**, no admin rights required) from the **[Releases](https://github.com/qiqibabyy/AquaShell/releases)** page;
2. Double-click to run and click **Install** — AquaShell installs cleanly to `%LOCALAPPDATA%\Programs\AquaShell\` with Start Menu/Desktop shortcuts, optional autostart, and standard Windows Add/Remove Programs uninstallation;
3. Stay up to date effortlessly via **Top-Left Menu → Check for Updates…** or **Settings → About → Software Update** (automatic SHA-256 verification and silent hot-upgrade).

### Option 2: Portable Edition

1. Download `AquaShell-v*-win64-portable.zip` (~**0.97 MB**) and extract it anywhere;
2. Run `AquaShell.exe` directly — in-app live updates work in portable mode as well.

### Option 3: Build from Source

Prerequisites: Windows 10 / 11 (x64) + **Zig 0.15.2+** (no `.NET SDK` or Visual Studio required).

```powershell
# Build native executable (default ReleaseSafe; copies assets/ and AquaShell-Recover.bat to zig-out/bin/)
zig build

# Build with ReleaseFast optimizations
zig build -Doptimize=ReleaseFast

# Build and launch AquaShell
zig build run

# Run all headless unit tests (120 tests)
zig build test --summary all

# Run end-to-end rendering, DPI, fullscreen avoidance, Quick Look, and 1000-cycle zero-leak selftests
zig build selftest

# Package Portable ZIP + One-Click Setup EXE + SHA-256 checksums into dist/
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\Package-Portable.ps1
```

---

## Quick Look Shortcuts

| Key | Action |
| --- | --- |
| `Space` / `Esc` | Open / close Quick Look preview |
| `↑` `↓` `←` `→` | Step through adjacent files in Desktop or File Explorer with live preview updates |
| `Enter` | Open current file in its default application and close preview |
| `PageUp` / `PageDown` / `Home` / `End` | Navigate PDF pages, code/text documents, or directory entries |
| `+` / `-` / `0` or `Ctrl + Wheel` | Zoom in, zoom out, fit-to-window, or toggle 100% scale (Images / PDF) |
| `R` | Rotate image 90° clockwise |
| `P` | Play / pause audio, video, or animated GIF |
| `F` / Double-click title bar | Toggle fullscreen focus mode |
| `Backspace` | Navigate back while drilling into folders or ZIP archives |

> Quick Look and all other global hotkeys can be customized in **Settings → General → Hotkeys**.

---

## CLI Options & Emergency Recovery

```powershell
# Gracefully exit a running AquaShell instance and restore the Windows Taskbar
Start-Process .\zig-out\bin\AquaShell.exe -ArgumentList '--quit' -Wait

# Emergency Taskbar recovery if the process was forcefully terminated (optionally append --restart-explorer)
Start-Process .\zig-out\bin\AquaShell.exe -ArgumentList '--recover' -Wait
```

You can also double-click `AquaShell-Recover.bat` in the installation/portable directory to restore the Windows Taskbar immediately.

Additional flags:
- `--selftest`: Run the full end-to-end self-test suite;
- `--selftest-quick-look`: Run the Quick Look panel self-test;
- `--selftest-notes`: Run the Native Notes self-test;
- `--autostart`: Silent startup mode for Windows login autostart.

---

## Project Structure

```text
.
├── assets/                 # Application icons, menu icons, and Pinyin table (pinyin.bin)
├── screenshots/            # Showcase screenshots for documentation (not bundled in release binaries)
├── build.zig               # Zig 0.15 build graph, unit tests, and Setup EXE builder
├── licenses/               # Third-party open-source license notices
├── scripts/
│   ├── AquaShell-Recover.bat     # One-click Windows Taskbar emergency recovery script
│   ├── Measure-Performance.ps1   # Performance and long-run stability benchmark script
│   └── Package-Portable.ps1      # Portable ZIP, Setup EXE, and SHA-256 release packager
├── src/
│   ├── apps/               # App catalog, icon cache, Jump Lists, window tracker, drag-and-drop
│   ├── core/               # Config store, sanitized logging, crash dumps, recovery, watchdog, updater
│   ├── installer/          # Native one-click Setup EXE, silent in-place updater, and uninstaller
│   ├── native/             # Entry point, manifest, and Win32 resource definitions
│   ├── panels/             # Control Center, Calendar, Launchpad, Spotlight, Notes, Quick Look, Settings
│   ├── render/             # Direct2D / DirectWrite / DirectComposition / GPU transition renderer
│   ├── search/             # Pinyin matcher, file indexer, and calculator
│   ├── shell/              # AppBar, desktop icon manager, tray host, fullscreen detector, hotkeys
│   ├── status/             # Menu bar status, Wi-Fi, Bluetooth, and input method controllers
│   └── ui/                 # Dock view, Menu Bar view, popup menus, and glass material resolver
├── tests/                  # Unit tests covering core, updater, Dock, search, tray, settings, Notes, Quick Look
└── tools/PinyinTableGen/   # Offline generator for assets/pinyin.bin
```

---

## Local Data Locations

| Data | Path |
| --- | --- |
| User Configuration | `%APPDATA%\AquaShell\config.json` (atomic writes, corrupt auto-backup, live reload) |
| Logs & Crash MiniDumps | `%LOCALAPPDATA%\AquaShell\logs\` (daily rotation, user-path redaction) |
| Icon Cache | `%LOCALAPPDATA%\AquaShell\icon-cache\` |
| Taskbar State Snapshot | `%LOCALAPPDATA%\AquaShell\taskbar-state.json` |

---

## License & Legal Notice

This project is licensed under the **[PolyForm Noncommercial License 1.0.0](LICENSE)**:
- **Permitted**: Personal use, learning, research, and non-commercial redistribution;
- **Strictly Prohibited**: Any commercial use, commercial bundling, resale, or revenue-generating deployment. For commercial licensing inquiries, please contact the author.
- Third-party Pinyin dictionary attribution is located in [licenses/](licenses/).

AquaShell is an independent open-source project and is **not affiliated with, endorsed by, or sponsored by Apple Inc.** `macOS`, `Mac`, and `Apple` are trademarks of Apple Inc. AquaShell does not ship any proprietary Apple fonts, icons, or system components.
