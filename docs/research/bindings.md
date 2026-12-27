# CS2 binding evidence

## Current artifact

REA opened the installed Linux target on 2026-11-30:

| Artifact | SHA-256 |
| --- | --- |
| `/data/SteamLibrary/steamapps/common/Counter-Strike Global Offensive/game/csgo/bin/linuxsteamrt64/libclient.so` | `b58d892e6385e55e4574fe259af7ab7d88b6c683ff27e2ec423aa474ad6096d9` |

This is newer than the digests recorded in the `cs2ez` reference notes. Values from those notes are research leads only and are not compiled as fallback offsets. The maintainer confirmed successful collection in multiple live matches. The client digest for those sessions was unspecified. See [verification status](../verification.md).

REA 7.0.0 / Ghidra 12.2 completed a full initialized-memory masked-byte search against this client. Evidence `ev_a9069a027f26643e34029a62d5984deae2763a08109188e04131878e0c827e44` records exactly one entity-system signature match at `0x182769b` in `.text`, with complete search coverage. The exported 45,563-byte, four-record Evidence bundle is retained at `docs/research/rea-evidence.json`; the native session was exported, closed and reset.

On 2026-11-30, the reference project's read-only `verify_discovery` completed against this exact client and the installed `libscenesystem.so`. It confirmed unique decodings for the entity-system global (`0x48e5bf0`), local-controller global (`0x48d1538`), entity-list displacement (`0x10`), pawn handle (`0x83c`), scene-node origin (`0xc8`), armor (`0x2d90`), player name (`0x87c`), active weapon (`0x60`), and weapon services (`0x1278`) on this build. These are recorded observations, never production fallback constants. Engine code was not loaded or executed. Raw metadata inspection also found `m_angEyeAngles`, `m_entitySpottedState`, `m_bSpotted`, `CGameSceneNode`, `m_vecAbsOrigin`, and the projectile/C4 designer names used by collection.

Sladar's own `sladar_verify` subsequently resolved this exact file without loading engine code: entity system `0x48e5bf0`, local controller `0x48d1538`, identity size `0x70`, eye angles `0x44d0`, spotted-state parent `0x2d48`, and nested spotted boolean `0x8`; the other core values matched the reference verifier. Synthetic fixtures independently cover the schema-first pawn-handle instruction fallback and zero-based nested-state adjacent decoder. A repeat static verification after adding the full-width and optional field checks passed against the same SHA-256.

On 2026-12-01, `sladar_verify` resolved four new optional fields against the same SHA-256 without loading engine code. The competitive color was at `0x9d8`, the smoke effect flag at `0x12ec`, the smoke detonation position at `0x1300`, and the incendiary flag at `0x12cc`. The installed `pak01` archive's `resource/csgo_english.txt` identifies `Competitive_TeamColor_0` through `Competitive_TeamColor_4` as Blue, Green, Yellow, Orange, and Purple. Static strings also include `inferno` and the designer names for defuse-kit and armor pickups. Offline bot-match verification of grenade effects, dropped equipment, and competitive assignments is pending.

## Linux runtime mappings

For the recorded client digest, both globals land in the zero-filled portion of the final writable
`PT_LOAD`. The ELF verifier already includes that portion through `p_memsz`. Linux reports its full
zero-fill pages as anonymous mappings, which the previous pathname-only live resolver omitted.
The Linux backend now reads the mapped ELF headers and validates the last file-backed page and its
file offset before attributing the contiguous, private read/write zero-fill range to the module.
Attribution ends at the segment's `p_memsz` boundary. Schema metadata can reside in readable
non-executable mappings, including read-only RELRO pages. Global pointer slots still require
read/write permissions.

The Linux regression fixture checks anonymous zero-fill attribution, the exact segment boundary,
and rejection of a read-only tail. The production resolver also passed offline verification against the
installed SHA-256 above after the mapping change.

## Reference provenance

The `cs2ez` source and research documents supplied the descriptor layout, entity ownership model, initial signatures, and field names. Its implementation is not vendored. REA is used separately against the installed binary for target identity and native investigation.

## Descriptor model

