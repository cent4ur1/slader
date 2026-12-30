# Sladar native overlay

A lightweight C++20 **Wayland & X11** transparent click-through overlay with a standalone **Dear ImGui-style settings menu**. It consumes the same loopback HTTP/SSE API (`http://127.0.0.1:8380/`) as a browser — it does not read game memory or modify Sladar's collector.

When launched, `sladar-overlay` opens two windows:

1. **Full-monitor click-through overlay:** matches your Wayland or X11 monitor resolution, renders with per-pixel 32-bit ARGB transparency, stays **100% click-through** at all times, and draws only the transparent canvas (enemy boxes or 2D radar).
2. **ImGui Menu window (`Sladar Overlay — ImGui Menu`):** opens immediately on launch (no global hotkey required) and provides every Sladar browser feature plus overlay-specific box customization.

All settings configured in the ImGui menu are saved strictly for the overlay at `$XDG_CONFIG_HOME/sladar-overlay/settings.json` (fallback `~/.config/sladar-overlay/settings.json`, mode `0600`) and **never modify your browser menu's `localStorage` settings**.

## ImGui menu features

- **Boxes tab:**
  - Enable **Enemy boxes** (disables 2D map), **Camera FOV** (`60°`–`120°`), **Box thickness**, **Center crosshair**.
  - **Box Colour (RGBA):** interactive 2D Saturation/Value color square, Hue bar, Alpha bar, preset swatches, **R / G / B / A (`0`–`255`) numeric input boxes**, and RGB/Hex (`rgb(...)`, `rgba(...)`, `#RRGGBB`, `#RRGGBBAA`) text input.
  - **Nametag (top of box) & Name Colour (RGBA):** toggle nametag, distance (`m`), and weapon line, plus a full interactive RGBA color picker with **R / G / B / A (`0`–`255`)** and RGB/Hex input boxes.
  - **Healthbar:** independent **Show healthbar** toggle with either a smooth **Green (100%) → Yellow (50%) → Red (1%)** dynamic health gradient or a **Copy box colour for healthbar** toggle.
- **Layers tab:** all 11 browser layer toggles (Enemies, Teammates, View cones, Names, Health, Armor, Weapons, Spotted, Grenades, Dropped equipment, C4).
- **Camera & Display tab:** Map selection (`Auto` + `/api/maps`), Zoom (`1.0×`–`4.0×` + Fit), Rotate with local player, Center on local player, Maximum range (`Unlimited` / `10–500 m`), Roster density, High contrast, Reduce motion, Continuous high-refresh rendering (with live Hz readout), Transparent overlay background, and Reset overlay settings.
- **Marker Colors tab:** Competitive teammate colors toggle + all 6 radar marker colors with swatch, R/G/B (`0`–`255`), and Hex inputs.
- **Players tab:** Search, team filter, sort, live roster, and full player inspector (selecting a player highlights them on the live overlay).
- **Hosting tab:** Local network sharing (`/api/lan`) and Tailscale Funnel (`/api/funnel`).

## Cross-distro compatibility

All desktop libraries (`libgtk-3.so.0`, `libgdk-3.so.0`, `libcairo.so.2`, `libgobject-2.0.so.0`, `libglib-2.0.so.0`, `libwebkit2gtk-4.1.so.0` with fallback to `libwebkit2gtk-4.0.so.37`, optional `libX11.so.6`/`libXext.so.6`, and optional Wayland `libgtk-layer-shell.so.0`) are resolved at runtime with `dlopen`. **No `-dev` packages are required to build.**

Install the runtime packages for your distro if not already present:

- **Debian / Ubuntu / Linux Mint:**
  ```sh
  sudo apt install libgtk-3-0 libwebkit2gtk-4.1-0
  # Optional, for Wayland overlay-layer stacking (Sway, Hyprland, KDE Plasma 6, Labwc, Wayfire):
  sudo apt install libgtk-layer-shell0
  ```
- **Arch Linux / CachyOS / EndeavourOS:**
  ```sh
  sudo pacman -S gtk3 webkit2gtk-4.1
  # Optional, for Wayland overlay-layer stacking:
  sudo pacman -S gtk-layer-shell
  ```
