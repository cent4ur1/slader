# CS2 anti-cheat — static findings on the Linux build

This document records what the shipped Linux client and server modules do about VAC, Steam
authentication, trust, and behavioural detection. Everything below is from static analysis of
the installed artifacts. No live session was run, so runtime effects are only claimed where the
code path is unambiguous.

## Artifacts analysed

| Artifact | SHA-256 |
| --- | --- |
| `game/bin/linuxsteamrt64/libengine2.so` | `b6f6f660cb1b0db114009e9a01d483f922e2016c2018af90f193f5e17b813559` |
| `game/bin/linuxsteamrt64/libtier0.so` | `d0b77c7c5631591197e0148d9e18aaed3c34e737fe8af65aad5e8698e834bd24` |
| `game/bin/linuxsteamrt64/libsteam_api.so` | `60ce1b9e142fa18d999c025b353c9faabfc45613bf350b03c38755d694649315` |
| `game/bin/linuxsteamrt64/cs2` | `a8a299b270218ffc4cfb83eaa6c2037df5837e3bbd93f541801babf33ff5ef13` |
| `game/csgo/bin/linuxsteamrt64/libclient.so` | `b58d892e6385e55e4574fe259af7ab7d88b6c683ff27e2ec423aa474ad6096d9` |
| `game/csgo/bin/linuxsteamrt64/libserver.so` | `03a9bf867f1582024e13f59810229f51bbc1158ea57de05421acf61980310a84` |
| `game/csgo/bin/linuxsteamrt64/libmatchmaking.so` | `a235cbb3e2dfcd79f0fe326bb36c5d639506ba8e4502c44652a6dd74fab90c8a` |
| `game/csgo/bin/linuxsteamrt64/libhost.so` | `1ab8300ab6a721df582663acf02d40db92a4d74c540606f094fc0b9b2f6e5488` |
| `~/.local/share/Steam/linux64/steamclient.so` | `744bfba676ac5155b8075f22cca7030d90a166761b2f5f17e54a7410d9ad8b92` |

`csgo/steam.inf`: `ClientVersion=2000950`, `PatchVersion=1.42.0.1`, `SourceRevision=11268945`,
`VersionDate=Nov 23 2026`.

REA 7.0.0 / Ghidra 12.2 opened `libengine2.so` (Evidence
`ev_58cf5bf12aac3adf8655bfdcac93f90d03a34ad27950cd25c3bee34e67fed682`) and `libserver.so`
(`03a9bf86…` above); engine2 strings and decompiled functions were read through REA. The session
Evidence bundle (367 records) is retained at `docs/research/rea-anti-cheat-evidence.json`. The
other modules were inspected with ELF disassembly, string offsets, and protobuf descriptor parsing.
Addresses cited as “engine2 Ghidra” are Ghidra virtual addresses (link-time address + `0x100000`
for these ELF files); addresses in `libserver.so`/`libclient.so` sections are link-time addresses
as printed by `objdump`/`strings`.

---

## 1. Where the anti-cheat lives

| Module | Anti-cheat role |
| --- | --- |
| `libengine2.so` | VAC-secure query, Steam auth ticket request, connect-message auth protocol, server-side `BeginAuthSession`, auth verdict policy, `sv_steamauth_*`, play-stat telemetry |
| `libserver.so` | VacNet/ML demo annotations (`VacNetShot`), VAC WebAPI key, trusted-server flag, cooldown/trust kicks, counter-strafe input-automation detector, live-VAC-ban match cancel |
| `libclient.so` | VacNet reviewer UI, Overwatch UI, trusted/untrusted launch UI, insecure-launch block reasons, account privacy |
| `libmatchmaking.so` | `CMsgGCHVacVerificationChange`, account flags (`vac_banned`, `trusted`), matchmaking session flags |
| `steamclient.so` | The actual VAC verdict source: exports `Steam_GSBSecure` (answers through an internal vtable slot `+0x70`); VAC otherwise appears only as GC message/status strings (`VAC beta`, `VACBanStatus2`, `k_EMsgGCHAccountVacStatusChange`), not as a named scanner export |

