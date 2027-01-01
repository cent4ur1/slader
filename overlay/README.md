# Sladar native Rust overlay

A lightweight **Rust** **Wayland & X11** transparent click-through overlay with a native **`egui`** **Dear ImGui** settings menu (zero WebKit2GTK / browser child processes). You can switch live between two data sources directly from the menu:

- **Web (Sladar Server):** streams snapshots over a native Rust loopback HTTP/SSE client into Cairo flat boxes and the native Cairo 2D minimap/fullscreen radar — works with `--demo`, LAN/Tailscale sharing, and GSI auto map detection.
- **Direct Memory (CS2):** links Sladar's existing read-only memory/schema/collector implementation from `../src/` via a thin read-only C ABI bridge (zero changes to `/src/`) and renders flat boxes + calibrated 2D radar natively via Cairo at full poll rate (`4 ms` / 250 Hz).

When launched, `sladar-overlay` opens the full-monitor click-through overlay and keeps the ImGui menu **hidden until you press `Insert`**:

1. **Full-monitor click-through overlay:** matches your Wayland (`gtk-layer-shell` overlay layer) or X11 monitor resolution, renders with per-pixel 32-bit ARGB transparency, stays **100% click-through** at all times, and draws flat player boxes and/or the calibrated 2D radar natively via Cairo.
2. **Native Rust Dear ImGui Menu (`Sladar Overlay — ImGui Menu`):** starts hidden on launch and toggles open/closed whenever you press **`Insert`** (configurable via `--hotkey`; pass `--show-ui` to open immediately). Styled in the classic Dear ImGui `StyleColorsDark()` template and rendered natively via `egui` + software rasterizer (zero WebKit/GPU driver quirks).

All settings configured in the menu are saved strictly for the overlay at `$XDG_CONFIG_HOME/sladar-overlay/settings.json` (fallback `~/.config/sladar-overlay/settings.json`, mode `0600`) and **never modify your browser menu's `localStorage` settings**.

## Menu features

- **Data Source toggle (Quickbar & Boxes tab):**
  - Switch live between **Web (Sladar Server)** and **Direct Memory (CS2)**.
  - **Direct poll rate** slider (`2`–`50 ms`, default `4 ms` ≈ `250 Hz`) with live capture Hz indicator in the titlebar.
  - Direct Memory uses the exact same read-only `process_vm_readv` + `schema_resolver` collector from `../src/` (never substitutes demo data on failure; fails closed with a diagnostic if CS2 is missing or bindings do not match).
- **Boxes tab:**
  - Enable **Boxes** (clean flat box outline without corner brackets, independent of the 2D radar), **Render teammates** toggle, **Camera FOV** (`60°`–`120°`), **Box thickness**, **Center crosshair**.
  - **Enemy Box Colour (RGBA) & Teammate Box Colour (RGBA):** separate interactive 2D HSV/RGBA color pickers, **R / G / B / A (`0`–`255`)** drag values, Hex/RGB input, and preset swatches to color-code enemies and teammates independently.
  - **Nametag (top of box) & Name Colour (RGBA):** toggle nametag, distance (`m`), and weapon line, plus an interactive RGBA color picker.
  - **Healthbar:** independent **Show healthbar** toggle with either a smooth **Green (100%) → Yellow (50%) → Red (1%)** dynamic health gradient or a **Copy box colour for healthbar** toggle.
- **Layers tab:** all 11 radar layer toggles (Enemies, Teammates, View cones, Names, Health, Armor, Weapons, Spotted, Grenades, Dropped equipment, C4). By default only **Enemies**, **Health**, and **C4** are enabled. View cones show facing direction only, not ray-traced line of sight.
- **Camera & Display tab:** **2D Radar Overlay** controls (**Show 2D Radar**, **Corner minimap** vs **Full-screen** layout, minimap corner, size `160–560 px`, opacity), Map selection (`Auto` + built-in calibrated maps + `/api/maps`), Zoom (`1.0×`–`4.0×` + Fit), Rotate with local player, Center on local player, Maximum range (`Unlimited` / `10–500 m`), Roster density, High contrast, Reduce motion, High refresh, Transparent overlay background, and Reset overlay settings.
- **Marker Colors tab:** Competitive teammate colors toggle + all 6 radar marker colors with swatch and Hex inputs.
- **Players tab:** Search, team filter, sort, live roster, and full player inspector (selecting a player highlights them on both boxes and 2D radar).
- **Hosting tab:** Local network sharing (`/api/lan`) and Tailscale Funnel (`/api/funnel`) over native Rust HTTP requests.

## Cross-distro runtime libraries

