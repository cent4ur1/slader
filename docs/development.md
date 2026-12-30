# Development

Read [AGENTS.md](../AGENTS.md), [architecture](architecture.md), [security](security.md), and [binding research](research/bindings.md) before changing their corresponding subsystems. Keep the live collector, deterministic demo, value-snapshot API, and browser presentation as separate layers.

## Setup

Use a 64-bit Linux environment with a C++20 compiler, CMake 3.24 or newer, and Ninja. Use a local browser for UI verification and an offline `-insecure` CS2 bot match only for the final live-validation stage.

Configure and build with tests enabled:

```sh
cmake --preset dev
cmake --build build
```

The project uses C++20 and OS/standard-library APIs for native code, and vanilla HTML, CSS, and JavaScript for the UI. Do not add a package manager, framework, bundler, CDN, external font, telemetry, or a second settings system.

| Path | Responsibility |
| --- | --- |
| `src/model.h` | Value-only snapshots and map calibration |
| `src/memory.*`, `src/schema.*` | Linux read-only access and runtime binding resolution |
| `src/collector.*` | Bounded entity traversal and snapshot construction |
| `src/json.*` | Stable JSON representation shared by HTTP and SSE |
| `src/server.*` | Bounded HTTP/SSE service and embedded assets |
| `src/demo.*` | Deterministic synthetic source, enabled only by `--demo` |
| `web/` | Radar, roster, inspector, settings, and diagnostics |
| `tests/` | Synthetic schema/JSON tests and real loopback-server tests |

## Focused tests

Build the corresponding test target, then run only the relevant CTest entry while iterating:

```sh
cmake --build build --target sladar_schema_test
ctest --test-dir build -R '^schema$' --output-on-failure
```

```sh
cmake --build build --target sladar_json_test
ctest --test-dir build -R '^json$' --output-on-failure
```

```sh
cmake --build build --target sladar_server_test
ctest --test-dir build -R '^server$' --output-on-failure
```

- `schema`: synthetic descriptors, masked signatures, handle validation, and bounded traversal. Fixtures must use unrelated addresses and offsets, not constants copied from a recorded game build.
- `json`: stable field serialization, snapshot contents, and escaping of game-controlled strings.
- `server`: real loopback HTTP/SSE behavior, bounded requests, embedded assets, and map-pack failures.

For memory changes, also inspect the backend for accidental write, injection, hook, signal, `ptrace`, or engine-call APIs. Run the production resolver against the installed ELF without executing it:

```sh
cmake --build build --target sladar_verify
./build/sladar_verify "/path/to/game/csgo/bin/linuxsteamrt64/libclient.so"
```

The verifier maps each `PT_LOAD` segment's virtual addresses and file offsets independently and zero-fills BSS. A passing synthetic test or static signature match is not live verification.

## Demo UI workflow

Start the explicit synthetic source:

```sh
./build/sladar --demo
```

Open <http://127.0.0.1:8380>. Use demo entities and calibrated Mirage artwork as synthetic browser evidence, and never add an automatic demo fallback for attachment or binding failures.

Run `./build/sladar --help` for the CLI option reference. Running `./build/sladar` starts live discovery, which retries every two seconds while detached and reconnects after CS2 restarts. If discovery finds multiple eligible processes, close the extra sessions. See [verification status](verification.md) for the current live test status.

Agents can run the same Chromium smoke test from the repository root:

```sh
python3 tools/check_browser.py --screenshots /tmp/sladar-ui
python3 tools/check_browser.py --lan
```

It needs Python 3, Chromium, and a matching ChromeDriver. These are development tools only. The browser harness’s `--lan` option exercises the **Hosting** panel on desktop and narrow layouts. It checks LAN access through a non-loopback IPv4 address and tests Funnel controls with a simulated Tailscale CLI. The test host needs an active IPv4 interface. CI runs both smoke modes and runs CTest separately with ASan and UBSan.
Use `--no-sandbox` only in an isolated environment where Chromium's own sandbox cannot start.
The harness chooses temporary ports and stops its children. Run the synthetic GSI checks with
CS2 closed or with the harness isolated from the game process. Run the manual checks below for
interactions outside the smoke test. Socket creation and Linux process reads need an environment
that permits them. A sandbox-denied native test should be reported as blocked if a permitted run is unavailable.