The important structural fact: in the shipped game modules, every VAC occurrence in the
string/descriptor inventory is either (a) an auth-session verdict from Steam, (b) a
disconnect-reason/localisation token, or (c) VacNet test data. The game-side VAC inventory contains
no module, hook, or debugger scan; the separate trusted-launch/file-verification UI (Section 5.3)
is the only integrity-themed surface found, and its Linux activity is unproven. Detection results
are delivered to the game as data, not computed by it.

---

## 2. The VAC session inside `libengine2.so`

### 2.1 Steam interfaces and vtable slots

`libsteam_api.so` thunks define the slot numbers; engine2 calls the same slots indirectly.
Verified by disassembling the thunks:

| Method | Slot |
| --- | --- |
| `ISteamGameServer::GetSteamID` | `+0x50` |
| `ISteamGameServer::BSecure` | `+0x48` |
| `ISteamGameServer::BeginAuthSession` | `+0xd0` |
| `ISteamGameServer::EndAuthSession` | `+0xd8` |
| `ISteamGameServer::UserHasLicenseForApp` | `+0xe8` |
| `ISteamGameServer::RequestUserGroupStatus` | `+0xf0` |
| `ISteamGameServer::LogOn` / `LogOnAnonymous` | `+0x28` / `+0x30` |
| `ISteamUser::GetSteamID` | `+0x10` |
| `ISteamUser::GetAuthSessionTicket` | `+0x68` |
| `ISteamUser::CancelAuthTicket` | `+0x88` |

Interface versions are `SteamGameServer014` (string at Ghidra `0x37dcee`) and `SteamUser023`
(Ghidra `0x3794f6`). `FUN_0055f770` (= accessor stored at `0xb82f10`) creates the game-server
interface with `FUN_003d8a00(user, "SteamGameServer014")`; decompiled:

```c
void FUN_0055f770(undefined8 *out) {
  uVar2 = FUN_003d8960();
  *out  = FUN_003d8a00(uVar2, "SteamGameServer014");
}
```

### 2.2 Ticket request (client)

`CSteam3Client::GetAuthSessionTicket` is `FUN_005b65a0`; it calls `CSteam3Client::GetAuthSessionTicket`
internals (`FUN_005f7db0`) which:

1. Cancels the previous ticket with `ISteamUser::CancelAuthTicket` when re-requesting.
2. Writes the local SteamID into the first 8 bytes of the ticket buffer (byte order adjusted for
   the platform).
3. Calls `ISteamUser::GetAuthSessionTicket(buffer+8, len-8, &handle)`.
4. Caches the handle/length at object offsets `0xf0`/`0x900`.

Therefore the ticket blob on the wire is `[8-byte SteamID][Steam ticket]`. This is confirmed on the
server side, which skips exactly 8 bytes when validating (see 2.5).

### 2.3 Connect message

Parsed from the protobuf descriptor in the binaries:

```
C2S_CONNECT_Message {
  uint32 host_version = 1;
  uint32 auth_protocol = 2;
  uint32 challenge_number = 3;
  fixed64 reservation_cookie = 4;
  bool low_violence = 5;
  bytes encrypted_password = 6;
  repeated CCLCMsg_SplitPlayerConnect splitplayers = 7;
  bytes auth_steam = 8;
  string challenge_context = 9;
  C2S_CONNECT_SameProcessCheck localhost_same_process_check = 10;
}
C2S_CONNECT_SameProcessCheck { uint64 localhost_process_id = 1; uint64 key = 2; }
```

`SendConnectPacket` (`FUN_005adca0`) chooses the auth protocol. Decompiled logic:

- Requested protocol `param_3` is used as-is unless it is `3`.
- If `3` (Steam auth) but the Steam user interface is missing or the account is anonymous
  (SteamID type bits `0xa0`/`0x40`), it logs `Not logged into Steam, Steam auth will fail` and
  still keeps `3`, except for local/loopback connection types, or when the client-state insecure
  byte (`+0xc4`) is set, where it falls back to `2`.
- Auth protocol `2` is therefore the insecure path; `3` is `PROTOCOL_STEAM`.

The server-side connect handler logs `Receiving C2S_CONNECT [protocol %u %u auth %d] from %s`
(engine2 Ghidra `0x602844`) and prints `loopback:<pid>` for connection type 4.

### 2.4 Server handshake and the secure flag

`FUN_005aeb40` (engine2 Ghidra) parses the connect message:

