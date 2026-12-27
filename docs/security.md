# Security and privacy

## Game access

The Linux backend uses `process_vm_readv` for reads and `/proc/<pid>/maps` for region discovery. It does not use `ptrace`, `dlopen`, signals, engine calls, or memory writes. The operating system may require the same user and a suitable Yama `ptrace_scope` policy; Sladar does not change that policy.

Use an offline `-insecure` practice session for testing. Third-party software can violate a game's or league's rules; this project makes no anti-cheat evasion or competitive-legality claim.

## Network exposure

Sladar starts on IPv4 loopback with network sharing off. On the host, open the local radar and go to
**Hosting → Local network**. Enter a password with 16–128 printable ASCII characters
without spaces, or leave the field blank to have Sladar generate a new password. Turn on
**Share on the network**, open one of the displayed IPv4 addresses on the other device, and
sign in as **sladar**. The generated password is shown in Hosting on the host.

Sharing uses the existing radar port on the active IPv4 interfaces found when it starts.
If an interface or its address changes, turn sharing off and back on to refresh the addresses.
Turning sharing off closes the network listeners and disconnects their clients. The local
radar stays connected. The sharing state and password are held in memory for the current
process. Use a trusted LAN because HTTP carries credentials and snapshots without encryption.

All network-facing page, asset, snapshot, health, map, and SSE requests require HTTP Basic
authentication.

Use the numeric IPv4 address of the interface the client reaches. `localhost` is accepted on
loopback. If the Host header includes a port, it must match the listener. Responses use
`Cache-Control: no-store`. Long-lived streams are capped at six of eight client slots so normal
HTTP and local GSI requests still have room. Network sharing also reserves two of the eight connection slots for the host.

The server enforces a one-second deadline for request headers and interrupts active connections during shutdown. It serves embedded UI and radar assets and can open regular files by name within the selected custom map directory. The overview and image must be regular files with no symbolic links. Bundled setpos.gg artwork is served locally.

The optional GSI map endpoint accepts token-authenticated POSTs only when both ends of the connection are loopback.
It rejects browser-origin requests, caps request bodies at 16 KiB, and uses the same request deadline.
It validates the complete bounded JSON payload before updating the map key, then discards the payload. Store the GSI token in a private file and use `--gsi-token-file PATH` to keep it out of process arguments.

## Public HTTPS with Tailscale Funnel

Open the local radar, select **Hosting → Tailscale Funnel**, and click **Start Funnel**.
Enter a viewer password or leave it blank to generate one. Share the HTTPS link shown in the
panel. Viewers sign in as **sladar** and can use any browser. Use `--demo` to try sharing with
synthetic data.

The host needs the Tailscale CLI on its PATH, a running and signed-in Tailscale daemon, and a tailnet
with MagicDNS, HTTPS certificates, and a Funnel policy that permits the device. On Linux, the account
running Sladar must also be allowed to manage Tailscale. Typical one-time setup uses
`sudo tailscale up` to sign in and `sudo tailscale set --operator="$USER"` to delegate CLI
access to the local Linux account. The Hosting panel reports missing prerequisites after a start
attempt. See the [Tailscale Funnel requirements](https://tailscale.com/docs/features/tailscale-funnel)
and [Linux operator setup](https://tailscale.com/docs/reference/troubleshooting/linux/linux-operator-permission).

Sladar runs a foreground Funnel session on public HTTPS port 443. If Tailscale already uses that
port for Serve or Funnel, stop the other session before retrying. Sladar opens a dedicated,
password-protected loopback listener for the proxy. The hosting controls and GSI stay on the
local admin listener. **Stop Funnel** revokes the share and disconnects current viewers. The
session also ends when Sladar exits. LAN sharing has its own switch and password.

## Browser data

Presentation preferences are stored in the browser's `localStorage` for the page’s origin. No telemetry, analytics, CDN, external font, or remote script is used. Player names are inserted with DOM `textContent`, not HTML.

## Updates and bindings

Do not bypass a failed binding by copying an offset from documentation or another build. Record the new client digest, validate a unique signature/schema match, run synthetic tests, and then test offline. Ambiguity is a supported failure state; guessing is not.