Exercise the actual browser page after UI changes:

1. Confirm players, equipment, grenades/C4, roster selection, and the inspector stay synchronized as snapshots arrive.
2. Toggle every layer independently and verify zoom, pan, and rotation, including reset behavior where provided. On a touchscreen, check simultaneous pan and pinch and keep dragging after lifting either finger. Verify **Enemy box view** disables the map, draws only enemies in front of the local camera, responds to the FOV setting, keeps box selection working, and restores the map when switched off.
3. Switch between Players and Settings at desktop and narrow widths. Check panel scrolling, marker selection, and Escape focus return.
4. Reload the page and confirm presentation settings persist in the existing versioned `localStorage` object.
5. Exercise stream interruption, attachment diagnostics, and map-image/map-metadata 404 responses. The UI must preserve a useful diagnostic state rather than fabricate data.
6. Check keyboard-only operation and the accessibility requirements below. Verify that Reduce motion disables marker interpolation and the drawer entrance animation.

## Adding a snapshot field end to end

1. **Define the value contract.** Add the field to the appropriate value type in `src/model.h`. Do not expose native pointers, references, collector-owned containers, or game addresses through the API.
2. **Resolve and collect it.** Record the exact schema owner and field name in `docs/research/bindings.md`, resolve it through `src/schema.*`, and copy it in `src/collector.*` within existing bounds. Revalidate entity-handle serials after copying an entity; never retain a game pointer for the next capture.
3. **Classify failure behavior.** Keep optional features independent. Armor, eye angles, and spotted state must not displace core player/position discovery with invented values. Core binding failures must remain explicit and fail closed.
4. **Extend deterministic coverage.** Update `src/demo.*` so the UI can exercise the field without live collection. Extend synthetic collector/schema fixtures with unrelated offsets and add empty, unavailable, and boundary cases where applicable.
5. **Serialize one representation.** Add stable JSON output in `src/json.*`; HTTP snapshots and SSE updates must use the same representation. Update `tests/json_test.cpp` for the field and for escaping or optional behavior as relevant.
6. **Render deliberately.** Consume the field in `web/app.js` without injecting game strings as HTML; use `textContent`. Add roster/inspector text or a canvas layer as appropriate, with an independent presentation preference only when the feature needs one. Store that preference in the existing versioned settings object.
7. **Verify every layer.** Run the focused schema/JSON/server tests affected by the change, inspect the demo in a browser at desktop and narrow widths, then run the full verification ladder before release.

## Binding update workflow

A game update is a new binding-investigation task, not a request to paste replacement offsets.

1. Record the exact installed module path and SHA-256 in `docs/research/bindings.md`. Preserve REA Evidence IDs when REA is available, and distinguish static artifact observations from live behavior.
2. Treat `cs2ez` and other repositories as research references only. Do not vendor their implementation or compile their current offsets as fallbacks.
3. Require exactly one masked-signature match in executable client regions. Decode the target and validate its region and permissions; zero, duplicate, or invalid matches produce a specific diagnostic.
4. Match schema class and field names exactly. Validate descriptor pointers, field sizes, alignment, and offsets within the owning class. Production code must not contain field-offset fallback literals.
5. Preserve bounded traversal: 64 player slots, 64 chunks × 512 identities, 32-byte schema fields, and bounded copied strings. Optional armor, angle, and spotted bindings fail independently; core discovery fails closed.
6. Update synthetic fixtures to unrelated offsets and prove descriptor parsing, signature decoding, handle validation, and bounded traversal rather than reproducing a recorded build's constants.
7. Recheck the exact build in an offline `-insecure` bot match. Compare names, positions, teams, health, weapons, grenades, and C4 against observed play; test disconnect and reconnect. Until then, state that live compatibility is pending or not established.