- host version into `client+0x98`;
- auth protocol byte into `client+0x9c`;
- if auth protocol is `3`, a 16-bit length/gate, the Steam ticket payload, then the secure/VAC
  claim byte;
- otherwise a 16-bit value followed by a secure byte; if that byte is set while auth protocol is
  not `3`, it logs
  `Server set secure flag in handshake, but did not use auth PROTOCOL_STEAM?`;
- afterwards, if the client claims secure and a Steam-side check (`FUN_0067e300`) fails, the client
  is disconnected with reason `0xa4` and the message
  `Secure host does not allow insecure connection.`

`0xa4` is `NETWORK_DISCONNECT_KICKED_INSECURECLIENT` (164), decoded from the disconnect enum
descriptor in the same binary.

### 2.5 Server-side ticket validation

`CSteam3Server::BeginAuthSession` (`FUN_0067fc40`, engine2 Ghidra) receives the ticket blob and:

- reads the 8-byte SteamID prefix and compares it with the client’s SteamID; mismatches log
  `S3: Client SteamID %s doesn't match SteamID %s from auth blob` or
  `S3: Client GetSteamIDForAuthSession doesn't match SteamID from auth blob`;
- stores a pending request keyed by SteamID with a timestamp;
- calls `ISteamGameServer::BeginAuthSession(ticket+8, len-8, steamid)`;
- handles the result codes:

| Result | Log | Meaning (SDK `EBeginAuthSessionResult`) |
| --- | --- | --- |
| 0 | – | OK, request accepted |
| 1 | `invalid ticket` | InvalidTicket |
| 2 | `Duplicate client connection` | DuplicateRequest |
| 3 | `invalid ticket ( old version )` | InvalidVersion |
| 4 | `ticket for the wrong game` | GameMismatch |
| 5 | `expired ticket` | ExpiredTicket |

Duplicate connections are allowed only when a `CommandLine()` boolean query on token `0xc8f0ffbc`
is true (`Duplicate connection allowed`). Pending requests older than **300 seconds** are swept.

### 2.6 The auth verdict and the kick policy

`CSteam3Server::OnValidateAuthTicketResponse` (`FUN_00681160`, engine2 Ghidra) handles
`ValidateAuthTicketResponse_t`. On success it logs `STEAM USERID validated`, rejects duplicate
authentications with reason 7, and calls `ISteamGameServer::RequestUserGroupStatus` (`+0xf0`).

On failure it calls the dispatcher `FUN_0067f8b0` with the `EAuthSessionResponse` code. Decompiled
mapping (verified by the case values):

| `EAuthSessionResponse` | Value | Server action |
| --- | --- | --- |
| `UserNotConnectedToSteam` | 1 | kick reason 9 (`STEAM_LOGON`), enforce-gated |
| `NoLicenseOrExpired` | 2 | kick reason 17 (`STEAM_OWNERSHIP`) unless special case |
| `VACBanned` | 3 | if Steam mode != LAN: kick reason 13 (`STEAM_VACBANSTATE`) immediately |
| `LoggedInElseWhere` | 4 | kick reason 14 (`STEAM_LOGGED_IN_ELSEWHERE`), enforce-gated |
| `VACCheckTimedOut` | 5 | kick reason 15 (`STEAM_VAC_CHECK_TIMEDOUT`), enforce-gated |
| `AuthTicketCanceled` | 6 | client drop path unless LAN |
| `AuthTicketInvalidAlreadyUsed` / `AuthTicketInvalid` | 7 / 8 | kick reason 9, enforce-gated |
| `PublisherIssuedBan` | 9 | same path as `VACBanned`: reason 13 immediately |
| other | – | kick reason 16 with `Auth session response %d` |

Two gates apply:

1. **LAN gate.** The VAC-ban branch and the enforce-gated branches test the server Steam mode
   against `1` (`*(int *)(server + 0xf0) != 1`); the `NoLicenseOrExpired` branch uses its own
   predicate instead. `FUN_0067e600` returns `1` for LAN: it accepts either the game-rules LAN
   flag or `sv_lan` (read at `0xbdb130+8`, value byte `+0x58`). `sv_lan`’s own help string is
   `Server is a lan server ( no heartbeat, no authentication, no non-class C addresses )`.
   **On a LAN-mode server no VAC-ban or auth-timeout kick is issued.**