The Linux schema representation used by the resolver has these validated structural rules:

| Record | Facts |
| --- | --- |
| Class descriptor | Name pointer `+0`; total size `uint32 +24`; field count `uint16 +28`; field table pointer `+40` |
| Field descriptor | 32-byte stride; name pointer `+0`; instance offset `uint32 +16` |
| `CEntityIdentity` | Size comes from its class descriptor; handle follows entity/class pointers at `+16` on this 64-bit ABI |
| Entity list | 64 chunks × 512 identities; player controller slots 1–64; handle index mask `0x7fff` |

Class and field names must match exactly. Classes and requested fields must be unique. Resolution validates the full width and alignment of each field read against its owning class, or against the derived controller for a pawn-handle instruction fallback. Invalid optional armor, eye-angle, and spotted fields stay unavailable independently. Zero, duplicate, unaligned, out-of-range, unreadable, or cross-module pointers fail resolution. Structural ABI facts are named and bounded; field offsets are never literals in production code.

## Initial signature leads

| Binding | Linux masked pattern | Decode |
| --- | --- | --- |
| Entity-system global | `4C 63 ? ? ? ? ? 48 89 1D ? ? ? ?` | Signed relative 32-bit operand at match `+10`, relative to operand `+4` |
| Entity chunk list | `4C 8D 6F ? 41 54 53 48 89 FB 48 83 EC ? 48 89 07 48` | Signed byte at match `+3` |
| Local-controller global | `48 83 3D ? ? ? ? ? 0F 95 C0 C3` | Signed relative 32-bit operand at match `+3`, relative to operand `+5` (including the compare immediate) |

Every pattern must match exactly once in executable client regions. Global targets must land in readable/writable client data. A game update that removes or duplicates a match produces a diagnostic, not a guessed address.

## Required field families

| Data | Schema owner / field |
| --- | --- |
| Controller → pawn | `CBasePlayerController::m_hPlayerPawn` when described; otherwise unique `84 C0 75 ? 8B 8F ? ? ? ?` with signed offset at `+6` |
| Player name | `CBasePlayerController::m_iszPlayerName` |
| Health / life / team | `C_BaseEntity::m_iHealth`, `m_lifeState`, `m_iTeamNum` |
| Scene node | `C_BaseEntity::m_pGameSceneNode` |
| Position | `CGameSceneNode::m_vecAbsOrigin` |
| Armor / eye angles | `C_CSPlayerPawn::m_ArmorValue`, `m_angEyeAngles` |
| Weapon service / active weapon | `C_BasePlayerPawn::m_pWeaponServices`; `CPlayer_WeaponServices::m_hActiveWeapon` |
| Ownership / designer name | `m_hOwnerEntity` beside `m_MoveCollide`; `m_designerName` beside `m_flags` |
| Engine-reported spotted state | `C_CSPlayerPawn::m_entitySpottedState` plus `CEntitySpottedState::m_bSpotted` or the unique `m_bSpotted`/`m_bSpottedByMask` adjacent pair (zero-based nested boolean), optional |
| Competitive color | `CCSPlayerController::m_iCompTeammateColor`, optional signed 32-bit slot in 0–4 |
| Smoke effect | `C_SmokeGrenadeProjectile::m_bDidSmokeEffect` and `m_vSmokeDetonationPos`, individually optional |
| Incendiary projectile | `C_MolotovProjectile::m_bIsIncGrenade`, optional. The shared projectile carries this flag for incendiaries. |

Names identify metadata, not fixed addresses. If the installed build changes a field or class name, the resolver reports the failed family. Optional armor, angles and spotted data do not substitute invented values.

## Verification ladder

1. **Synthetic tests:** unrelated addresses and offsets prove descriptor parsing, signature decoding, handle validation and bounded traversal.
2. **Installed static inspection:** REA and local read-only tools inspect the exact installed artifact; static success does not prove in-game behavior.
3. **Offline live check:** attach to an `-insecure` local bot match, compare positions/names/weapons/grenades with observed play, disconnect and reconnect.

Only the first two levels are appropriate for agent automation without a running game. Never represent synthetic snapshots or the demo district as live CS2 evidence.