See [binding research](research/bindings.md) for the current artifact identity, structural rules, and evidence status.

## UI accessibility and responsive behavior

The canvas is a visualization, not the only accessible representation of player data.

- Use semantic controls with accessible names, visible keyboard focus, and keyboard operation for roster selection, inspector access, layer toggles, settings, zoom, pan, and rotation. Do not make pointer gestures the only route to an action.
- Keep roster and inspector content available as text. Do not encode team, health, spotted state, or selection by color alone; maintain readable contrast and a non-color indicator.
- Give connection and binding diagnostics readable status text. Announce meaningful state changes without creating a screen-reader announcement for every animation frame.
- Respect reduced-motion preferences and avoid unnecessary flashing. Keep touch targets and control spacing usable on narrow screens.
- Reflow controls and textual panels at narrow widths without horizontal page overflow or hiding essential diagnostics. Verify resizing, browser zoom, keyboard navigation, and high text magnification in the actual page.
- Use `textContent` for names and other game-controlled strings. Keep all assets local and embedded; do not add remote UI dependencies.

## Embedded assets and reconfiguration

CMake reads `web/index.html`, `web/styles.css`, `web/app.js`, and `web/maps/*.svg` at configure time and generates `build/generated/web_assets.cpp`. Edit files under `web/`, never the generated source.

Existing embedded files are CMake configure dependencies, so building after an edit triggers reconfiguration and regenerates the embedded bytes. The generated source keeps its timestamp when the bytes are unchanged. The SVG glob tracks map files. When adding a map, also update the calibrated catalog in `src/server.cpp`. Reconfigure explicitly after asset renames:

```sh
cmake --preset dev
cmake --build build
```

Do not introduce a runtime asset directory, remote URL loading, or arbitrary filesystem serving to avoid embedding.

## Verification ladder

Current observed results are indexed in [verification status](verification.md). Use the narrowest relevant check while developing, then complete every applicable rung after the last edit. Record what was actually exercised; do not infer a higher rung from a lower one.

1. **Synthetic and loopback verification**

   ```sh
   cmake --preset dev
   cmake --build build
   ctest --test-dir build --output-on-failure
   ```

2. **Browser verification:** run `--demo` and complete the UI workflow above at desktop and narrow widths, including errors, persistence, all controls, and map-pack 404s. Source inspection is not browser evidence.
3. **Installed-artifact inspection:** record the exact module digest and use REA/local read-only tools for static binding questions. Static success does not prove in-game behavior.
4. **Offline live validation:** use an `-insecure` local bot match, compare displayed state with observed play, and verify disconnect/reconnect. If no suitable game session was tested, report live validation as pending.

## Release checklist

- [ ] Build succeeds from the documented CMake/Ninja configuration, and the full CTest run passes after the final edit.
- [ ] Demo and live sources remain distinct; failures never fall back to synthetic data.
- [ ] The browser checks cover desktop and narrow layouts, keyboard/accessibility behavior, settings persistence, every layer and transform, connection errors, and map 404s.
- [ ] Snapshot JSON and SSE remain value-only and consistent; bounds, handle checks, and read-only game access remain intact.
- [ ] The listener remains loopback-only by default, and authenticated for non-loopback hosting. GSI remains loopback-only. Web assets remain embedded and local.
- [ ] Embedded assets regenerate through CMake, and no generated web source was edited by hand.
- [ ] CLI options, routes, settings, map metadata, and operator limitations are documented where changed.
- [ ] Binding research names the exact artifact digest and separates synthetic, static, and offline-live evidence.
- [ ] Redistribution permission for the bundled artwork is recorded in `web/maps/ATTRIBUTION.md`.
- [ ] Live compatibility is claimed only for a build that passed the offline `-insecure` validation rung; otherwise the limitation is stated explicitly.
