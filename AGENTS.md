# Sladar agent guide

## Mission

Sladar is a standalone, read-only CS2 radar. A small C++20 process collects value-only game snapshots and serves an embedded, dependency-free web application over HTTP/SSE, on loopback by default. Demo mode exists for development and must never be presented as live collection.

Read `docs/architecture.md`, `docs/research/bindings.md`, `docs/security.md`, and `docs/map-packs.md` before changing the corresponding subsystem.

## Public repository and sensitive information

Treat Sladar as a public, open-source project. Assume every tracked file and commit will be publicly visible.

- Keep credentials, tokens, passwords, private keys, personal information, and other sensitive data out of Git.
- Keep sensitive files outside the checkout whenever possible. If local work requires a sensitive file in the checkout, add its path to `.gitignore` before placing it there and verify that it is ignored and untracked.
- Use redacted or synthetic values in committed examples, tests, screenshots, logs, and research artifacts.

## Non-negotiable invariants

- Game access is read-only: no injection, hooks, `ptrace`, engine calls, signals, or writes to CS2 memory.
- No field-offset fallback literals in production. Resolve schema descriptors and unique signatures for the attached build; fail ambiguous or missing bindings with a specific diagnostic.
- Never retain game pointers between captures. Validate handle serials again after copying an entity.
- Entity traversal is bounded: 64 player slots, 64 chunks × 512 identities, 32-byte schema fields, bounded strings and HTTP requests.
- Publish complete value snapshots. Do not expose native pointers or references to collector-owned memory through the API.
- Listen on loopback by default. Do not add unauthenticated non-loopback exposure, remote URL fetching, arbitrary file serving, telemetry, CDN assets, or browser auto-launch.
- **View cones are not wall visibility.** Do not label angle projections as ray-traced line of sight. `spotted` is engine-reported state only.
- Demo data is deterministic and only enabled by `--demo`. Never silently substitute demo data when attachment or discovery fails.

## Coding style

- C++20, standard library and OS APIs only unless the build documentation explicitly adds a dependency.
- Project declarations live in `sladar` or a nested namespace. Use lowercase `snake_case` for project identifiers and filenames. Private members end in `_`.
- Use `#pragma once`, four-space indentation, 120 columns, and left-aligned pointers/references. Format changed C++ with `clang-format -i`.
- Keep platform APIs inside the memory/server backends. Feature and UI code must not include platform headers.
- Avoid allocations and copies in polling/render loops. Reuse buffers where ownership remains clear; do not optimize by removing bounds or handle checks.
- Web code is vanilla HTML/CSS/JavaScript. No package manager, framework, external fonts, remote scripts, or bundler. Use `textContent` for game strings.
- Do not create a second configuration system. Browser presentation preferences belong in the existing versioned local-storage object; native runtime options belong in the CLI.

## Binding updates

1. Record the exact module path and SHA-256 in `docs/research/bindings.md`.
2. Use REA for installed-artifact questions when available. Preserve Evidence IDs and distinguish static analysis from live observation.
3. Treat `cs2ez` and other repositories as research references, not code to vendor or current offsets to copy.
4. Require exactly one signature match and validate the decoded target's region and permissions. Schema names must match exactly and offsets must be inside the owning class.
5. Keep optional features optional. Armor, eye angles, and spotted state must fail independently; core player/position discovery must fail closed.
6. Update synthetic fixtures to use unrelated offsets. Tests must prove decoding and validation, not reproduce a recorded build's constants.
7. Recheck in an offline `-insecure` bot match before claiming live compatibility.

## Project map

| Path | Responsibility |
| --- | --- |
| `src/model.h` | Value-only snapshot and map calibration types |
| `src/source.h` | Live/demo source interface |
| `src/memory.*` | Linux process attachment and bounded read-only copies |
| `src/schema.*` | Remote masked-signature and schema descriptor resolution |
| `src/collector.*` | Entity/pawn/weapon/projectile traversal |
| `src/json.*` | Stable API serialization |
| `src/server.*` | Bounded HTTP and SSE, LAN authentication, and loopback-only GSI |
| `src/demo.*` | Deterministic development source |
| `src/main.cpp` | CLI, polling publication and signal lifecycle |
| `src/web_assets.h` | Generated embedded-asset interface |
| `web/` | Canvas radar, roster, inspector, settings and diagnostics |
| `tools/check_browser.py` | Repeatable Chromium smoke test using the embedded demo |
| `tools/verify_bindings.cpp` | Offline ELF PT_LOAD reader exercising the production resolver |
| `tests/` | Synthetic schema, JSON and real loopback-server tests |
| `docs/` | Operator and maintainer contracts |

CMake embeds the HTML, CSS, JavaScript, and map SVGs during configuration. Re-run CMake after adding or renaming a web asset; existing files are configure dependencies.

## Verification

For a normal change, run the narrowest relevant checks after the last edit:

```sh
cmake --preset dev
cmake --build --preset dev
ctest --preset dev
```

Use `python3 tools/check_browser.py` as the repeatable Chromium smoke test. Run `sladar --demo` for UI work and verify the actual page in a browser at desktop and narrow widths. Exercise connection errors, settings persistence, roster selection, every layer toggle, zoom/pan/rotation, calibrated map loading, and unsupported-map 404s. Do not substitute source inspection for browser evidence.

For memory changes, run the synthetic schema test and inspect for accidental write APIs. A static signature match is not live verification. If CS2 is not running, report live validation as pending rather than manufacturing a success claim.

## Documentation

Update operator documentation when CLI, routes, settings, map metadata, or support changes. Update binding research whenever a signature, schema family, artifact digest, or verification result changes. Keep limitations beside the feature claim; do not hide them in session logs or generated build output.

## Git conventions

- Follow [Conventional Commits](https://www.conventionalcommits.org/en/v1.0.0/). Use `type: summary` or `type(scope): summary` with a lowercase type, optional lowercase scope, and a short imperative summary. Examples: `feat: add map selection`, `fix(server): close idle streams`, and `docs: simplify the readme`.
- Use `feat` for features and `fix` for bug fixes. Use `docs`, `test`, `refactor`, `perf`, `style`, `build`, `ci`, `chore`, or `revert` as appropriate.
- Flag breaking changes with `!` before the colon or a `BREAKING CHANGE:` footer. Explain what callers need to change.
- Keep commits focused. Review the staged diff and exclude credentials, machine-local settings, and generated files before committing.