- **Fedora:**
  ```sh
  sudo dnf install gtk3 webkit2gtk4.1
  # Optional, for Wayland overlay-layer stacking:
  sudo dnf install gtk-layer-shell
  ```

## Build and test

Only a C++20 compiler and CMake 3.24+ are needed.

**From inside `overlay/`:**

```sh
cmake -S . -B build
cmake --build build
ctest --test-dir build --output-on-failure
```

**Or from the repository root (`slader/`):**

```sh
cmake -S overlay -B overlay/build
cmake --build overlay/build
ctest --test-dir overlay/build --output-on-failure
```

You can also run `./build.sh` (from inside `overlay/`) or `./overlay/build.sh` (from the repo root).

## Run

Start Sladar (`./build/sladar --demo` or the live binary from the repo root), then start the overlay:

```sh
# From inside overlay/:
./build/sladar-overlay

# Or from the repository root:
./overlay/build/sladar-overlay
```

### Options

| Option | Meaning |
| --- | --- |
| `--url URL` | Web app URL (`http://` or `https://`, default `http://127.0.0.1:8380/`) |
| `--port PORT` | Shorthand for `http://127.0.0.1:PORT/` (`1`–`65535`) |
| `--backend MODE` | Display backend: `auto` (default), `wayland`, or `x11` |
| `--monitor INDEX` | 0-based monitor index (default: primary monitor resolution) |
| `--geometry WxH[+X+Y]` | Override overlay size/position instead of monitor resolution |
| `--hide-menu` | Start with the ImGui menu window hidden |
| `--hotkey SPEC` | Optional global X11 shortcut to hide/show the ImGui menu (default `Alt+Shift+S`) |
| `--memory-limit-mb N` | Optional WebKit memory pressure limit in MB (`0` disables, default `0`) |
| `--socket PATH` | Per-user Unix control socket path (default `$XDG_RUNTIME_DIR/sladar-overlay.sock`) |
| `-h`, `--help` | Usage |

### Remote actions (Wayland keybinds & scripts)

You can hide the ImGui menu with its **Hide** button (leaving the click-through overlay active) and toggle it back anytime via `sladar-overlay --toggle` (or `SIGUSR1`):

| Command | Action |
| --- | --- |
| `sladar-overlay --toggle` | Show or hide the ImGui menu window (also `SIGUSR1`) |
| `sladar-overlay --show-menu` | Show the ImGui menu window |
| `sladar-overlay --hide-menu-now` | Hide the ImGui menu window (overlay stays running) |
| `sladar-overlay --reload` | Reload the overlay WebView |
| `sladar-overlay --quit` | Exit cleanly |

## Low-resource tuning

- Shares a single `EventSource('/api/stream')` connection across both the click-through overlay and the ImGui menu (leaving Sladar's remaining SSE slots free).
- Uses `WEBKIT_CACHE_MODEL_DOCUMENT_VIEWER`, single shared secondary web process, disabled back/forward page cache, and disabled unused browser subsystems (WebGL, WebAudio, MediaStream/WebRTC, HTML5 SQL databases, DNS prefetching, smooth scrolling, developer extras).
- Preserves WebKit's zero-copy DMA-BUF GPU compositing on Wayland; defaults `WEBKIT_DISABLE_DMABUF_RENDERER=1` on X11 for reliable per-pixel alpha.

## Limitations

- **Wayland compositors without `zwlr_layer_shell_v1` (GNOME / Mutter):** the overlay falls back to a transparent, full-monitor, click-through Wayland toplevel window subject to Mutter's stacking rules. On Sway, Hyprland, KDE Plasma 6, River, Labwc, and Wayfire with `gtk-layer-shell` installed, it sits on `GTK_LAYER_SHELL_LAYER_OVERLAY`.
- **Fullscreen games:** run CS2 in **Borderless Windowed (Fullscreen Windowed)** mode rather than exclusive fullscreen so X11 compositors (e.g. Muffin/Cinnamon) do not unredirect the game ahead of the overlay.
- **Compositing required:** on X11 without a compositor, transparent pixels render opaque black.
