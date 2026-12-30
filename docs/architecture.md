# Architecture

## Runtime shape

`sladar` is a standalone 64-bit C++20 process. It does not inject a library, install hooks, call engine functions, or write to CS2. At startup the server listens on `127.0.0.1` at the configured port, which defaults to `8380`. The local Hosting panel activates separate authenticated listeners for LAN sharing and a foreground Tailscale Funnel session.

```mermaid
flowchart LR
    CS2[CS2 process] -->|read-only memory| M[process_memory]
    M --> R[schema and signature resolver]
    R --> C[bounded snapshot collector]
    C --> P[latest immutable publication]
    D[deterministic demo source] --> P
    P --> S[HTTP and SSE server]
    S --> W[embedded canvas web application]
    X[embedded setpos radar catalog] --> S
    Y[optional custom map pack] --> S
```

## Data flow

1. Automatic discovery finds the exact `cs2` process and retries until attachment succeeds. While attached, the worker checks the process name and Linux start time before capturing. It retries discovery every two seconds while detached and reports ambiguity if multiple candidates can attach. Attachment resolves `libclient.so` regions and validates unique signatures and schema descriptors.
2. A worker captures a complete value snapshot at the configured interval. No game pointers survive a capture.
3. The collector publishes one immutable encoded frame per snapshot. HTTP and SSE share the same JSON. Publishing wakes the SSE workers, and each worker picks up the latest frame when it is ready to send. Health reads source, degradation, sequence, and publication age from the same frame.
4. The browser loads radar artwork and calibration using its remembered manual selection or the latest authenticated GSI map report. The server sends GSI changes on the snapshot stream independently of collector publication. Unsupported maps can use one explicit `--maps` directory.
5. The browser rasterizes the selected SVG once and draws decoded custom raster images directly. It renders view-direction cones, positions, equipment and world items. For continuing players and moving items, the canvas interpolates positions and available facing angles from their last drawn poses toward the latest snapshot. A rolling average of arrival intervals sets the duration between 32 and 150 ms. New entities and discontinuities such as large position jumps, reconnects, and source or map changes snap to the latest reading. The roster and inspector use the current snapshot directly. The browser and system reduced-motion settings disable interpolation.
6. The Players, Settings, and host-only Hosting icons toggle views in one collapsible side panel. The canvas handles its own pointer gestures and combines both fingers' movement once per animation frame. The map scales around the two-finger midpoint while that midpoint pans the map. Zoom persists with the other browser presentation settings.
7. The optional **Enemy box view** disables the map and projects estimated player bounds for living enemies in screen space from the local player's camera (position plus reported eye angles and a browser FOV setting). Tapping a box selects that player in the roster.

## Source boundaries

| Component | Contract |
| --- | --- |
| `src/memory.*` | Read-only process attachment, region inventory and bounded copies |
| `src/schema.*` | Unique signature/schema resolution and validated runtime bindings |
| `src/collector.*` | Bounded entity traversal and value-only snapshots |
| `src/server.*` | HTTP/SSE, loopback-managed authenticated network sharing, loopback GSI, and embedded or configured map artwork |
| `src/json.*` | Stable wire representation and escaping |
| `src/demo.*` | Deterministic development data, enabled only by `--demo` |
| `web/` | Dependency-free canvas UI and local presentation settings |

## Concurrency and limits

Entity scans cover at most 64 player slots and 32,768 identities. Identity chunks are copied once per capture instead of issuing one remote-read syscall per slot; copied records still require direct handle revalidation before publication. Schema resolution occurs at attachment, not every frame. Request headers, client count, names and copied strings are bounded. Server shutdown joins its worker and client threads. The UI uses one event stream and does not allocate a timer per player.

## Line of sight

The UI's **View cones** are projections of reported eye angles. They are not ray casts and do not prove that a player can see through map geometry. An external read-only process must not invoke the engine's trace functions. `spotted` is only the engine-reported state when its optional schema binding and read are available. Missing values remain unavailable through the API and browser.

