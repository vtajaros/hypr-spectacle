# <img src="logo.png" width="48"/> hypr-spectacle

**`hypr-spectacle`** is a native [Hyprland](https://hyprland.org/) port of [KDE Spectacle](https://apps.kde.org/spectacle/), forked from upstream commit `fa533590` on branch `hyprland-backend`.

Instead of requiring KWin's private D-Bus/Wayland protocols (`org.kde.KWin.ScreenShot2` and `zkde_screencast_unstable_v1`), `hypr-spectacle` adds native Hyprland image and video platform backends alongside LayerShell, OCR, clipboard, and desktop-integration fixes so Spectacle's full workflow runs seamlessly on Hyprland.

---

## Supported Features on Hyprland

| Feature | Status | Details |
| :--- | :--- | :--- |
| **Full Screen (`-f`) & Scaled (`-f --scaled`)** | Working | Multi-monitor compositing with proper DPR handling and 1× scaled export |
| **Current Screen (`-m`)** | Working | Detects the monitor under the cursor via `hyprctl -j cursorpos` |
| **Active Window (`-a`) & Under Cursor (`-u`)** | Working | Captures exact window geometry via `hyprctl` + `grim -g` with title metadata |
| **Rectangular Region (`-r`)** | Working | Crisp 1:1 `LayerShellQt` `LayerOverlay` with smooth Hyprland fade-out |
| **Background / Pointer / Delay (`-b`, `-p`, `-d`, `-o`, `-c`, `-C`)** | Working | Passes `-c` to `grim`, supports timed captures and headless saving/copying |
| **Screen Recording (`-R r`, `-R s`, `-R w`)** | Working | Records Region, Screen, or Window (static geometry) to MP4/H.264 via `wf-recorder` |
| **Recording Audio (System / Mic)** | Working | PipeWire/Pulse audio capture (`--audio=<source>`) with Settings source selector |
| **Stop Recording Controls** | Working | Pulsing System Tray icon click, re-pressing the record keybind, or `--stop-recording` |
| **Extract Text (OCR)** | Working | Dynamic UI/Export submenu updates + `wl-copy` Wayland persistence + desktop popups |
| **Annotations & Edit (`-E`)** | Working | Full annotation editor, blur/pixelate tools, color/font pickers |
| **QR Code Scanner** | Working | Automatic QR/barcode scanning via `Prison` / `ZXing` |
| **Export / Save As / Notifications** | Working | GTK/Thunar places in Save As sidebar, Open With, Purpose Share, Print, `dunst` popups |

---

## Architecture & Changes Over Upstream

### 1. Hyprland Image Capture Backend
- **Files:** [`src/Platforms/ImagePlatformHyprland.h`](src/Platforms/ImagePlatformHyprland.h), [`src/Platforms/ImagePlatformHyprland.cpp`](src/Platforms/ImagePlatformHyprland.cpp), [`src/Platforms/PlatformLoader.cpp`](src/Platforms/PlatformLoader.cpp), [`src/Main.cpp`](src/Main.cpp), [`src/CMakeLists.txt`](src/CMakeLists.txt)
- Automatically selected on Wayland when `HYPRLAND_INSTANCE_SIGNATURE` is non-empty and both `hyprctl` and `grim` are in `PATH` (adds zero new shared-library dependencies).
- Implements `AllScreens`, `AllScreensScaled`, `CurrentScreen`, `ActiveWindow`, `WindowUnderCursor`, and `PerScreenImageNative` using async `hyprctl -j` queries (`monitors`, `cursorpos`, `activewindow`, `clients`) paired with `grim` (`-t ppm`, `-s <scale>`, `-g <geom>`, `-c` when pointer is enabled) and 10 s process timeouts.
- Composites multi-monitor captures using upstream's logical geometry, `devicePixelRatio`, and `ImageMetaData` (`logicalXY`, `screen`, `windowTitle`, `subGeometryList`) conventions, and downscales mixed/HiDPI composites to 1× logical pixels for `AllScreensScaled`.

### 2. Hyprland Screen Recording Backend & PipeWire Audio
- **Files:** [`src/Platforms/VideoPlatformHyprland.h`](src/Platforms/VideoPlatformHyprland.h), [`src/Platforms/VideoPlatformHyprland.cpp`](src/Platforms/VideoPlatformHyprland.cpp), [`src/Platforms/PlatformLoader.cpp`](src/Platforms/PlatformLoader.cpp), [`src/Gui/SettingsDialog/VideoAudioSourceComboBox.h`](src/Gui/SettingsDialog/VideoAudioSourceComboBox.h), [`src/Gui/SettingsDialog/VideoAudioSourceComboBox.cpp`](src/Gui/SettingsDialog/VideoAudioSourceComboBox.cpp), [`src/Gui/SettingsDialog/VideoSaveOptions.ui`](src/Gui/SettingsDialog/VideoSaveOptions.ui), [`src/Gui/SettingsDialog/VideoSaveOptionsPage.h`](src/Gui/SettingsDialog/VideoSaveOptionsPage.h), [`src/Gui/SettingsDialog/VideoSaveOptionsPage.cpp`](src/Gui/SettingsDialog/VideoSaveOptionsPage.cpp), [`src/Gui/SettingsDialog/spectacle.kcfg`](src/Gui/SettingsDialog/spectacle.kcfg), [`src/CommandLineOptions.h`](src/CommandLineOptions.h), [`src/SpectacleCore.cpp`](src/SpectacleCore.cpp)
- Automatically selected on Hyprland when `wf-recorder` and `hyprctl` are available; falls back cleanly to `VideoPlatformNull` with `"Install wf-recorder to enable screen recording on Hyprland."` when `wf-recorder` is missing.
- Supports `Screen` (`-o <monitor>`), `Region` (`-g <inner-even-rect>`), and `Window` (`-g <clamped-even-rect>`) recording to **MP4/H.264** (`-c libx264 -x yuv420p -p preset=veryfast`), normalizing upstream's `DefaultFormat` (`WebM_VP9`) to `MP4_H264`.
- Delays recorder launch by 150 ms after hiding UI/selection toolbars so overlays do not appear in the first frame, and finalizes MP4s cleanly via `SIGINT` (with a 5 s `SIGKILL` fallback).
- Adds a persistent `videoAudioSource` setting (`none`, `default-sink-monitor`, `default-source`, or any PipeWire/Pulse source from `pactl list short sources`) exposed via **Audio Source** in **Settings → Video Save Options** and kept in sync with **Options → Record system audio / Record microphone**.
- Adds `--stop-recording` to CLI options, handles idle `--stop-recording` without opening a window, toggles active recordings off on repeat `-R` calls, and keeps `m_recordingEventLoopLocker` held whenever Screen/Window recording hides windows.

### 3. LayerShell Region Overlay
- **Files:** [`src/SpectacleCore.cpp`](src/SpectacleCore.cpp)
- Moves Hyprland region selection windows (`CaptureWindow`) onto `LayerShellQt::Window::LayerOverlay` with scope `"spectacle-region"`, all-edge anchors, `exclusiveZone = -1`, and exclusive keyboard interactivity (or `KeyboardInteractivityNone` for click-through video region recording outlines), preventing compositor `popin`/zoom shifts on open and wallpaper flashes on `Escape`.

### 4. OCR & Wayland Clipboard Fixes
- **Files:** [`src/OcrManager.cpp`](src/OcrManager.cpp), [`src/Gui/ExportMenu.cpp`](src/Gui/ExportMenu.cpp), [`src/Gui/SettingsDialog/GeneralOptionsPage.cpp`](src/Gui/SettingsDialog/GeneralOptionsPage.cpp), [`src/SpectacleCore.cpp`](src/SpectacleCore.cpp)
- Emits `OcrManager::statusChanged` when Tesseract finishes async initialization (even when `m_status` stays `Ready`), dynamically revealing **Extract Text** in the Viewer toolbar, **Export → Extract Text by Language**, and OCR language settings regardless of window open timing.
- Uses `wl-copy` on Hyprland (falling back to `KSystemClipboard`) so extracted OCR text stays in the Wayland clipboard after Spectacle closes.
- Skips flashing the Viewer window open during region OCR when `closeAfterOcr=true`, holding `QEventLoopLocker` cleanly across empty/failed notifications too.

### 5. Save As Sidebar Places
- **Files:** [`src/ExportManager.cpp`](src/ExportManager.cpp)
- Populates Qt's `QFileDialog` sidebar for both image and video Save As dialogs from `$HOME`, `~/.config/user-dirs.dirs` (including custom `XDG_*_DIR` paths), and `~/.config/gtk-3.0/bookmarks` so Thunar/GTK places show up even outside Plasma (`qt6ct`).

---

## Dependencies & Building

### Runtime Dependencies
- **Required:** `hyprctl` (Hyprland), `grim`
- **Screen Recording:** `wf-recorder`, `pactl` (PipeWire/PulseAudio source selection), StatusNotifier tray host (e.g. `quickshell` or `waybar`) for clickable tray stop
- **OCR:** `tesseract` + language data (e.g. `tesseract-data-eng`), `wl-clipboard` (`wl-copy` for clipboard persistence)
- **Notifications:** `org.freedesktop.Notifications` daemon (e.g. `dunst`)

### Build Instructions
```bash
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
```
*(Use `-DCMAKE_BUILD_TYPE=Debug` for development; binary is written to `build/bin/spectacle`.)*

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

### 2. Window & Layer Rules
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
Make sure any existing bind calling system `/usr/bin/spectacle` is replaced with `spectacle-hypr`:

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

### 4. Notifications & Clipboard Notes
- **OCR notifications:** Check `~/.config/spectacle.notifyrc` and ensure `[Event/ocrTextExtracted]` has `Action=Popup` (not `Action=`) so `"Text Extracted"` popups appear in `dunst`.
- **Image clipboard persistence:** Extracted OCR text persists across exits via `wl-copy`. For screenshot images copied on capture (`Print` / **Copy Image**) to stay in the clipboard after Spectacle closes, run `wl-clip-persist --clipboard regular` (or `cliphist`) in your Hyprland session.

---

## Known Limitations
- **Window recording:** `wf-recorder` records a fixed geometry rectangle taken from the target window when recording starts and will not follow moved or resized windows.
- **Cursor visibility in recordings:** `wf-recorder` 0.6.0 always renders the mouse cursor (unchecking *Include mouse pointer* has no effect for recordings).
- **Video formats:** Only `MP4/H.264` is enabled for `VideoPlatformHyprland`.
- **Capture flags & rotated outputs:** Window captures ignore `--no-decoration`/`--no-shadow` (Hyprland renders its own decorations/shadows); `OnClick` (`-w`) shutter mode and rotated monitors (`transform % 2 != 0`) are unsupported/untested.

---

## Upstream & License

Based on [KDE Spectacle](https://invent.kde.org/plasma/spectacle) (upstream commit `fa533590`). Licensed under `GPL-2.0-or-later` and `LGPL-2.0-or-later` — see [`LICENSES/`](LICENSES/).