2. **`sv_steamauth_enforce` gate.** `FUN_0062e7f0` reads the enforce ConVar (data pointer at
   `0xe199f8`, value at `+0x58`) and, when the server is not LAN:
   - value `2` → kick immediately;
   - value `1` → kick only if a game-rules predicate is satisfied;
   - value `0` → log `STEAMAUTH: Client %s not immediately kicked because sv_steamauth_enforce=%d`
     and keep the client.
   The VAC-ban codes (3/9) bypass this gate; the timeout/invalid-ticket codes use it.

### 2.7 VAC-secure state

`FUN_0067dda0` (engine2 Ghidra) is the server's VAC-secure status logger; it queries Steam
`BSecure` for the local game server:

```c
plVar2 = access_interface(&g_pGameServer);          // SteamGameServer014
if (*plVar2 != 0 && 0 < *(int *)(server + 0xf0)) {  // Steam mode > 0
  cVar1 = (**(code **)(*(long *)*puVar3 + 0x48))(); // ISteamGameServer::BSecure
  ...
  "SV:  VAC secure mode is activated.\n" / "SV:  VAC secure mode is disabled.\n"
}
```

The same `BSecure` slot is used by:

- the server-info writer `FUN_00601f90`, which emits a 1-bit secure flag (and the server SteamID)
  into the network server info when the per-client auth protocol (`+0x2b8`) is `3`;
- the status printer `FUN_006087f0`, which prints `secure`/`insecure`, and
  `CSteam3Server::PrintStatus` (`FUN_006147c0`).

So clients learn “VAC secure” from the server’s challenge/server-info bit, and that bit is Steam’s
`BSecure` answer. When the challenge’s auth protocol is not `3`, the writer emits the non-Steam
layout (no server SteamID, secure bit clear). *Inference: a server forced insecure with
`-insecure` resolves to Steam mode `2`, which is expected to select that non-Steam challenge
layout; the selector itself (`+0x2b8`) was not resolved to its body.*

`Steam_GSBSecure` in `steamclient.so` is a thin export:

```asm
Steam_GSBSecure:
  test %rdi,%rdi
  je   .null
  mov  (%rdi),%rax
  jmp  *0x70(%rax)
```

The verdict is therefore owned by the Steam client, not by the game.

Note the scope: engine2 queries `BSecure` only on the game-server interface (server side). No
client-side “is this client VAC-secure” query exists in the engine inventory; the client’s own VAC
state reaches the game only through the auth-verdict path (Section 2.6) and the GC messages.

---

## 3. Server policy knobs (registered defaults)

Defaults below are read from the ConVar registration data in the binaries. The engine registers
`sv_steamauth_*` through a defaults struct; the same integer slot is zero in the `sv_cheats`
registration. The interpretation as “default value” is from the registration layout, not from a
live `cvarlist`.

| ConVar | Flags | Default (registration data) | Help text |
| --- | --- | --- | --- |
| `sv_steamauth_enforce` | `0x80000` | `2` | “By default, player must maintain a reliable connection to Steam servers … 2 = instantly kick, 1 = kick at next spawn, 0 = do not kick.” |
| `sv_steamauth_ignore_localhost` | `0x80000` | `1` | “Ignore VAC and auth errors for client connected via localhost address or in-engine loopback” |
| `sv_steamauth_correct` | `0x80000` | `0` | (no help string; read in the auth-success path: when `0`, the pending auth record is removed) |
| `sv_lan` | `0x80000` | `0` | “Server is a lan server ( no heartbeat, no authentication, no non-class C addresses )” |
| `tv_secure_bypass` | `0x80000` | `0` | “Bypass secure challenge on TV port” |
| `sv_kick_players_with_cooldown` | `0x82004` | `0` | “0: do not kick on insecure servers; 1: kick players with Untrusted status or convicted by Overwatch; 2: kick players with any cooldown” |
| `mp_warmuptime_match_cancelled` | `0x280000` | `5.0` (float) | “Warmup time to use when the match will be cancelled (eg. due to a live VAC ban).” |
| `sv_vac_webapi_auth_key` | `0x80000` | `""` | “Key for when posting to vac related webapis.” |

