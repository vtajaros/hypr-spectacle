# <img src="logo.png" width="48"/> Spectacle - The KDE Screenshot Utility

Spectacle is a screenshot taking utility for the KDE desktop. Spectacle
can also be used in non-KDE X11 desktop environments.

![Screenshot of Spectacle](https://cdn.kde.org/screenshots/spectacle/spectacle.png)

## Hyprland Backend (Fork)

This fork adds native Hyprland screenshot support on top of upstream KDE Spectacle (`fa533590`) on branch `hyprland-backend`.

### What Changed Over Upstream

- **Hyprland image capture backend** ([`ImagePlatformHyprland`](src/Platforms/ImagePlatformHyprland.h), [`ImagePlatformHyprland.cpp`](src/Platforms/ImagePlatformHyprland.cpp), [`PlatformLoader.cpp`](src/Platforms/PlatformLoader.cpp), [`Main.cpp`](src/Main.cpp), [`src/CMakeLists.txt`](src/CMakeLists.txt)):
  - Automatically selected when `HYPRLAND_INSTANCE_SIGNATURE` is non-empty and both `hyprctl` and `grim` are available in `PATH` (no extra library dependencies).
  - Supports **Full Screen** (`AllScreens` / `-f`) and **Rectangular Region** (`PerScreenImageNative` / `-r`), including cursor capture (`-c`).
  - Queries enabled monitors asynchronously via `hyprctl -j monitors`, runs `grim -o <name> -s <scale> -t ppm` in parallel per monitor with 10 s timeouts, and composites multi-monitor outputs using the same logical geometry, `devicePixelRatio`, and `ImageMetaData` logic as KWin.
  - Falls back cleanly to `VideoPlatformNull` on non-KWin Wayland compositors (`Screen recording is not available on this compositor yet.`) and allows Wayland startup when `ImagePlatformHyprland::isAvailable()` is true.
- **Save As sidebar places** ([`ExportManager.cpp`](src/ExportManager.cpp)):
  - Populates `QFileDialog`'s sidebar for both image and video Save As dialogs from `$HOME`, `~/.config/user-dirs.dirs` (including custom `XDG_*_DIR` entries), and `~/.config/gtk-3.0/bookmarks` (deduplicated in order, preserving the root item at the end when normally shown), so GTK/Thunar folders appear even under `QT_QPA_PLATFORMTHEME=qt6ct`.

### Runtime Dependencies & Building

- **Runtime:** `hyprctl` (Hyprland) and `grim`
- **Build:**
  ```bash
  cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
  cmake --build build -j"$(nproc)"
  ```
  *(Or `-DCMAKE_BUILD_TYPE=Debug` for development.)*

### Recommended Hyprland Session Setup

1. **Wrapper script (`~/.local/bin/spectacle-hypr`):**
   Use a small wrapper that forces `-i` (`--new-instance`) so keybind launches never exit early into a lingering background instance or reopen the viewer when cancelling `-r` with `Escape`. You can also scope per-app font DPI here if `qt6ct` renders smaller than GTK apps:
   ```bash
   #!/usr/bin/env bash
   export QT_FONT_DPI="${QT_FONT_DPI:-107}"
   SPECTACLE_HYPR_BIN="${SPECTACLE_HYPR_BIN:-/path/to/hypr-spectacle/build/bin/spectacle}"
   exec "$SPECTACLE_HYPR_BIN" -i "$@"
   ```
2. **Disable Hyprland window animations for Spectacle:**
   The region overlay (`CaptureWindow`) is a fullscreen `xdg_toplevel` (`class: org.kde.spectacle`, `xdg_tag: region-editor`). Window `popin`/`fade` animations cause the frozen desktop capture to appear inset/shrunk during open and close. Disable animations for Spectacle in Hyprland (0.57+ Lua config):
   ```lua
   hl.windowrulev2('no_anim', 'class:^org\\.kde\\.spectacle$')
   ```
   *(Or narrow it to only the region overlay with `hl.window_rule({ name = "spectacle-region-no-anim", match = { class = "^org\\.kde\\.spectacle$", xdg_tag = "region-editor" }, no_anim = true })`.)*
3. **Keybinds:**
   - Fullscreen capture: `spectacle-hypr -f` (`Print`)
   - Region capture: `spectacle-hypr -r` (`Super+Shift+S`)
4. **Clipboard persistence:**
   Without a Wayland clipboard manager, closing the viewer via WM close keeps the process alive invisibly while it owns the Wayland clipboard for auto-copied screenshots. Running `wl-clip-persist` or `cliphist` handles clipboard persistence across application exits.

### Current Limitations (Phase 1)

- `CurrentScreen`, `ActiveWindow`, `WindowUnderCursor`, screen recording, and rotated (`transform % 2 != 0`) outputs are not yet implemented/tested.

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
