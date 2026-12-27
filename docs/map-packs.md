# Map artwork and custom packs

Pick **Auto** to follow CS2's Game State Integration (GSI) map reports. You can also select a map
manually, and the browser remembers that override. Built-in calibrated SVGs are bundled from
[setpos.gg](https://setpos.gg/) and served locally. See [source URLs and attribution](../web/maps/ATTRIBUTION.md).

## Enable automatic detection

Create `game/csgo/cfg/gamestate_integration_sladar.cfg` inside your CS2 installation:

```text
"Sladar"
{
    "uri" "http://127.0.0.1:8380/api/gsi"
    "timeout" "1.0"
    "buffer" "0.1"
    "throttle" "0.5"
    "heartbeat" "5.0"
    "auth" { "token" "REPLACE_WITH_YOUR_TOKEN" }
    "data" { "map" "1" }
}
```

Generate a token file with private permissions:

```sh
(umask 077; mkdir -p "$HOME/.config/sladar" && set -C && openssl rand -hex 24 > "$HOME/.config/sladar/gsi-token")
./build/sladar --gsi-token-file "$HOME/.config/sladar/gsi-token"
```

Copy the same token into the CS2 configuration. Restart CS2 to load the file, then select **Auto** in Sladar.
The URI must point to Sladar over loopback. Update the port to match `--port` when needed. For LAN hosting
with GSI, enable **Hosting → Local network** on the local radar page and keep the GSI URI on `127.0.0.1`.

When Auto is selected, the radar identifies whether GSI needs setup, is waiting for its first report,
reports no active map, or has stopped sending updates. If it stays on the first report message during a
match, check the cfg file name, URI, and token. A menu report clears the detected map, as does a
15-second gap in reports. A manual selection stays in effect until you select **Auto** again. The Auto
option shows the detected map while a manual override is active.

[Valve Game State Integration reference](https://developer.valvesoftware.com/wiki/Counter-Strike:_Global_Offensive_Game_State_Integration)

## Built-in maps

| Map key | Artwork |
| --- | --- |
| `de_mirage` | Mirage |
| `de_dust2` | Dust II |
| `de_anubis` | Anubis |
| `de_inferno` | Inferno |
| `de_ancient` | Ancient |
| `de_nuke` | Nuke upper floor |
| `de_cache` | Cache |

The demo uses the key `demo_mirage`, which selects the same calibrated Mirage artwork with explicitly synthetic players. Unsupported maps retain value-only relative positions and an uncalibrated diagnostic.

## Custom map packs

For an unsupported map, supply a local overview image and calibration file, then start with `--maps /path/to/pack`. The overview's `name` is the map key offered by the toolbar. Use letters, digits, underscores, or hyphens.

```text
de_overpass/
├── overview.json
└── radar.png
```

`overview.json`:

```json
{
  "name": "de_overpass",
  "image": "radar.png",
  "positionX": -4831.0,
  "positionY": 1781.0,
  "scale": 5.2
}
```

The numeric values above illustrate the schema only; use calibration belonging to the actual image and game build.

## Coordinates

For an overview image, the unrotated source pixel is:

```text
x = (world.x - positionX) / scale
y = (positionY - world.y) / scale
```

`scale` must be finite and greater than zero. A custom `image` must be a relative file name inside the map directory; the server requires a regular file and rejects absolute paths, parent traversal, and symlinked files.
Custom artwork must be a static PNG, JPEG, or WebP up to 32 MiB and 4096 × 4096 pixels. Sladar checks the image container and dimensions at startup, and the browser decodes the image pixels.

Built-in assets are fixed at compile time. Custom mode serves one explicitly selected directory, not directory listings, remote URLs, or arbitrary filesystem paths.

## Reading the map from game memory

The project has no verified memory binding for the current map. A future optional binding
would need a stable source for the active level name, a unique build-specific resolver, a bounded
string read, and menu, disconnect, and map-transition checks in an offline bot match. An installed
map list or a map name found as a static string provides no evidence that the map is active.