The loopback exception is explicit in the dispatcher: `FUN_0062d520(client)` treats connection type
`4` as local, and `FUN_0067f8b0` returns early (ignoring VAC/auth failure) when that predicate and
`sv_steamauth_ignore_localhost` are both true, logging
`STEAMAUTH: Client %s received failure code %d; ignoring because local connection`.

`-insecure` is a `CommandLine()` token, not a ConVar. The token value `0x8f74045f` is tied to
`-insecure` by `FUN_004ff2a0`: it tests the token through `CommandLine()`’s boolean parameter slot
`+0x90` and logs `-concommandpipe requires -insecure` when the test is false. The server secure
check `FUN_0067e300` reads `CommandLine()` parameter value `+0x98` for `0x8f74045f` and a second
token `0xb74f52ca`; either present forces its cached “not secure” result. A client-side consumer
(`FUN_00563de0`) uses the same token to enable the VConsole (`-consoleapp`); it does not disable
ticket requests. A fourth consumer in app-system loading (`FUN_00470ac0`) was not identified.

---

## 4. What VAC Live (VacNet) actually consumes

### 4.1 Demo/ML schema

`libclient.so` and `libserver.so` both ship the machine-learning demo annotation schema
(descriptor parsed from `libclient.so` at file offset `0xc419b8`):

```
MLTick {
  int32 tick_count = 1;
  MLGameState state = 2;
  repeated MLEvent events = 3;
}
MLEvent { string event_name = 1; repeated MLDict data = 2; }
VacNetShot {
  fixed64 steamid_player = 1;
  int32 round_number = 2;
  int32 hit_type = 3;
  int32 weapon_type = 4;
  float distance_to_hurt_target = 5;
  repeated float delta_yaw_window = 6;
  repeated float delta_pitch_window = 7;
}
```

The per-shot feature set is therefore: who, which round, hit type, weapon, distance, and the
time series of yaw/pitch deltas around the hit. `MLDict` is a typed key/value bag
(`key`, `val_string`, `val_int`, `val_float`). The same descriptor defines `MLGameState`,
`MLPlayerState` (position, eye angles and forward vector, health/armor, weapons, money), with
`MLDemoHeader` carrying map name, tick rate and version. The schema is shared by client and server;
`sv_vac_webapi_auth_key` lives only in `libserver.so`. Which side writes the annotations during
recording was not pinned down.

### 4.2 Submission and trust

- `libserver.so` registers `sv_vac_webapi_auth_key` with help “Key for when posting to vac related
  webapis.”, default empty. The key is expected to be supplied by the server operator/launcher and
  used when the server posts VAC-related WebAPI jobs.
- `CMsgGCToGCIsTrustedServer { steam_id }` / `CMsgGCToGCIsTrustedServerResponse { is_trusted }`
  are the GC → server trust handshake. `is_trusted` exists only as a descriptor field; no
  human-readable handling was found.
- Matchmaking account details (`CMsgAccountDetails`) carry the Steam flags used by MM/economy:
  `valid`, `account_name`, `public_profile`, `public_inventory`, `vac_banned`, `cyber_cafe`,
  `school_account`, `free_trial_account`, `subscribed`, `low_violence`, `limited`, `trusted`,
  `package`, `time_cached`, `account_locked`, `community_banned`, `trade_banned`,
  `eligible_for_community_market`.

### 4.3 Play-stat telemetry

`CMsgSource2PlayStatsPackedRecordList` (present in `libengine2.so`, `libclient.so`, `libserver.so`)
is a generic typed record list. Descriptor fields:

```
repeated CMsgSource2PlayStatsPackedRecordList record_types = 1;
uint32 record_count = 3;
repeated uint64 uint64_vals = 4;  repeated uint32 uint32_vals = 5;
repeated uint32 uint16_vals = 6;  repeated uint32 uint8_vals = 7;
repeated int64  int64_vals = 8;   repeated int32  int32_vals = 9;
repeated int32  int16_vals = 10;  repeated int32  int8_vals = 11;
repeated double float64_vals = 12; repeated float float32_vals = 13;
repeated bool bool_vals = 14;     repeated string string_vals = 15;
repeated string low_cardinality_string_vals = 16;
repeated fixed32 utcdatetime_vals = 17;
repeated fixed64 steamidtrustbucket_vals = 18;
repeated SteamIDList trustbucket_vals = 19;
repeated uint64 steamid_vals = 20;
```

