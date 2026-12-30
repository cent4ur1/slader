# Sladar native overlay

A lightweight C++20 **Wayland & X11** transparent overlay shell that hosts the **exact same Sladar web UI** as your browser at your monitor's full resolution. It consumes the same loopback HTTP/SSE API (`http://127.0.0.1:8380/`) — it does not read game memory or modify Sladar's collector.

- **Same web menu as the browser:** renders Sladar's unmodified `.topbar`, Players roster/inspector, Settings drawer (including **Enemy box view**, FOV, layers, colors), and Hosting drawer with no custom overlay chrome.
- **`Alt+Shift+S` toggles the UI menus, not the boxes:**
  - **Default (UI hidden, click-through on):** hides Sladar's UI menus (`.topbar`, side panels, zoom controls, empty state, diagnostics) and passes all mouse/keyboard input through to the game while keeping the `#radar` canvas (enemy boxes and crosshair) visible.
  - **Press `Alt+Shift+S` (UI shown, interactive):** reveals the exact Sladar browser menu and turns click-through off so you can change Settings or inspect Players. Press `Alt+Shift+S` again to hide the menus and resume click-through while keeping the boxes visible.
- **Full monitor resolution:** automatically matches the active Wayland or X11 monitor resolution (and updates if the monitor resolution changes).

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

You can also run `./build.sh` (from inside `overlay/`) or `./overlay/build.sh` (from the repo root), which configures, builds, and tests regardless of your current directory.

## Run

Start Sladar (`./build/sladar --demo` or the live binary from the repo root), then start the overlay. If Sladar is not listening yet, the overlay shows a small transparent status pill and retries every two seconds.

From inside `overlay/`:

```sh
./build/sladar-overlay
```

From the repository root (`slader/`):

```sh
./overlay/build/sladar-overlay
```

To open with the Sladar web menu visible right away (for initial setup of **Settings → Enemy box view**):

```sh
./build/sladar-overlay --show-ui
```

### Options

| Option | Meaning |
| --- | --- |
| `--url URL` | Web app URL (`http://` or `https://`, default `http://127.0.0.1:8380/`) |
| `--port PORT` | Shorthand for `http://127.0.0.1:PORT/` (`1`–`65535`) |
| `--backend MODE` | Display backend: `auto` (default), `wayland`, or `x11` |
| `--monitor INDEX` | 0-based monitor index (default: primary monitor resolution) |
| `--geometry WxH[+X+Y]` | Override size/position instead of full monitor resolution |
| `--click-through` | Start with UI menus hidden and click-through on (default) |
| `--show-ui` / `--no-click-through` | Start with the Sladar web menu visible and interactive |
| `--hotkey SPEC` | UI/click-through toggle shortcut (default `Alt+Shift+S`) |
| `--memory-limit-mb N` | Optional WebKit memory pressure limit in MB (`0` disables, default `0`) |
| `--socket PATH` | Per-user Unix control socket path (default `$XDG_RUNTIME_DIR/sladar-overlay.sock`) |
| `-h`, `--help` | Usage |

### Wayland `Alt+Shift+S` toggle & remote actions

On **X11**, `Alt+Shift+S` (or `--hotkey`) is grabbed globally automatically, including when CapsLock or NumLock is active.

On **Wayland**, compositors block global `XGrabKey` grabs by design. When the UI is visible, pressing `Alt+Shift+S` directly hides it and re-enables click-through; to reopen the UI from inside a game, bind `Alt+Shift+S` in your compositor to `sladar-overlay --toggle` (exits in <1 ms without loading GTK or WebKit):

- **Hyprland** (`hyprland.conf`): `bind = ALT SHIFT, S, exec, /path/to/sladar-overlay --toggle`
- **Sway** (`config`): `bindsym Mod1+Shift+s exec /path/to/sladar-overlay --toggle`
- **KDE Plasma / GNOME**: Settings → Keyboard → Custom Shortcuts → bind `Alt+Shift+S` to `/path/to/sladar-overlay --toggle`

| Command | Action |
| --- | --- |
| `sladar-overlay --toggle` | Toggle Sladar UI menus and click-through while keeping boxes visible (also `SIGUSR1`) |
| `sladar-overlay --hide-ui` | Hide UI menus and enable click-through (alias: `--passthrough`) |
| `sladar-overlay --show-ui-now` | Show UI menus and enable interaction (alias: `--interactive`) |
| `sladar-overlay --reload` | Reload the Sladar web page |
| `sladar-overlay --quit` | Exit cleanly |

## Low-resource tuning

- Configures WebKit2GTK with `WEBKIT_CACHE_MODEL_DOCUMENT_VIEWER`, single shared secondary web process, disabled back/forward page cache, and disabled unused browser subsystems (WebGL, WebAudio, MediaStream/WebRTC, HTML5 SQL databases, DNS prefetching, smooth scrolling, developer extras), while keeping `localStorage` enabled so Sladar settings persist.
- Zero idle polling threads: the Unix control socket and POSIX signals run inside GLib's event loop, and the X11 hotkey thread sleeps in `poll()`.
- Preserves WebKit's zero-copy DMA-BUF GPU compositing on Wayland; defaults `WEBKIT_DISABLE_DMABUF_RENDERER=1` on X11 where DMA-BUF frequently breaks per-pixel alpha (override with `WEBKIT_DISABLE_DMABUF_RENDERER=0` or `1` in the environment).

## Limitations

- **Wayland compositors without `zwlr_layer_shell_v1` (GNOME / Mutter):** falls back to a transparent, full-monitor, click-through Wayland toplevel window subject to Mutter's stacking rules. On Sway, Hyprland, KDE Plasma 6, River, Labwc, and Wayfire with `gtk-layer-shell` installed, the overlay sits on `GTK_LAYER_SHELL_LAYER_OVERLAY`.
- **Fullscreen games:** run CS2 in **Borderless Windowed (Fullscreen Windowed)** mode rather than exclusive fullscreen so X11 compositors (e.g. Muffin/Cinnamon) do not unredirect the game ahead of the overlay.
- **Compositing required:** on X11 without a compositor, transparent pixels render opaque black.
- **Separate `localStorage` from Firefox:** WebKit2GTK stores its own `sladar.settings.v1` settings (separate from Firefox), so press `Alt+Shift+S` once on first launch to enable **Settings → Enemy box view** and set your FOV; those settings persist across launches.
