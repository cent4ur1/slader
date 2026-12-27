# Verification status

Repository checks use the `dev` CMake preset. Installed-artifact checks refer to the exact client in [binding research](research/bindings.md).

| Check | Result |
| --- | --- |
| `cmake --preset dev` and `cmake --build --preset dev` | Passed. Reconfiguring unchanged assets leaves the build up to date. |
| `ctest --preset dev` | Passed. Synthetic checks cover full schema field bounds, independent optional fields, a mid-read weapon switch, degraded capture, JSON escaping, strict GSI, raster validation, loopback sharing controls, shared HTTP/SSE frames, and shutdown. |
| Clang AddressSanitizer and UndefinedBehaviorSanitizer | All three native tests passed. |
| `node --check web/app.js` | Passed. |
| `python3 tools/check_browser.py --lan` | Passed at desktop and narrow widths. Chromium checks cover the Players and Settings drawer, keyboard focus, two-finger pan and zoom, continuation with one finger, interpolation across a burst of snapshots, layer preferences, authenticated LAN sharing, and stale and reconnect states. Synthetic GSI coverage includes Auto selection, manual override, custom artwork, unsupported maps, menu clear, and expiry. |
| Demo SSE cadence (prior check) | At the default 50 ms interval, a short loopback sample measured 50.1 ms median with one and six subscribers. Median sequence step was one for both. |
| GSI POST to corresponding SSE update | At the default 50 ms capture interval, the median fell from 24.92 ms to 0.58 ms across 21 synthetic loopback updates per build. The measurement ends at the stream and excludes game reporting, image download, and rendering. |
| Demo canvas label measurements | In a three-second Chromium sample, both builds drew 180 frames. Calls to `measureText` fell from 1,440 to 5. |
| Embedded web assets | Compared every served HTML, CSS, JS, and SVG response byte for byte with its checked-in source. The generated C++ shrank from about 5.77 MB to 0.36 MB. |
| Runtime network sharing | Chromium exercised the switch at desktop and narrow widths. Tests through the host’s non-loopback IPv4 address covered Basic authentication, generated and custom passwords, bind failure and retry, rejection of remote settings and GSI requests, and disconnection of an active stream on disable. Testing used the host’s own network interface. |
| Tailscale Funnel hosting | Chromium exercised startup and stop in the Hosting panel on desktop and narrow layouts with a simulated Tailscale CLI. Checks covered missing CLI, sign-in, HTTPS, Funnel policy, operator permissions, port conflicts, password protection, SSE, rejection of local controls, and session loss. Public relay verification requires a signed-in, Funnel-enabled host and remains pending. |
| `sladar_verify` against installed `libclient.so` | Passed without executing engine code. |
| REA 7.0.0 / Ghidra 12.2 | Unique entity-system match recorded in `docs/research/rea-evidence.json`. |
| Live CS2 matches | The maintainer confirmed successful collection in multiple matches. The client digest and match configuration were unspecified. |

The grenade, dropped-equipment, and marker-color changes passed the native tests, installed-client static verification, and Chromium demo checks. The smoke tests exercised the grenade and equipment layers, gray smoke rendering, and custom and assigned colors on the radar and roster. An offline CS2 match check for these changes remains pending.

The [desktop](images/sladar-demo.webp) and [narrow-screen](images/sladar-demo-mobile.webp) screenshots show Chromium rendering the synthetic Mirage demo with calibrated setpos.gg artwork.

Touch gestures were exercised with Chromium touch input at a narrow viewport. Physical-device gesture testing is pending.