The field type enum includes `Source2PlayStats_SteamIDTrustBucket`,
`Source2PlayStats_SteamIDTrustBucketMin`, `Source2PlayStats_SteamID`. This is the trust/telemetry
channel that leaves the game; it is per-record typed data, not a process scan.

### 4.4 Reviewer path and Overwatch

`libclient.so`/`libserver.so` also ship a VAC reviewer path as user messages:

```
CVacNet_GetReviewerInfo_Request  { uint32 appid = 1; }
CVacnetReviewerInfo              { string permissions = 1; }
CVacNet_GetReviewerInfo_Response { CVacnetReviewerInfo reviewer_info = 1; }
```

The client component `CUiComponent_VacNet` implements `UpdateReviewerInfo`; the UI event/handler
names `VacNet.GetReviewerInfo` and `VacNet_OnReviewerInfoReceived`, plus the `VacNetAPI` string,
appear in `libclient.so`. The client also still carries the legacy Overwatch case flow: GC messages
`CMsgGCCStrike15_v2_PlayerOverwatchCaseAssignment`, `…CaseStatus`, `…CaseUpdate`, the evidence
header `CClientHeaderOverwatchEvidence`, and UI tokens such as `#CSGO_Overwatch_TheSuspect`,
`#SFUI_Lobby_StatusOverwatch`, and `#SFUI_CooldownExplanationReason_ConvictedForCheating`.
`sv_kick_players_with_cooldown`’s help text still refers to “convicted by Overwatch”, and disconnect
reason 153 is `NETWORK_DISCONNECT_KICKED_CONVICTEDACCOUNT`.

---

## 5. Other detection layers

### 5.1 Counter-strafe input automation

`libserver.so` contains a dedicated server-side detector with its own usermessage
`CCSUsrMsg_CounterStrafe`:

```
CCSUsrMsg_CounterStrafe { press_to_release_ns = 1; total_keys_down = 2; }
```

The usermessage payload reports per-key press→release nanoseconds and the number of simultaneously
held keys; the server-side detector’s help text defines attempts by movement speed, success
(within a tick), overlap (both directions held), and underlap. The ConVars (help strings quoted in
the binary):

| ConVar | Help |
| --- | --- |
| `sv_auto_cstrafe_kick` | “Whether or not to kick players when counter-strafe input automation is detected.” (default `0`) |
| `sv_auto_cstrafe_logging` | “0: never, 1: every time counter-strafe input automation is detected, 2: every counter-strafe” |
| `sv_auto_cstrafe_min_attempts` | minimum attempts; “player must be moving more than 135.2 units/s … success / overlap / underlap” |
| `sv_auto_cstrafe_attempt_window` | “length of the window of trailing counter-strafe attempts” |
| `sv_auto_cstrafe_sequence_length` | “length of sequential counter-strafe attempts evaluated relative to the success threshold” |
| `sv_auto_cstrafe_success_threshold` | “minimum number of successful counter-strafes within a best sequence that will trigger … interpolated …” |
| `sv_auto_cstrafe_lower_overlap_pct_threshold` | overlap percentage bound at the success threshold |
| `sv_auto_cstrafe_upper_overlap_pct_threshold` | overlap percentage bound for a perfect sequence |

Detection is surfaced through the `CCSUsrMsg_CounterStrafe` usermessage and, when
`sv_auto_cstrafe_kick` is enabled, the kick reason `NETWORK_DISCONNECT_KICKED_INPUTAUTOMATION`
(162) with the detail token `#Player_DisconnectReason_InputAutomation_Detail`. The detector is fed
by usercmd input timing, so it is independent of VAC.

### 5.2 Account trust and cooldown kicks

Reason codes in the shared disconnect table (decoded from the enum descriptor):

| Value | Reason |
| --- | --- |
| 152 | `NETWORK_DISCONNECT_KICKED_UNTRUSTEDACCOUNT` |
| 153 | `NETWORK_DISCONNECT_KICKED_CONVICTEDACCOUNT` |
| 154 | `NETWORK_DISCONNECT_KICKED_COMPETITIVECOOLDOWN` |
| 162 | `NETWORK_DISCONNECT_KICKED_INPUTAUTOMATION` |
| 163 | `NETWORK_DISCONNECT_KICKED_VACNETABNORMALBEHAVIOR` |