All desktop libraries (`libgtk-3.so.0`, `libgdk-3.so.0`, `libcairo.so.2`, `libgobject-2.0.so.0`, `libglib-2.0.so.0`, optional `libgtk-layer-shell.so.0`, optional `libX11.so.6`/`libXext.so.6`, and optional `librsvg-2.so.2` for calibrated SVG radar maps) are resolved dynamically via `dlopen`. **WebKit2GTK is no longer required.**

- **Debian / Ubuntu / Linux Mint:**
  ```sh
  sudo apt install libgtk-3-0 libcairo2 librsvg2-2
  # Optional, for Wayland overlay-layer stacking (Sway, Hyprland, KDE Plasma 6, Labwc, Wayfire):
  sudo apt install libgtk-layer-shell0
  ```
- **Arch Linux / CachyOS / EndeavourOS:**
  ```sh
  sudo pacman -S gtk3 cairo librsvg
  # Optional, for Wayland overlay-layer stacking:
  sudo pacman -S gtk-layer-shell
  ```
- **Fedora:**
  ```sh
  sudo dnf install gtk3 cairo librsvg2
  # Optional, for Wayland overlay-layer stacking:
  sudo dnf install gtk-layer-shell
  ```

## Build and test

Requires Rust (`cargo` / `rustc`) and a C++20 compiler (`c++` + `ar`, used only to compile the read-only `../src/` direct-memory bridge).

**From inside `overlay/`:**

```sh
cargo test
cargo build --release
```

Or run `./build.sh` (from `overlay/`) or `./overlay/build.sh` (from repo root), which runs `cargo test --release`, builds the release binary, and copies it to `overlay/build/sladar-overlay`.

## Run

```sh
# From inside overlay/:
./target/release/sladar-overlay
# Or via build.sh output:
./build/sladar-overlay
```

Press **`Insert`** anytime to open or close the ImGui menu.

### Options

| Option | Meaning |
| --- | --- |
| `--url URL` | Web app URL (`http://` or `https://`, default `http://127.0.0.1:8380/`) |
| `--port PORT` | Shorthand for `http://127.0.0.1:PORT/` (`1`–`65535`) |
| `--source MODE` | Override data source on startup: `web` or `memory` |
| `--poll-ms N` | Override Direct Memory capture interval in milliseconds (`2`–`50`, default `4`) |
| `--backend MODE` | Display backend: `auto` (default), `wayland`, or `x11` |
| `--monitor INDEX` | 0-based monitor index (default: primary monitor resolution) |
| `--geometry WxH[+X+Y]` | Override overlay size/position instead of monitor resolution |
| `--hide-menu` | Start with the ImGui menu window hidden (default) |
| `--show-ui` | Open the ImGui menu window immediately on startup |
| `--hotkey SPEC` | Global menu toggle shortcut (default `Insert`; uses Hyprland IPC on Hyprland and `XGrabKey` on X11) |
| `--debug` | Print periodic capture/draw/RSS diagnostics to `stderr` |
| `--socket PATH` | Per-user Unix control socket path (default `$XDG_RUNTIME_DIR/sladar-overlay.sock`) |
| `-h`, `--help` | Usage |

### Remote actions (Wayland keybinds & scripts)

| Command | Action |
| --- | --- |
| `sladar-overlay --toggle` | Show or hide the ImGui menu window (also `SIGUSR1`) |
| `sladar-overlay --show-menu` | Show the ImGui menu window |
| `sladar-overlay --hide-menu-now` | Hide the ImGui menu window (overlay stays running) |
| `sladar-overlay --reload` | Reconnect / reload the active data source |
| `sladar-overlay --quit` | Exit cleanly |

## Limitations

- **Direct Memory permissions on Linux:** direct memory mode reads CS2 read-only via `process_vm_readv` and `/proc/<pid>/maps` (identical to the main `sladar` binary; see `docs/security.md`). Run as the same user as CS2 under a suitable Yama `ptrace_scope` policy, and test in an offline `-insecure` practice match.
- **Wayland global hotkeys on non-Hyprland compositors:** on Hyprland, `Insert` (or `--hotkey`) is automatically registered via Hyprland IPC and unbound on exit; on X11, `XGrabKey` grabs it globally. On Sway/KDE/GNOME Wayland without XWayland focus, bind `Insert` in your compositor config to `sladar-overlay --toggle`.
- **Fullscreen games:** run CS2 in **Borderless Windowed (Fullscreen Windowed)** mode rather than exclusive fullscreen so compositors do not unredirect the game ahead of the overlay.
- **Compositing required:** on X11 without a compositor, transparent pixels render opaque black.
