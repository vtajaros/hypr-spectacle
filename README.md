<div align="center">
  <img src="logo.png" alt="hypr-spectacle Logo" width="96" />
  <h1>hypr-spectacle</h1>
  <p><strong>Native Hyprland port of KDE Spectacle — full screenshot, region overlay, screen recording, PipeWire audio, OCR, annotation, and QR workflows without KWin.</strong></p>

  <p>
    <img src="https://img.shields.io/badge/Spectacle-6.8.80%20(49128ee5)-1D99F3.svg?style=flat-square&logo=kde&logoColor=white" alt="KDE Spectacle 6.8.80" />
    <img src="https://img.shields.io/badge/C%2B%2B-23-00599C.svg?style=flat-square&logo=cplusplus&logoColor=white" alt="C++23" />
    <img src="https://img.shields.io/badge/Qt-6.11%2B%20%2F%20KF6%206.30%2B-41CD52.svg?style=flat-square&logo=qt&logoColor=white" alt="Qt 6.11+ / KF6 6.30+" />
    <img src="https://img.shields.io/badge/Wayland-Hyprland-1793D1.svg?style=flat-square&logo=archlinux&logoColor=white" alt="Hyprland" />
    <img src="https://img.shields.io/badge/License-GPL--2.0%20%2F%20LGPL--2.0-2ECC71.svg?style=flat-square" alt="GPL-2.0 / LGPL-2.0" />
  </p>

  <p>
    <a href="#supported-features-on-hyprland">Features</a> •
    <a href="#architecture--changes-over-upstream">Architecture</a> •
    <a href="#dependencies--building">Build</a> •
    <a href="#hyprland-session-setup">Hyprland Setup</a> •
    <a href="#known-limitations">Limitations</a> •
    <a href="#upstream--license">Upstream &amp; License</a>
  </p>
</div>

---