`sv_kick_players_with_cooldown` drives the kick pass over connected clients in `libserver.so`
(link-time address `0x13d5920`), including the cooldown reason 154.

### 5.3 Insecure-launch blocking

`libclient.so` contains the UI/reason path for `NETWORK_DISCONNECT_KICKED_INSECURECLIENT` (164)
with sub-reasons:

- `#SFUI_DisconnectReason_OnClientInsecureBlocked_init`
- `#SFUI_DisconnectReason_OnClientInsecureBlocked_init_cmd`
- `#SFUI_DisconnectReason_OnClientInsecureBlocked_init_tools`

The suffixes indicate init-failure, command-line, and tools reasons; the disconnect-reason mapping
function (`0x1dce4eb`, `0x1dce5c6`, `0x1dce5f7` in `libclient.so`) pairs the `_init` and `_tools`
tokens with matching titles. The connect builder’s `client+0xc4` insecure byte forces auth protocol
2 (Section 2.3).

Separately, the CS2 client still ships the older Windows-style trusted-launch UI: the UI
event/command names `OnClientUntrustedLaunch`, `OnClientUntrustedDisallowed`,
`OnTrustedLaunchFailed`, `OnClientPureFileStateDirty`, the buttons `restart_in_trusted` /
`restart_in_untrusted`, `show_untrusted_warning_again`, and the localisation tokens
`#SFUI_FileVerification_UntrustedFiles`, `#SFUI_WarningTrustedLaunch_Title`,
`#SFUI_FileVerification_TrustedLaunch_Failed`. The reporting enum
`EClientReportingVersion { OldVersion, BetaVersion, SupportsTrustedMode }` exists in both
`libclient.so` and `libserver.so`. No Linux-specific gate that requires trusted mode was found in
these modules; treat the feature as present-but-unproven on Linux.

### 5.4 Matchmaking gate

`libmatchmaking.so` ships `CMsgGCHVacVerificationChange`:

```
CMsgGCHVacVerificationChange { fixed64 steamid = 1; uint32 appid = 2; bool is_verified = 3; }
```

and the client contains `#SFUI_QMM_ERROR_NotVacVerified`, `#SFUI_QMM_ERROR_VacBanned`,
`#SFUI_QMM_ERROR_1_NotVacVerified`, `#SFUI_QMM_ERROR_1_VacBanned`. The GC also reports per-session
flags in `CMsgGCCStrike15_v2_MatchmakingGC2ClientUpdate`:

```
waiting_account_id_sessions, ongoingmatch_account_id_sessions,
failping_account_id_sessions, penalty_account_id_sessions,
failready_account_id_sessions, vacbanned_account_id_sessions,
penalty_account_id_sessions_green, insufficientlevel_sessions,
vsncheck_account_id_sessions, launcher_mismatch_sessions,
insecure_account_id_sessions, notes
```

The gate that matters for official play is therefore Steam/GC-side VAC verification plus these
account/session flags. A client that lies about its auth protocol still has to satisfy the GC.

---

## 6. What this means for a bypass

Numbered conclusions, each tied to the evidence above. “Inference” marks a step that follows from
the code but was not executed.

1. **The game binary is not the detector.** VAC uncertainty is resolved outside the game: Steam’s
   `BSecure`/`BeginAuthSession`/`ValidateAuthTicketResponse` results arrive as a boolean and an
   `EAuthSessionResponse` integer. Any bypass of VAC’s actual scanning must therefore target the
   Steam client/module layer, not `libengine2.so`. *Inference from the interface boundary; the
   Steam client’s VAC scanner itself is obfuscated and was not identified by string/symbol.*

2. **External read-only access is not observed by the game code.** No VAC-related engine path
   enumerates processes, handles, or loaded modules; the VAC-related Steam interaction is only the
   ticket/session path. `libtier0.so` exports `ThreadReadProcessMemory` built on
   `process_vm_readv`, but no shipped game module calls it, and no VAC string references it. An
   external process using `process_vm_readv`/`/proc` to read the game is outside every code path
   documented here. *Inference; Steam’s in-process VAC module remains the boundary.*

