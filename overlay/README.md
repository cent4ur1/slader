# Sladar native overlay

A lightweight C++20 **Wayland & X11** shell that hosts the existing Sladar web UI in a **per-pixel transparent**, **resizable**, always-on-top window. It consumes the same loopback HTTP/SSE API as a browser — it does not read game memory or change Sladar's collector.

Unlike uniform window opacity (which dims markers and boxes along with the background), the overlay uses a 32-bit ARGB surface with a cleared Cairo backdrop and transparent WebKit2GTK view so unpainted pixels stay 100% transparent while boxes, labels, crosshair, and panels remain crisp.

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

You can also run `./overlay/build.sh` (from the repo root) or `./build.sh` (from inside `overlay/`), which configures, builds, and tests regardless of your current directory.

## Run

Start Sladar (`./build/sladar --demo` or the live binary from the repo root), or start the overlay first — if Sladar is not listening yet, the overlay displays a small transparent status pill and retries every two seconds without flashing a white error page.

From inside `overlay/`:

```sh
./build/sladar-overlay
```

From the repository root (`slader/`):

```sh
./overlay/build/sladar-overlay
```

Start as a resizable floating window instead of fullscreen:

```sh
./build/sladar-overlay --windowed --no-click-through
```

### Options

| Option | Meaning |
| --- | --- |
| `--url URL` | Web app URL (`http://` or `https://`, default `http://127.0.0.1:8380/`) |
| `--port PORT` | Shorthand for `http://127.0.0.1:PORT/` (`1`–`65535`) |
| `--backend MODE` | Display backend: `auto` (default), `wayland`, or `x11` |
| `--windowed` | Start as a resizable floating window instead of fullscreen |
| `--geometry WxH[+X+Y]` | Start windowed at explicit size and optional signed position (min `280x200`) |
| `--monitor INDEX` | 0-based monitor index (default: primary monitor) |
| `--decorated` | Show native window borders/titlebar when windowed |
| `--click-through` / `--no-click-through` | Initial input pass-through state (default: click-through on) |
| `--hide-controls` | Hide Sladar's top bar and zoom controls during click-through; reveal in interactive mode |
| `--hotkey SPEC` | Global X11 toggle shortcut (default `Alt+Shift+S`, e.g. `Ctrl+Shift+O` or `F9`) |
| `--memory-limit-mb N` | WebKit memory pressure limit in MB (`0` disables, default `256`) |
| `--socket PATH` | Per-user Unix control socket path (default `$XDG_RUNTIME_DIR/sladar-overlay.sock`) |
| `-h`, `--help` | Usage |

### Remote control actions (Wayland & scripts)

Wayland compositors do not allow applications to grab global hotkeys directly. Bind any shortcut in your compositor to `sladar-overlay --toggle` (it sends a single local Unix socket command and exits in <1 ms without loading GTK or WebKit):

| Command | Action |
| --- | --- |
| `sladar-overlay --toggle` | Toggle click-through on/off (also `SIGUSR1`) |
| `sladar-overlay --passthrough` | Enable click-through |
| `sladar-overlay --interactive` | Switch to interactive mode |
| `sladar-overlay --toggle-controls` | Toggle hiding Sladar controls during click-through (also `SIGUSR2`) |
| `sladar-overlay --toggle-fullscreen` | Toggle fullscreen vs. resizable floating window |
| `sladar-overlay --reload` | Reload the Sladar web UI |
| `sladar-overlay --quit` | Exit cleanly |

Examples:

- **Hyprland** (`hyprland.conf`): `bind = ALT SHIFT, S, exec, /path/to/sladar-overlay --toggle`
- **Sway** (`config`): `bindsym Mod1+Shift+s exec /path/to/sladar-overlay --toggle`
- **KDE Plasma / GNOME**: Settings → Keyboard → Custom Shortcuts → bind `Alt+Shift+S` to `/path/to/sladar-overlay --toggle`
- **X11** (Cinnamon/Muffin, XFCE, i3, KWin X11, Openbox): `Alt+Shift+S` (or `--hotkey`) is grabbed globally automatically, including when CapsLock or NumLock is active.

## Resizing and moving

While interactive mode is active (click-through off):

- A subtle 2 px border marks the window edges and a compact floating pill appears at the bottom (`Move`, `Window`/`Full`, `Click-through`, `×`). All of these disappear completely when click-through is turned back on.
- **Resize:** drag any of the 8 window edges or corners (works on X11, Wayland `xdg_toplevel`, and Wayland `wlr-layer-shell`).
- **Move:** drag the `Move` grip or `Alt+Left-drag` anywhere on the window.
- **Fullscreen toggle:** click `Window`/`Full`, double-click `Move`, press `F11`, or run `sladar-overlay --toggle-fullscreen`.

## Low-resource tuning

- Configures WebKit2GTK with `WEBKIT_CACHE_MODEL_DOCUMENT_VIEWER`, single shared secondary web process, disabled favicon database, disabled back/forward page cache, and disabled unused browser subsystems (WebGL, WebAudio, MediaStream/WebRTC, HTML5 SQL databases, DNS prefetching, smooth scrolling, developer extras).
- Applies `WebKitMemoryPressureSettings` (default 256 MB cap, adjustable via `--memory-limit-mb`) when supported by the installed WebKit2GTK runtime.
- Uses zero idle polling threads: the Unix control socket and POSIX signals run inside GLib's event loop, and the X11 hotkey thread sleeps in `poll()`.
- Preserves WebKit's zero-copy DMA-BUF GPU compositing on Wayland; defaults `WEBKIT_DISABLE_DMABUF_RENDERER=1` on X11 where DMA-BUF frequently breaks per-pixel alpha (override with `WEBKIT_DISABLE_DMABUF_RENDERER=0` or `1` in the environment).

## Limitations

- **Wayland compositors without `zwlr_layer_shell_v1` (GNOME / Mutter):** the overlay falls back cleanly to a transparent, resizable, click-through Wayland toplevel window, which stays subject to Mutter's window stacking rules (use GNOME's *Always on Top* or run the game windowed/borderless). On Sway, Hyprland, KDE Plasma 6, River, Labwc, and Wayfire with `gtk-layer-shell` installed, the overlay renders natively on `GTK_LAYER_SHELL_LAYER_OVERLAY`.
- **Fullscreen games:** run the game in **Borderless Windowed (Fullscreen Windowed)** mode rather than exclusive fullscreen so X11 compositors (e.g. Muffin/Cinnamon) do not unredirect the game ahead of the overlay.
- **Compositing required:** on X11 without a compositor, transparent pixels render opaque black.
- **Single local instance per socket:** the control socket is created with mode `0600`; pass `--socket PATH` if you intentionally run multiple overlays at once.