## Enemy box view

When **Settings → Enemy box view** is enabled, the browser stops drawing the calibrated map, grid, world items, and radar markers and renders a dark perspective view with a center crosshair. It builds the camera basis from the local player's position (offset by an estimated eye height), yaw, and pitch from the same value snapshot, then projects the eight corners of an estimated player box for each living enemy. Only enemies in front of the near plane receive a box; dead players, teammates, and targets beyond an active maximum range are excluded. Name, distance, weapon, and health-bar display follow the existing layer toggles.

Player height, width, and eye height are estimates in world units, and the horizontal FOV is a browser presentation setting. The projection does not read map geometry or perform visibility traces, so a box never proves line of sight. If the local player's eye angles are unavailable, no boxes are drawn and the diagnostic explains the missing angles.

## Platform scope

The current live backend targets x86-64 Linux CS2 through `process_vm_readv`. CMake rejects non-Linux and 32-bit targets. The live resolver uses x86-64 instruction signatures.

## HTTP API

Snapshots and read-only routes use `GET`. The hosting controls and optional GSI receiver accept `POST` on the local admin listener. The default origin is `http://127.0.0.1:8380`.

| Route | Purpose |
| --- | --- |
| `/api/health` | Source and service health, including diagnostics. |
| `/api/snapshot` | The latest complete radar snapshot as JSON. |
| `/api/stream` | The same snapshot stream over SSE for live UI updates. |
| `GET /api/lan`, `POST /api/lan` | Reads or changes LAN sharing on the host. |
| `GET /api/funnel`, `POST /api/funnel` | Reads or changes the managed Funnel session on the host. |
| `POST /api/gsi` | Receives local CS2 map updates when enabled. |
| `/api/maps` | Available built-in and configured custom map keys. |
| `/api/map?map=MAP` | Metadata and calibration for the requested built-in or custom map. |
| `/api/map/image?map=MAP` | The requested map's calibrated overview image. |

The hosting routes require the local admin listener, loopback at both ends of the socket, and the
`X-Sladar-Settings: 1` header. A POST also requires a matching HTTP `Origin` and an
`application/json` body with `{"action":"enable","password":"…"}` or `{"action":"disable"}`.
An omitted or empty password generates new credentials. The response contains `enabled`,
`urls`, and `generatedPassword`. The last field is empty when sharing is off
or a custom password is in use. Funnel also returns `available` for CLI availability,
`starting` during asynchronous startup, and `error` for setup or runtime diagnostics.

`/api/snapshot` and SSE include a `source` of `waiting`, `live`, or `demo`. Unavailable armor, eye angles, spotted state, and `competitiveColor` are JSON `null`. Competitive color values 0–4 correspond to blue, green, yellow, orange, and purple. `/api/snapshot` and SSE expose `degraded` when the live collector detects an incomplete entity scan. `/api/health` exposes the same flag and reports `snapshotAgeMs`, the time since publication. `live: true` means a healthy live capture was published less than three seconds ago. The browser marks a silent stream **Stale** after three seconds.

World items have a `kind` of `grenade`, `bomb`, or `equipment`. Grenade items include `grenadeType` and `smokeActive`. The latter is a boolean for smoke when the client effect bit is readable and `null` otherwise. Active smoke uses the validated detonation position when available, with the scene origin as a fallback. The browser draws an estimated circular footprint. Burning Molotovs and incendiaries appear as ground fire markers at the inferno entity's origin. Flashbangs, HE grenades, and decoys have markers for as long as the client exposes their projectile entities. Equipment pickups require a readable unowned handle both before and after the position copy.

The stream sends a separate `map-source` event when a connection opens and whenever GSI map status changes. Its data is `disabled`, `waiting`, `menu`, `expired`, or `map <key>`. The snapshot's `map` field still carries the map known at publication.

Map routes return not-found for unsupported maps; they do not provide arbitrary file access, remote URLs, or directory listings.