3. **`-insecure` is not a VAC switch in CS2.** It sets the server’s “not secure” result
   (`FUN_0067e300`) and enables the VConComm on the client; the client still requests a Steam
   ticket. On a secure host, a client that is marked insecure is disconnected with
   `INSECURECLIENT` (164) and one of the init/init_cmd/init_tools reasons.

4. **The local/LAN path deliberately skips auth failures.**
   - `sv_lan 1` means “no authentication” (its help text) and sets Steam mode `1`.
   - The VAC-ban and enforce-gated kicks are guarded by `mode != 1`, so a LAN server never kicks
     for VAC bans, timeouts, or invalid tickets.
   - Loopback clients (connection type 4) with `sv_steamauth_ignore_localhost` (default `1`) ignore
     even failure codes and log `ignoring because local connection`.
   This is the cheapest auth/VAC-bypass surface, but it only applies to listen/LAN/community play;
   official matchmaking is server- and GC-controlled.

5. **`sv_steamauth_enforce` decides how hard a Steam-session loss bites on community servers.**
   Default registration data is `2` (instant kick); `1` is conditional; `0` only logs. VAC-ban
   verdicts ignore this gate and kick immediately on non-LAN servers.

6. **VAC Live sees demo/behaviour data, not your process.** The ML schema’s only per-shot features
   are SteamID, round, hit type, weapon, distance, and yaw/pitch delta windows; demo state includes
   positions, eye angles and weapons. A radar that only reads memory neither changes server-observed
   aim deltas nor press-to-release timing. A cheat that filters/snaps angles sent to the server, or
   automates counter-strafing, is inside the measurable set.

7. **Counter-strafe automation is the one explicit input-timing detector.** Its usermessage reports
   key press→release nanoseconds and concurrent keys, with threshold/window/sequence parameters.
   It is server-usercmd based, so macro-style instant release is the visible case and input that
   produces human-like timing is less so. *Inference from the reported fields.* Kick is opt-in
   (`sv_auto_cstrafe_kick` default `0`), logging is not.

8. **Official matchmaking is gated by VAC verification, not by the game session.** `is_verified`
   changes arrive via GC message and drive `NotVacVerified`/`VacBanned` queue errors; account flags
   (`vac_banned`, `trusted`) come from Steam account details. Bypassing the in-game auth protocol
   does not admit an unverified account to matchmaking. *The queue-side check itself is GC-side and
   was not decompiled; the UI tokens and GC message are the evidence that it exists.*

### Practical ranking for the radar use case

- Reading memory externally from another process: no game-side check was found; the reader leaves
  no artifact in the analysed game modules. The unexamined Steam in-process VAC module remains the
  only boundary, so keeping the reader out of the game process (no injection, no hooks) is the
  conservative choice. This matches Sladar’s existing read-only design.
- Do not expect `-insecure` to hide anything in CS2: on the client it does not change the ticket
  request (its only located client-side effect is enabling the VConsole), and on a server it forces
  the not-secure answer that secure hosts use to reject insecure connections.
- For community servers, the auth checks can be relaxed server-side (`sv_lan`, ignore-localhost,
  enforce `0`), but that is the server operator’s choice, not the client’s.
- Behavioural exposure is about what the server receives: aim deltas and counter-strafe input
  timing. Process-level tricks do not change either.

---

## 7. Open questions

1. The Steam client’s VAC scanner itself is not identifiable from strings or exports. Only
   `Steam_GSBSecure` (→ internal `+0x70`) is exposed. Whether the Linux VAC module performs module
   or memory scans in-process, and when, remains unproven here.
2. `CommandLine()` token `0xb74f52ca`, the second “force insecure” parameter, is unidentified.
3. The ConVar default-value slot interpretation is inferred from the registration layout; a live
   `cvarlist` on this build would confirm the three `sv_steamauth_*` defaults.
4. `sv_steamauth_correct` semantics are only known from its use in the auth-success path (it
   suppresses removal of the pending auth record when non-zero).
5. `is_trusted` from `CMsgGCToGCIsTrustedServerResponse` is a descriptor field only in the analysed
   modules; its consumer was not located.
6. No live server was run, so “kick/ignore” behaviour is from code paths, not observed sessions.
