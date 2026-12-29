# sladar

Original author Cazz: <fhttps://www.youtube.com/@cazz>

![Linux · C++20 · GPL-3.0](docs/images/project-badges.svg)

Sladar is a read-only Counter-Strike 2 radar for x86-64 Linux. It shows player positions, equipment, grenades, and C4 in your browser with a roster, player inspector, and interactive map controls.

![Desktop Sladar demo on Mirage with the roster and player inspector open](docs/images/sladar-demo.webp)

## Try it out

You'll need a C++20 compiler, CMake 3.24 or newer, and Ninja.

```sh
cmake --preset dev
cmake --build --preset dev
./build/sladar --demo
```

Open <http://127.0.0.1:8380>. Both screenshots show the demo's synthetic Mirage match.

Use the **Players** and **Settings** icons at the top right to switch the side panel. Press the active icon again, use the close button, or press Escape to collapse it.

On a touchscreen, drag with one finger to pan. Move two fingers together to pan, and spread or pinch them to zoom at the same time. Lift either finger to continue dragging with the other. Tap a player marker to open the inspector.

**Settings → Layers** controls grenade markers, dropped equipment, and C4 independently. Grenades use type-specific markers and deployed smoke uses a translucent gray circle around its reported location. The circle is an estimate of the smoke's footprint. Dropped weapons, grenade pickups, and supported gear such as defuse kits have labeled diamond markers.

**Settings → Camera → First-person boxes** replaces the top-down map with boxes projected from the local player's reported eye position and angles. The view assumes a 90° horizontal field of view, standing eye and body heights, and draws every eligible player through map geometry. It is a projection of known positions, not a visibility check, and it needs the local player's eye angles.

**Settings → Display → Transparent background** removes the page, map, panel, and control backgrounds so the canvas can be overlaid on other windows or captured as a browser source.

**Settings → Marker colors** saves your palette in the browser. Turn on **Competitive teammate colors** to use CS2's assigned colors for living teammates when available. Your teammate color applies when no assignment is available. The local player, enemies, and dead players keep their own settings.

Sladar starts on loopback with sharing off. Open **Hosting** on the local page to share over your local network or publish a password-protected HTTPS link with Tailscale Funnel. Enter your own password or leave the field blank to generate one for the session.

## More

- [Security and hosting setup](docs/security.md)
- [Automatic map detection and custom maps](docs/map-packs.md)
- [Architecture and HTTP API](docs/architecture.md)
- [Development and test commands](docs/development.md)
- [Verification status](docs/verification.md)
- [Map artwork attribution](web/maps/ATTRIBUTION.md)

## License

[GNU General Public License v3.0](LICENSE)
