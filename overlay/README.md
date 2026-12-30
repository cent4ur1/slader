# Sladar native overlay

A small C++20 X11 shell that hosts the existing Sladar web UI in a frameless, always-on-top, **32-bit ARGB** window. It consumes the same loopback HTTP/SSE API as a browser — it does not read game memory or change Sladar's collector.

Unlike a Firefox window made translucent with picom (which applies one uniform alpha to the entire window), this window uses per-pixel alpha: unpainted areas are fully transparent while the boxes, labels, crosshair, and panels stay fully opaque. Click-through keeps mouse input going to the game until you toggle it.

## Requirements

- X11 session with a compositing window manager (Linux Mint Cinnamon/Muffin works). Wayland is not supported.
- Runtime libraries: `libgtk-3.so.0`, `libgdk-3.so.0`, `libwebkit2gtk-4.1.so.0`, `libgobject-2.0.so.0`, `libX11.so.6`, `libXext.so.6`. These are already installed on Linux Mint; no `-dev` packages are needed because the C ABI declarations live in `overlay.cpp`.

## Build

```sh
cmake -S overlay -B overlay/build
cmake --build overlay/build
```

## Run

Start Sladar first (`./build/sladar --demo` or the normal live binary), then:

```sh
./overlay/build/sladar-overlay
```

Options:

| Option | Meaning |
| --- | --- |
| `--url URL` | Web app URL (default `http://127.0.0.1:8380/`) |
| `--port PORT` | Shorthand for `http://127.0.0.1:PORT/` |
| `--geometry WxH+X+Y` | Window size/position instead of fullscreen |
| `--click-through` / `--no-click-through` | Initial mouse state (default: click-through on) |
| `-h`, `--help` | Usage |

**Alt+Shift+S** toggles click-through. With click-through on, all mouse events pass to the game underneath; press it to interact with the roster, inspector, or settings, then press it again to resume clicking through. The hotkey is grabbed globally on X11.

The shell injects `transparentBackground: true` into the existing `sladar.settings.v1` localStorage object on load, so the page renders with a transparent canvas automatically. Other settings (boxes, FOV, high refresh) are configured normally through the Settings drawer when click-through is off.

## Limitations

- Per-pixel transparency applies to the page content; the Cinnamon panel/dock and other desktop windows are unaffected.
- Uniform window opacity (picom `opacity-rule`) is not needed for this window and would dim the boxes as well.
- WebKitGTK renders slightly differently from Firefox's rendering of the same HTML/CSS/JS.
- Only the X11 session is supported; Wayland compositors would need a separate backend.