**`hypr-spectacle`** is a native [Hyprland](https://hyprland.org/) port of [KDE Spectacle](https://apps.kde.org/spectacle/) on branch `hyprland-backend`, synced with upstream KDE Spectacle `6.8.80` (commit `49128ee5`, including QML component preloading `de1dddaa`).

Instead of requiring KWin's private D-Bus and Wayland protocols (`org.kde.KWin.ScreenShot2` and `zkde_screencast_unstable_v1`), `hypr-spectacle` implements native Hyprland image and video platform backends alongside `LayerShellQt` overlays, fractional-DPR crisp rendering, unified `wl-copy` text clipboard persistence, OCR, and desktop-integration fixes so Spectacle's complete workflow runs natively on Hyprland with zero new shared-library dependencies.

| Pillar | What It Does |
|---|---|
| **Native Hyprland Image Backend** | Captures full screen, scaled HiDPI composites, current monitor, active window, window under cursor, and rectangular regions via `hyprctl -j` + `grim`. |
| **Screen Recording &amp; PipeWire Audio** | Records Screen, Region, or Window to **MP4/H.264**, **WebM/VP9**, **WebP**, or **GIF** via `wf-recorder` (+ `ffmpeg`), with PipeWire/PulseAudio source selection, tray stop, and `--stop-recording`. |
| **LayerShell Overlay &amp; Crisp Fractional DPR** | Renders region selection on `LayerShellQt::LayerOverlay` (`spectacle-region`) with DPR-rounded toolbars and crisp non-blurred text on fractional scales. |
| **OCR, Annotations &amp; QR Scanning** | Built-in Tesseract text extraction, full annotation/blur/pixelate editor (`-E`), and automatic `Prison`/`ZXing` QR &amp; barcode scanning. |
| **Unified Clipboard &amp; Desktop Integration** | Persists OCR text and copied file paths via `wl-copy`, sends recording `CopyPath` notifications, and populates GTK/Thunar places in Save As dialogs. |

---

## Supported Features on Hyprland

| Feature | Status | Details |
| :--- | :--- | :--- |
| **Full Screen (`-f`) &amp; Scaled (`-f --scaled`)** | Working | Multi-monitor compositing with proper DPR handling and 1× logical scaled export |
| **Current Screen (`-m`)** | Working | Detects the monitor under the cursor via `hyprctl -j cursorpos` |
| **Active Window (`-a`) &amp; Under Cursor (`-u`)** | Working | Captures exact window geometry via `hyprctl` + `grim -g` with title metadata |
| **Rectangular Region (`-r`)** | Working | Crisp 1:1 `LayerShellQt` `LayerOverlay` with smooth Hyprland fade-out and fractional-DPR text |
| **Background / Pointer / Delay (`-b`, `-p`, `-d`, `-o`, `-c`, `-C`)** | Working | Passes `-c` to `grim`, supports timed captures and headless saving/copying |
| **Screen Recording (`-R r`, `-R s`, `-R w`)** | Working | Records Region, Screen, or Window (static geometry) to MP4/H.264, WebM/VP9, WebP, or GIF via `wf-recorder` (+ `ffmpeg`) |
| **Recording Audio (System / Mic)** | Working | PipeWire/Pulse audio capture (`--audio=<source>`) with Settings source selector |
| **Stop Recording &amp; Notifications** | Working | Pulsing System Tray icon click, repeat record keybind, `--stop-recording`, and `CopyPath` alerts |
| **Extract Text (OCR)** | Working | Dynamic UI/Export submenu updates + `wl-copy` Wayland persistence + desktop popups |
| **Annotations &amp; Edit (`-E`)** | Working | Full annotation editor, blur/pixelate tools, color/font pickers |
| **QR Code Scanner** | Working | Automatic QR/barcode scanning via `Prison` / `ZXing` |
| **Export / Save As / Clipboard** | Working | Unified `wl-copy` text/path clipboard, GTK/Thunar Save As places, Open With, Print, `dunst` popups |

---

## Architecture &amp; Changes Over Upstream

```mermaid
flowchart LR
    subgraph Hyprland ["Hyprland & Wayland Session"]
        HCTL["hyprctl -j\nmonitors · cursorpos · clients"]
        GRIM["grim\nPPM Capture"]
        WFR["wf-recorder + ffmpeg + pactl\nMP4 · WebM · WebP · GIF + PipeWire Audio"]
        WLC["wl-copy\nPersistent Text Clipboard"]
        TRAY["StatusNotifier Tray\nQuickshell / Waybar · dunst"]
    end

    subgraph Core ["hypr-spectacle (Qt 6.11 / KF6 / C++23)"]
        LOAD["PlatformLoader.cpp\nAuto-detects HYPRLAND_INSTANCE_SIGNATURE"]
        IMG["ImagePlatformHyprland\nAllScreens · Current · Window · Region"]
        VID["VideoPlatformHyprland\nScreen · Region · Window · --stop-recording"]
        OVL["CaptureOverlay & RecordingView\nLayerShellQt LayerOverlay · dprRound"]
        OCR["OcrManager\nTesseract Async Init"]
        EXP["ExportManager\nwl-copy Helper · GTK/Thunar Places"]
    end

    LOAD --> IMG
    LOAD --> VID
    IMG <--> HCTL
    IMG <--> GRIM
    VID <--> HCTL
    VID <--> WFR
    OVL --> IMG
    OVL --> VID
    OCR --> EXP
    EXP --> WLC
    EXP --> TRAY
```

### 1. 🖼️ Hyprland Image Capture Backend
- **Files:** [`src/Platforms/ImagePlatformHyprland.h`](src/Platforms/ImagePlatformHyprland.h), [`src/Platforms/ImagePlatformHyprland.cpp`](src/Platforms/ImagePlatformHyprland.cpp), [`src/Platforms/PlatformLoader.cpp`](src/Platforms/PlatformLoader.cpp), [`src/Main.cpp`](src/Main.cpp), [`src/CMakeLists.txt`](src/CMakeLists.txt)
- Automatically selected on Wayland when `HYPRLAND_INSTANCE_SIGNATURE` is non-empty and both `hyprctl` and `grim` are in `PATH` (zero new shared-library dependencies).
- Implements `AllScreens`, `AllScreensScaled`, `CurrentScreen`, `ActiveWindow`, `WindowUnderCursor`, and `PerScreenImageNative` using async `hyprctl -j` queries (`monitors`, `cursorpos`, `activewindow`, `clients`) paired with `grim` (`-t ppm`, `-s <scale>`, `-g <geom>`, `-c` when pointer is enabled) and 10 s process timeouts.
- Composites multi-monitor captures using upstream's logical geometry, `devicePixelRatio`, and `ImageMetaData` (`logicalXY`, `screen`, `windowTitle`, `subGeometryList`) conventions, handles rotated outputs (`transform % 2 != 0`), updates `supportedGrabModes()` dynamically on `screenAdded`/`screenRemoved`, and downscales mixed/HiDPI composites to 1× logical pixels for `AllScreensScaled`.

### 2. 🎬 Hyprland Screen Recording Backend &amp; PipeWire Audio
- **Files:** [`src/Platforms/VideoPlatformHyprland.h`](src/Platforms/VideoPlatformHyprland.h), [`src/Platforms/VideoPlatformHyprland.cpp`](src/Platforms/VideoPlatformHyprland.cpp), [`src/Platforms/PlatformLoader.cpp`](src/Platforms/PlatformLoader.cpp), [`src/Gui/SettingsDialog/VideoAudioSourceComboBox.h`](src/Gui/SettingsDialog/VideoAudioSourceComboBox.h), [`src/Gui/SettingsDialog/VideoAudioSourceComboBox.cpp`](src/Gui/SettingsDialog/VideoAudioSourceComboBox.cpp), [`src/Gui/SettingsDialog/VideoSaveOptions.ui`](src/Gui/SettingsDialog/VideoSaveOptions.ui), [`src/Gui/SettingsDialog/VideoSaveOptionsPage.h`](src/Gui/SettingsDialog/VideoSaveOptionsPage.h), [`src/Gui/SettingsDialog/VideoSaveOptionsPage.cpp`](src/Gui/SettingsDialog/VideoSaveOptionsPage.cpp), [`src/Gui/SettingsDialog/spectacle.kcfg`](src/Gui/SettingsDialog/spectacle.kcfg), [`src/CommandLineOptions.h`](src/CommandLineOptions.h), [`src/SpectacleCore.cpp`](src/SpectacleCore.cpp)
- Automatically selected on Hyprland when `wf-recorder` and `hyprctl` are available; falls back cleanly to `VideoPlatformNull` with `"Install wf-recorder to enable screen recording on Hyprland."` when `wf-recorder` is missing.
- Supports `Screen` (`-o <monitor>`), `Region` (`-g <inner-even-rect>`), and `Window` (`-g <clamped-even-rect>`) recording to **MP4/H.264** (`-c libx264 -x yuv420p -p preset=veryfast`), **WebM/VP9** (`-c libvpx-vp9` + `libopus` audio), and—when `ffmpeg` is available—animated **WebP** (`libwebp_anim`) and **GIF** (two-pass palettegen/paletteuse transcode during `Rendering`).
- Delays recorder launch by 150 ms after hiding UI/selection toolbars so overlays do not appear in the first frame, and finalizes recordings cleanly via `SIGINT` (with a 5 s `SIGKILL` fallback).
- Adds a persistent `videoAudioSource` setting (`none`, `default-sink-monitor`, `default-source`, or any PipeWire/Pulse source from `pactl list short sources`) exposed via **Audio Source** in **Settings → Video Save Options** and kept in sync with **Options → Record system audio / Record microphone**.
- Adds `--stop-recording` to CLI options, handles idle `--stop-recording` without opening a window, toggles active recordings off on repeat `-R` calls, and keeps `m_recordingEventLoopLocker` held whenever Screen/Window recording hides windows.

### 3. 🪟 LayerShell Region Overlay &amp; Fractional-DPR Rendering
- **Files:** [`src/SpectacleCore.cpp`](src/SpectacleCore.cpp), [`src/Gui/CaptureOverlay.qml`](src/Gui/CaptureOverlay.qml), [`src/Gui/RecordingView.qml`](src/Gui/RecordingView.qml)
- Moves Hyprland region selection windows (`CaptureWindow`) onto `LayerShellQt::Window::LayerOverlay` with scope `"spectacle-region"`, all-edge anchors, `exclusiveZone = -1`, and exclusive keyboard interactivity (or `KeyboardInteractivityNone` for click-through video region recording outlines), preventing compositor `popin`/zoom shifts on open and wallpaper flashes on `Escape`.
- Applies `dprRound(...)` to toolbar positioning and enables offscreen `layer.enabled` only during active opacity animations (`opacity > 0 && opacity < 1`), keeping overlay and recording toolbar text razor-sharp on fractional-scale Wayland outputs.
- Preloads `CaptureOverlay.qml` / `ViewerPage.qml` via `preparePostGrabQml()` (from upstream `de1dddaa`) immediately when `doGrab()` starts so QML compilation overlaps with async `hyprctl` + `grim` capture.

### 4. 🔍 OCR, Unified `wl-copy` Clipboard &amp; Recording Notifications
- **Files:** [`src/ExportManager.h`](src/ExportManager.h), [`src/ExportManager.cpp`](src/ExportManager.cpp), [`src/OcrManager.cpp`](src/OcrManager.cpp), [`src/Gui/ExportMenu.cpp`](src/Gui/ExportMenu.cpp), [`src/Gui/InlineMessageModel.cpp`](src/Gui/InlineMessageModel.cpp), [`src/Gui/SettingsDialog/GeneralOptionsPage.cpp`](src/Gui/SettingsDialog/GeneralOptionsPage.cpp), [`src/SpectacleCore.cpp`](src/SpectacleCore.cpp)
- Unifies Hyprland text clipboard writes behind `ExportManager::copyTextToClipboard()` using `wl-copy` (with automatic fallback to `KSystemClipboard`) across OCR extraction, copied image/video file locations, and inline banner copy actions so copied text persists after Spectacle closes.
- Emits `OcrManager::statusChanged` when Tesseract finishes async initialization (even when `m_status` stays `Ready`), dynamically revealing **Extract Text** in the Viewer toolbar, **Export → Extract Text by Language**, and OCR language settings regardless of window open timing.
- Skips flashing the Viewer window open during region OCR when `closeAfterOcr=true`, holds `QEventLoopLocker` cleanly across empty/failed notifications, and adds `CopyPath` notification handling for saved screen recordings.

### 5. 📁 Save As Sidebar Places
- **Files:** [`src/ExportManager.cpp`](src/ExportManager.cpp)
- Populates Qt's `QFileDialog` sidebar for both image and video Save As dialogs from `$HOME`, `~/.config/user-dirs.dirs` (including custom `XDG_*_DIR` paths), and `~/.config/gtk-3.0/bookmarks` so Thunar/GTK places show up cleanly outside Plasma (`qt6ct`).

---

## Dependencies &amp; Building

### Runtime Dependencies

| Component | Packages / Binaries |
|---|---|
| **Required (Screenshots)** | `hyprctl` (Hyprland), `grim` |
| **Screen Recording** | `wf-recorder`, `pactl` (PipeWire/PulseAudio source selection), optional `ffmpeg` (for animated WebP &amp; GIF export), StatusNotifier tray host (`quickshell`, `waybar`, etc.) |
| **OCR &amp; Text Clipboard** | `tesseract` + language data (e.g. `tesseract-data-eng`), `wl-clipboard` (`wl-copy`) |
| **Notifications** | `org.freedesktop.Notifications` daemon (e.g. `dunst`, Quickshell notifications) |

### Build Requirements &amp; Instructions

Requires **CMake 3.16+**, **Ninja**, a **C++23** compiler, **Qt 6.11+**, **KF6 6.30+**, and **LayerShellQt**.

```bash
git clone -b hyprland-backend https://github.com/vtajaros/hypr-spectacle.git
cd hypr-spectacle
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
```

*(Use `-DCMAKE_BUILD_TYPE=Debug` for development; the compiled binary is written to `build/bin/spectacle`.)*

---

## Hyprland Session Setup

### 1. Wrapper Script (`~/.local/bin/spectacle-hypr`)

Screenshot keybinds should pass `--new-instance` (`-i`) so launching while another instance holds the clipboard/notification never exits early without opening the UI, while recording binds omit `-i` so the `KDBusService` unique instance handles start/stop toggles:

```bash
#!/usr/bin/env bash
SPECTACLE_HYPR_BIN="${SPECTACLE_HYPR_BIN:-/path/to/hypr-spectacle/build/bin/spectacle}"

use_new_instance=1
for arg in "$@"; do
    case "$arg" in
        -R|--record|--record=*|--stop-recording)
            use_new_instance=0
            break
            ;;
    esac
done

if [ "$use_new_instance" -eq 1 ]; then
    exec "$SPECTACLE_HYPR_BIN" -i "$@"
else
    exec "$SPECTACLE_HYPR_BIN" "$@"
fi
```

> **Note:** Do **not** set `QT_FONT_DPI` to resize fonts — Qt6 scales `QScreen::geometry()` by `QT_FONT_DPI / 96`, which zooms the fullscreen region overlay. Configure fonts via `qt6ct` or application font settings instead.

### 2. Window &amp; Layer Rules

Disable animations on Spectacle's windows and fade the `spectacle-region` layer surface cleanly:

**Hyprland 0.57+ Lua (`~/.config/hypr/hyprland.lua`):**
```lua
hl.windowrulev2('no_anim', 'class:^org\\.kde\\.spectacle$')
hl.layer_rule({ animation = "fade", match = { namespace = "^spectacle-region$" } })
```

**Classic `hyprland.conf` equivalent:**
```ini
windowrule = match:class ^(org\.kde\.spectacle)$, no_anim on
layerrule = animation fade, spectacle-region
```

### 3. Suggested Keybinds

Replace any existing keybind invoking system `/usr/bin/spectacle` with `spectacle-hypr`:

| Keybind | Action | Command |
| :--- | :--- | :--- |
| `Print` | Full screen screenshot | `spectacle-hypr -f` |
| `Shift+Print` | Current monitor screenshot | `spectacle-hypr -m` |
| `Alt+Print` | Active window screenshot | `spectacle-hypr -a` |
| `Ctrl+Alt+Print` | Window under cursor screenshot | `spectacle-hypr -u` |
| `Super+Shift+S` | Rectangular region screenshot | `spectacle-hypr -r` |
| `Super+Shift+R` | Region recording (start / toggle stop) | `spectacle-hypr -R r` |
| `Super+Ctrl+R` | Screen recording (start / toggle stop) | `spectacle-hypr -R s` |
| `Super+Alt+R` | Stop active recording | `spectacle-hypr --stop-recording` |

### 4. Notifications &amp; Clipboard Notes

- **OCR notifications:** Check `~/.config/spectacle.notifyrc` and ensure `[Event/ocrTextExtracted]` has `Action=Popup` (not `Action=`) so `"Text Extracted"` popups appear in your notification daemon.
- **Image clipboard persistence:** Extracted OCR text and copied file paths persist across exits via `wl-copy`. For screenshot *images* copied on capture (`Print` / **Copy Image**) to stay in the clipboard after Spectacle closes, run `wl-clip-persist --clipboard regular` (or `cliphist`) in your Hyprland session.

---

## Known Limitations

- **Window recording:** `wf-recorder` records a fixed geometry rectangle taken from the target window when recording starts and does not follow moved or resized windows.
- **Cursor visibility in recordings:** `wf-recorder` 0.6.0 always renders the mouse cursor (unchecking *Include mouse pointer* has no effect for recordings).
- **Capture flags:** Window captures ignore `--no-decoration`/`--no-shadow` (Hyprland renders its own decorations/shadows); `OnClick` (`-w`) shutter mode is unsupported.
- **Simultaneous audio sources:** `wf-recorder` records one audio source at a time (either system audio or microphone, not mixed simultaneously).

---

## Upstream &amp; License

Based on [KDE Spectacle](https://invent.kde.org/plasma/spectacle) `6.8.80` (upstream commit `49128ee5`). Licensed under `GPL-2.0-or-later` and `LGPL-2.0-or-later` — see [`LICENSES/`](LICENSES/).
