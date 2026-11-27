# <img src="logo.png" width="48"/> Spectacle - The KDE Screenshot Utility

Spectacle is a screenshot taking utility for the KDE desktop. Spectacle
can also be used in non-KDE X11 desktop environments.

![Screenshot of Spectacle](https://cdn.kde.org/screenshots/spectacle/spectacle.png)

## Hyprland Backend (Fork)

This fork adds native Hyprland screenshot and screen-recording support on top of upstream KDE Spectacle (`fa533590`) on branch `hyprland-backend`.

### What Changed Over Upstream

- **Hyprland image capture backend** ([`ImagePlatformHyprland`](src/Platforms/ImagePlatformHyprland.h), [`ImagePlatformHyprland.cpp`](src/Platforms/ImagePlatformHyprland.cpp), [`PlatformLoader.cpp`](src/Platforms/PlatformLoader.cpp), [`Main.cpp`](src/Main.cpp), [`src/CMakeLists.txt`](src/CMakeLists.txt)):
  - Automatically selected when `HYPRLAND_INSTANCE_SIGNATURE` is non-empty and both `hyprctl` and `grim` are available in `PATH` (no extra library dependencies).
  - Supports **Full Screen** (`AllScreens` / `-f`), **Full Screen Scaled** (`AllScreensScaled` / `-f --scaled`), **Current Screen** (`CurrentScreen` / `-m`), **Active Window** (`ActiveWindow` / `-a`), **Window Under Cursor** (`WindowUnderCursor` / `-u`), and **Rectangular Region** (`PerScreenImageNative` / `-r`), including pointer capture (`-p` / `grim -c`) and delay (`-d`).
  - Queries enabled monitors, cursor position, active window, and clients asynchronously via `hyprctl -j`, runs `grim` with 10 s timeouts, and composites multi-monitor outputs using upstream's logical geometry, `devicePixelRatio`, and `ImageMetaData` logic.
- **Hyprland screen recording backend** ([`VideoPlatformHyprland`](src/Platforms/VideoPlatformHyprland.h), [`VideoPlatformHyprland.cpp`](src/Platforms/VideoPlatformHyprland.cpp), [`VideoAudioSourceComboBox`](src/Gui/SettingsDialog/VideoAudioSourceComboBox.h), [`CommandLineOptions.h`](src/CommandLineOptions.h), [`SpectacleCore.cpp`](src/SpectacleCore.cpp)):
  - Automatically selected on Hyprland when `wf-recorder` and `hyprctl` are available in `PATH` (falls back with an install hint if `wf-recorder` is missing).
  - Supports **Region** (`-R r`), **Screen** (`-R s`), and **Window** (`-R w`) recording to **MP4/H.264** (`libx264`, `yuv420p`, `preset=veryfast`).
  - Supports PipeWire/Pulse audio capture (`--audio=<source>`) with an **Audio Source** selector in **Settings → Video Save Options** (None, Default Output Monitor, Default Microphone, or any source listed by `pactl list short sources`), synced with the **Options** menu checkboxes.
  - Supports stopping an active recording cleanly via the pulsing System Tray icon (`SIGINT` to `wf-recorder`), re-triggering the recording command, or `--stop-recording`.
- **LayerShell region overlay** ([`SpectacleCore.cpp`](src/SpectacleCore.cpp)):
  - Places Hyprland region capture windows (`CaptureWindow`) on `LayerShellQt::Window::LayerOverlay` (`scope = "spectacle-region"`, all-edge anchors, `exclusiveZone = -1`) to prevent open zoom shifts and exit flashes.
- **OCR & Wayland clipboard fixes** ([`OcrManager.cpp`](src/OcrManager.cpp), [`ExportMenu.cpp`](src/Gui/ExportMenu.cpp), [`GeneralOptionsPage.cpp`](src/Gui/SettingsDialog/GeneralOptionsPage.cpp)):
  - Emits `statusChanged` when Tesseract finishes initializing so the Viewer **Extract Text** action, **Export → Extract Text by Language** submenu, and Settings OCR selector update dynamically.
  - Uses `wl-copy` on Hyprland (falling back to `KSystemClipboard`) so extracted OCR text stays on the clipboard after Spectacle exits.
- **Save As sidebar places** ([`ExportManager.cpp`](src/ExportManager.cpp)):
  - Populates `QFileDialog`'s sidebar for both image and video Save As dialogs from `$HOME`, `~/.config/user-dirs.dirs` (including custom `XDG_*_DIR` entries), and `~/.config/gtk-3.0/bookmarks` (deduplicated in order, preserving the root item at the end when normally shown), so GTK/Thunar folders appear even under `QT_QPA_PLATFORMTHEME=qt6ct`.

### Runtime Dependencies & Building

- **Runtime:** `hyprctl` (Hyprland), `grim`, `wf-recorder` (for screen recording), `pactl` (optional, for PipeWire audio source listing/selection), `wl-copy` (optional, for OCR clipboard persistence)
- **Build:**
  ```bash
  cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
  cmake --build build -j"$(nproc)"
  ```
  *(Or `-DCMAKE_BUILD_TYPE=Debug` for development.)*

### Recommended Hyprland Session Setup

1. **Wrapper script (`~/.local/bin/spectacle-hypr`):**
   Force `--new-instance` (`-i`) for screenshot launches so keybinds never exit early into a lingering instance, while keeping the single `KDBusService` instance for recording start/stop commands:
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
   *(Do **not** set `QT_FONT_DPI` to adjust UI font size — Qt6 scales `QScreen::geometry()` by `QT_FONT_DPI / 96`, which zooms the fullscreen region capture overlay. Use `qt6ct` or `app.setFont()` instead.)*
2. **Hyprland window & layer rules (`~/.config/hypr/hyprland.lua`):**
   Disable window animations on Spectacle windows and use a smooth fade on the `spectacle-region` layer surface:
   ```lua
   hl.windowrulev2('no_anim', 'class:^org\\.kde\\.spectacle$')
   hl.layer_rule({ animation = "fade", match = { namespace = "^spectacle-region$" } })
   ```
3. **Keybinds:**
   - Fullscreen capture: `spectacle-hypr -f` (`Print`)
   - Current screen capture: `spectacle-hypr -m` (`Shift+Print`)
   - Active window capture: `spectacle-hypr -a` (`Alt+Print`)
   - Window under cursor capture: `spectacle-hypr -u` (`Ctrl+Alt+Print`)
   - Region capture: `spectacle-hypr -r` (`Super+Shift+S`)
   - Region recording toggle: `spectacle-hypr -R r` (`Super+Shift+R`)
   - Screen recording toggle: `spectacle-hypr -R s` (`Super+Ctrl+R`)
   - Stop active recording: `spectacle-hypr --stop-recording` (`Super+Alt+R`, or fallback `pkill -INT wf-recorder`)
4. **Notification & clipboard notes:**
   - Ensure `~/.config/spectacle.notifyrc` does not blank out `[Event/ocrTextExtracted]` (`Action=Popup`) so `"Text Extracted"` notifications appear via `dunst`.
   - OCR text persists via `wl-copy`. For screenshot image copies (`Print` / Copy Image) to persist after Spectacle exits, run `wl-clip-persist --clipboard regular` or `cliphist` in your Hyprland session.

### Current Limitations

- Window recording captures a static rectangle from the target window's geometry at recording start (does not follow moved/resized windows).
- `wf-recorder` always includes the compositor mouse cursor (toggling "Include mouse pointer" off has no effect when recording).
- Window capture ignores `includeDecorations` and `includeShadow` flags (Hyprland renders its own decorations/shadows); `OnClick` shutter mode and rotated (`transform % 2 != 0`) outputs are unsupported/untested.

## Get help
You can get help in :
* Forum: https://discuss.kde.org/tag/spectacle
* Matrix: https://matrix.to/#/#kde:kde.org
* IRC: irc://irc.libera.chat/kde
## Contributing

Spectacle is developed under the KDE umbrella and uses KDE infrastructure
for development.

Please see the file [`CONTRIBUTING`](./CONTRIBUTING.md) for details on coding style and how
to contribute patches. Please note that pull requests on GitHub aren't
supported. The recommended way of contributing patches is via KDE's
instance of GitLab at https://invent.kde.org/plasma/spectacle.

When building Spectacle yourself (including when using kde-builder), you may
find that Spectacle is not authorized to take screenshots or recordings with
your system's installed KWin. To work around this, you can either also build
KWin from source, or use the `KWIN_SCREENSHOT_NO_PERMISSION_CHECKS=1`/\
`KWIN_WAYLAND_NO_PERMISSION_CHECKS=1` environment variables in your session.

## Release Schedule

Spectacle is released by KDE's release service and has three
major releases every year. They are numbered YY.MM, where YY is the two-
digit year and MM is the two-digit month. Major releases are made in April,
August and December every year. The Spectacle version follows the KDE
release service version.

## Reporting Bugs

Please report bugs at KDE's Bugzilla, available at https://bugs.kde.org/.

For discussions, the `#kde-devel` IRC channel and the kde-devel mailing list
are good places to post.
