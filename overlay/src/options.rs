use std::env;

pub const DEFAULT_URL: &str = "http://127.0.0.1:8380/";
pub const DEFAULT_HOTKEY: &str = "Insert";
pub const MIN_WINDOW_WIDTH: i32 = 280;
pub const MIN_WINDOW_HEIGHT: i32 = 200;
pub const DEFAULT_MENU_WIDTH: i32 = 560;
pub const DEFAULT_MENU_HEIGHT: i32 = 760;
pub const DEFAULT_POLL_MS: u32 = 4;
pub const MIN_POLL_MS: u32 = 2;
pub const MAX_POLL_MS: u32 = 50;

// Standard X11 / GDK modifier masks (<X11/X.h>, <gdk/gdktypes.h>).
pub const SHIFT_MASK: u32 = 1 << 0;
pub const LOCK_MASK: u32 = 1 << 1;
pub const CONTROL_MASK: u32 = 1 << 2;
pub const MOD1_MASK: u32 = 1 << 3; // Alt
pub const MOD2_MASK: u32 = 1 << 4; // NumLock
pub const MOD4_MASK: u32 = 1 << 6; // Super / Meta

pub const MAX_GEOMETRY_SIZE: i32 = 32767;
pub const MIN_GEOMETRY_COORD: i32 = -32768;
pub const MAX_GEOMETRY_COORD: i32 = 32767;
pub const MAX_MONITOR_INDEX: i32 = 63;
pub const MAX_URL_LENGTH: usize = 2048;
pub const MAX_HOTKEY_LENGTH: usize = 64;
pub const MAX_SOCKET_PATH_LENGTH: usize = 100;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum BackendPreference {
    AutoDetect,
    Wayland,
    X11,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, serde::Serialize, serde::Deserialize)]
#[serde(rename_all = "lowercase")]
pub enum DataSourceMode {
    Web,
    Memory,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum RemoteCommand {
    None,
    ToggleMenu,
    ShowMenu,
    HideMenu,
    Reload,
    Quit,
}

impl RemoteCommand {
    pub fn wire_name(self) -> &'static str {
        match self {
            RemoteCommand::ToggleMenu => "toggle",
            RemoteCommand::ShowMenu => "show-menu",
            RemoteCommand::HideMenu => "hide-menu",
            RemoteCommand::Reload => "reload",
            RemoteCommand::Quit => "quit",
            RemoteCommand::None => "",
        }
    }

    pub fn from_wire_name(text: &str) -> Self {
        match text.trim_end_matches(['\n', '\r', ' ']) {
            "toggle" => RemoteCommand::ToggleMenu,
            "show-menu" | "show-ui" | "interactive" => RemoteCommand::ShowMenu,
            "hide-menu" | "hide-ui" | "passthrough" => RemoteCommand::HideMenu,
            "reload" => RemoteCommand::Reload,
            "quit" => RemoteCommand::Quit,
            _ => RemoteCommand::None,
        }
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct GeometrySpec {
    pub width: i32,
    pub height: i32,
    pub x: i32,
    pub y: i32,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct HotkeySpec {
    pub modifiers: u32,
    pub key: String,
    pub label: String,
}

#[derive(Debug, Clone)]
pub struct OverlayOptions {
    pub url: String,
    pub geometry: Option<GeometrySpec>,
    pub monitor: Option<i32>,
    pub backend: BackendPreference,
    pub command: RemoteCommand,
    pub source_override: Option<DataSourceMode>,
    pub poll_ms_override: Option<u32>,
    pub start_menu_hidden: bool,
    pub debug_telemetry: bool,
    pub socket_path: String,
    pub hotkey: HotkeySpec,
}

impl Default for OverlayOptions {
    fn default() -> Self {
        Self {
            url: DEFAULT_URL.to_string(),
            geometry: None,
            monitor: None,
            backend: BackendPreference::AutoDetect,
            command: RemoteCommand::None,
            source_override: None,
            poll_ms_override: None,
            start_menu_hidden: true,
            debug_telemetry: false,
            socket_path: String::new(),
            hotkey: HotkeySpec {
                modifiers: 0,
                key: "Insert".to_string(),
                label: DEFAULT_HOTKEY.to_string(),
            },
        }
    }
}

pub fn default_socket_path() -> String {
    if let Ok(runtime_dir) = env::var("XDG_RUNTIME_DIR") {
        if runtime_dir.starts_with('/') {
            let trimmed = runtime_dir.trim_end_matches('/');
            let candidate = format!("{trimmed}/sladar-overlay.sock");
            if candidate.len() <= MAX_SOCKET_PATH_LENGTH {
                return candidate;
            }
        }
    }
    let uid = unsafe { libc::getuid() };
    format!("/tmp/sladar-overlay-{uid}.sock")
}

fn parse_signed_offset(text: &str) -> Result<i32, ()> {
    if text.len() < 2 {
        return Err(());
    }
    let bytes = text.as_bytes();
    let numeric = match bytes[0] {
        b'+' => {
            if bytes[1] == b'+' {
                return Err(());
            }
            &text[1..]
        }
        b'-' => text,
        _ => return Err(()),
    };
    let nbytes = numeric.as_bytes();
    if nbytes.is_empty() {
        return Err(());
    }
    if nbytes[0] == b'-' {
        if nbytes.len() < 2 || !nbytes[1].is_ascii_digit() {
            return Err(());
        }
    } else if !nbytes[0].is_ascii_digit() {
        return Err(());
    }
    let val: i32 = numeric.parse().map_err(|_| ())?;
    if !(MIN_GEOMETRY_COORD..=MAX_GEOMETRY_COORD).contains(&val) {
        return Err(());
    }
    Ok(val)
}

pub fn parse_geometry(text: &str) -> Result<GeometrySpec, String> {
    let sep = text
        .find(['x', 'X'])
        .ok_or_else(|| "Invalid --geometry (expected WxH or WxH+X+Y)".to_string())?;
    if sep == 0 || sep + 1 >= text.len() {
        return Err("Invalid --geometry (expected WxH or WxH+X+Y)".to_string());
    }
    let width: i32 = text[..sep]
        .parse()
        .map_err(|_| "Invalid --geometry width (expected 280..32767)".to_string())?;
    if !(MIN_WINDOW_WIDTH..=MAX_GEOMETRY_SIZE).contains(&width) {
        return Err("Invalid --geometry width (expected 280..32767)".to_string());
    }

    let rest = &text[sep + 1..];
    let Some(first_sign) = rest.find(['+', '-']) else {
        let height: i32 = rest
            .parse()
            .map_err(|_| "Invalid --geometry height (expected 200..32767)".to_string())?;
        if !(MIN_WINDOW_HEIGHT..=MAX_GEOMETRY_SIZE).contains(&height) {
            return Err("Invalid --geometry height (expected 200..32767)".to_string());
        }
        return Ok(GeometrySpec {
            width,
            height,
            x: 0,
            y: 0,
        });
    };

    if first_sign == 0 {
        return Err("Invalid --geometry height (expected 200..32767)".to_string());
    }
    let height: i32 = rest[..first_sign]
        .parse()
        .map_err(|_| "Invalid --geometry height (expected 200..32767)".to_string())?;
    if !(MIN_WINDOW_HEIGHT..=MAX_GEOMETRY_SIZE).contains(&height) {
        return Err("Invalid --geometry height (expected 200..32767)".to_string());
    }

    let offsets = &rest[first_sign..];
    let search_from = if offsets.starts_with("+-") { 2 } else { 1 };
    let second_sign = offsets[search_from..]
        .find(['+', '-'])
        .map(|idx| idx + search_from)
        .ok_or_else(|| "Invalid --geometry (expected both X and Y offsets, e.g. WxH+X+Y)".to_string())?;

    let x = parse_signed_offset(&offsets[..second_sign]).map_err(|_| {
        "Invalid --geometry offsets (expected WxH+X+Y with coordinates in -32768..32767)".to_string()
    })?;
    let y = parse_signed_offset(&offsets[second_sign..]).map_err(|_| {
        "Invalid --geometry offsets (expected WxH+X+Y with coordinates in -32768..32767)".to_string()
    })?;

    Ok(GeometrySpec {
        width,
        height,
        x,
        y,
    })
}

pub fn validate_url(url: &str) -> Result<(), String> {
    if url.is_empty() || url.len() > MAX_URL_LENGTH {
        return Err("--url must be a non-empty http:// or https:// URL".to_string());
    }
    let after_scheme = if let Some(rest) = url.strip_prefix("http://") {
        rest
    } else if let Some(rest) = url.strip_prefix("https://") {
        rest
    } else {
        return Err("--url must start with http:// or https://".to_string());
    };
    for b in url.bytes() {
        if b <= 0x20 || b >= 0x7F || matches!(b, b'"' | b'\'' | b'<' | b'>') {
            return Err("--url contains invalid characters".to_string());
        }
    }
    let authority = after_scheme
        .split(['/', '?', '#'])
        .next()
        .unwrap_or("");
    if authority.is_empty() || authority.starts_with(':') || authority.starts_with('@') {
        return Err("--url must include a valid host".to_string());
    }
    Ok(())
}

fn canonical_x11_keysym(lower: &str) -> Option<&'static str> {
    match lower {
        "insert" => Some("Insert"),
        "delete" => Some("Delete"),
        "home" => Some("Home"),
        "end" => Some("End"),
        "pause" => Some("Pause"),
        "print" => Some("Print"),
        "scroll_lock" => Some("Scroll_Lock"),
        "tab" => Some("Tab"),
        "return" => Some("Return"),
        "escape" => Some("Escape"),
        "backspace" => Some("BackSpace"),
        "page_up" => Some("Page_Up"),
        "page_down" => Some("Page_Down"),
        "space" => Some("space"),
        _ => None,
    }
}

fn is_standalone_hotkey_key(lower: &str) -> bool {
    if let Some(rest) = lower.strip_prefix('f') {
        if let Ok(n) = rest.parse::<u32>() {
            if (1..=24).contains(&n) {
                return true;
            }
        }
    }
    matches!(
        lower,
        "insert" | "delete" | "home" | "end" | "pause" | "print" | "scroll_lock"
    )
}

pub fn parse_hotkey(text: &str) -> Result<HotkeySpec, String> {
    if text.is_empty() || text.len() > MAX_HOTKEY_LENGTH {
        return Err("Invalid --hotkey (expected e.g. Insert, F9, or Alt+Shift+S)".to_string());
    }

    let mut modifiers = 0u32;
    let parts: Vec<&str> = text.split('+').collect();
    if parts.iter().any(|p| p.is_empty()) {
        return Err("Invalid --hotkey syntax (empty token around '+')".to_string());
    }
    let (&key_token, mod_tokens) = parts
        .split_last()
        .ok_or_else(|| "Invalid --hotkey (missing key name)".to_string())?;

    for &tok in mod_tokens {
        match tok.to_ascii_lowercase().as_str() {
            "ctrl" | "control" => modifiers |= CONTROL_MASK,
            "alt" | "mod1" => modifiers |= MOD1_MASK,
            "shift" => modifiers |= SHIFT_MASK,
            "super" | "meta" | "mod4" => modifiers |= MOD4_MASK,
            _ => return Err(format!("Unknown --hotkey modifier: {tok}")),
        }
    }

    if !key_token.bytes().all(|b| b.is_ascii_alphanumeric() || b == b'_') {
        return Err(format!("Invalid --hotkey key name: {key_token}"));
    }

    let lower = key_token.to_ascii_lowercase();
    if matches!(
        lower.as_str(),
        "ctrl" | "control" | "alt" | "mod1" | "shift" | "super" | "meta" | "mod4"
    ) {
        return Err("--hotkey must end with a non-modifier key".to_string());
    }
    if modifiers == 0 && !is_standalone_hotkey_key(&lower) {
        return Err(
            "--hotkey requires a modifier (Ctrl/Alt/Shift/Super) unless using a function or navigation key"
                .to_string(),
        );
    }

    let (key, key_label) = if key_token.len() == 1 && key_token.as_bytes()[0].is_ascii_alphabetic() {
        (lower.clone(), key_token.to_ascii_uppercase())
    } else if lower.starts_with('f') && is_standalone_hotkey_key(&lower) {
        let f = format!("F{}", &lower[1..]);
        (f.clone(), f)
    } else if let Some(canon) = canonical_x11_keysym(&lower) {
        let lbl = if canon == "space" { "Space" } else { canon };
        (canon.to_string(), lbl.to_string())
    } else {
        (key_token.to_string(), key_token.to_string())
    };

    let mut label = String::new();
    let mut push_mod = |m: &str| {
        if !label.is_empty() {
            label.push('+');
        }
        label.push_str(m);
    };
    if (modifiers & CONTROL_MASK) != 0 {
        push_mod("Ctrl");
    }
    if (modifiers & MOD1_MASK) != 0 {
        push_mod("Alt");
    }
    if (modifiers & SHIFT_MASK) != 0 {
        push_mod("Shift");
    }
    if (modifiers & MOD4_MASK) != 0 {
        push_mod("Super");
    }
    if !label.is_empty() {
        label.push('+');
    }
    label.push_str(&key_label);

    Ok(HotkeySpec {
        modifiers,
        key,
        label,
    })
}

pub fn usage_text() -> &'static str {
    "sladar-overlay — Native Rust Wayland & X11 click-through overlay with Dear ImGui menu\n\n\
usage: sladar-overlay [options]\n\
       sladar-overlay [--socket PATH] <remote-action>\n\n\
Startup options:\n\
  --url URL              Sladar web UI URL (default: http://127.0.0.1:8380/)\n\
  --port PORT            shorthand for http://127.0.0.1:PORT/ (1..65535)\n\
  --source MODE          override data source on startup: web or memory\n\
  --poll-ms N            override direct-memory poll interval in ms (2..50, default: 4)\n\
  --backend MODE         display backend: auto, wayland, or x11 (default: auto)\n\
  --monitor INDEX        0-based monitor index (default: primary monitor resolution)\n\
  --geometry WxH[+X+Y]   override overlay size/position instead of monitor resolution\n\
  --hide-menu            start with the ImGui menu window hidden (default)\n\
  --show-ui              open the ImGui menu window immediately on startup\n\
  --hotkey SPEC          global menu toggle hotkey (default: Insert)\n\
  --debug                print periodic performance/RSS diagnostics to stderr\n\
  --socket PATH          Unix control socket path (default: $XDG_RUNTIME_DIR/sladar-overlay.sock)\n\
  -h, --help             show this help\n\n\
Remote actions:\n\
  --toggle               toggle ImGui menu window visibility (also SIGUSR1)\n\
  --show-menu            show the ImGui menu window\n\
  --hide-menu-now        hide the ImGui menu window (overlay stays active)\n\
  --reload               reload the data source / reconnect\n\
  --quit                 exit a running overlay cleanly\n\n\
The transparent overlay matches your monitor resolution and stays 100% click-through.\n\
Press Insert (or --hotkey) to toggle the native Rust ImGui menu.\n"
}

pub fn parse_arguments(args: &[String]) -> Result<(OverlayOptions, bool), String> {
    let mut out = OverlayOptions::default();
    let mut has_url = false;
    let mut has_port = false;
    let mut has_geometry = false;
    let mut has_monitor = false;
    let mut has_startup_only = false;

    let set_command = |out: &mut OverlayOptions, cmd: RemoteCommand| -> Result<(), String> {
        if out.command != RemoteCommand::None {
            return Err("Specify only one remote control action".to_string());
        }
        out.command = cmd;
        Ok(())
    };

    let mut i = 1usize;
    while i < args.len() {
        let arg = args[i].as_str();
        match arg {
            "--help" | "-h" => return Ok((out, true)),
            "--toggle" => set_command(&mut out, RemoteCommand::ToggleMenu)?,
            "--show-menu" | "--show-ui-now" | "--interactive" => {
                set_command(&mut out, RemoteCommand::ShowMenu)?
            }
            "--hide-menu-now" | "--hide-ui" | "--passthrough" => {
                set_command(&mut out, RemoteCommand::HideMenu)?
            }
            "--reload" => set_command(&mut out, RemoteCommand::Reload)?,
            "--quit" => set_command(&mut out, RemoteCommand::Quit)?,
            "--hide-menu" => {
                out.start_menu_hidden = true;
                has_startup_only = true;
            }
            "--show-ui" | "--click-through" | "--no-click-through" => {
                out.start_menu_hidden = false;
                has_startup_only = true;
            }
            "--debug" => {
                out.debug_telemetry = true;
                has_startup_only = true;
            }
            "--url"
            | "--port"
            | "--source"
            | "--poll-ms"
            | "--backend"
            | "--geometry"
            | "--monitor"
            | "--hotkey"
            | "--memory-limit-mb"
            | "--socket" => {
                i += 1;
                let value = args
                    .get(i)
                    .ok_or_else(|| format!("{arg} requires a value"))?
                    .as_str();
                if arg == "--socket" {
                    if value.is_empty() || value.len() > MAX_SOCKET_PATH_LENGTH {
                        return Err("--socket path must be 1..100 bytes".to_string());
                    }
                    out.socket_path = value.to_string();
                } else {
                    has_startup_only = true;
                    match arg {
                        "--url" => {
                            validate_url(value)?;
                            out.url = value.to_string();
                            has_url = true;
                        }
                        "--port" => {
                            let port: u16 = value
                                .parse()
                                .ok()
                                .filter(|&p| p >= 1)
                                .ok_or_else(|| "--port must be between 1 and 65535".to_string())?;
                            out.url = format!("http://127.0.0.1:{port}/");
                            has_port = true;
                        }
                        "--source" => match value.to_ascii_lowercase().as_str() {
                            "web" => out.source_override = Some(DataSourceMode::Web),
                            "memory" | "direct" => {
                                out.source_override = Some(DataSourceMode::Memory)
                            }
                            _ => return Err("--source must be web or memory".to_string()),
                        },
                        "--poll-ms" => {
                            let ms: u32 = value
                                .parse()
                                .ok()
                                .filter(|&v| (MIN_POLL_MS..=MAX_POLL_MS).contains(&v))
                                .ok_or_else(|| "--poll-ms must be between 2 and 50".to_string())?;
                            out.poll_ms_override = Some(ms);
                        }
                        "--backend" => match value.to_ascii_lowercase().as_str() {
                            "auto" => out.backend = BackendPreference::AutoDetect,
                            "wayland" => out.backend = BackendPreference::Wayland,
                            "x11" => out.backend = BackendPreference::X11,
                            _ => return Err("--backend must be auto, wayland, or x11".to_string()),
                        },
                        "--geometry" => {
                            out.geometry = Some(parse_geometry(value)?);
                            has_geometry = true;
                        }
                        "--monitor" => {
                            let idx: i32 = value
                                .parse()
                                .ok()
                                .filter(|&v| (0..=MAX_MONITOR_INDEX).contains(&v))
                                .ok_or_else(|| "--monitor must be between 0 and 63".to_string())?;
                            out.monitor = Some(idx);
                            has_monitor = true;
                        }
                        "--hotkey" => {
                            out.hotkey = parse_hotkey(value)?;
                        }
                        "--memory-limit-mb" => {
                            // Accepted for CLI compatibility (no WebKit child process in Rust rewrite).
                            let _: u32 = value
                                .parse()
                                .ok()
                                .filter(|&v| v <= 4096)
                                .ok_or_else(|| {
                                    "--memory-limit-mb must be between 0 and 4096".to_string()
                                })?;
                        }
                        _ => unreachable!(),
                    }
                }
            }
            _ => return Err(format!("Unknown option: {arg}")),
        }
        i += 1;
    }

    if out.command != RemoteCommand::None && has_startup_only {
        return Err("Remote control actions can only be combined with --socket".to_string());
    }
    if has_url && has_port {
        return Err("Use only one of --url and --port".to_string());
    }
    if has_geometry && has_monitor {
        return Err("Use only one of --geometry and --monitor".to_string());
    }
    if out.socket_path.is_empty() {
        out.socket_path = default_socket_path();
    }
    Ok((out, false))
}

#[cfg(test)]
mod tests {
    use super::*;

    fn vec_s(items: &[&str]) -> Vec<String> {
        items.iter().map(|s| (*s).to_string()).collect()
    }

    #[test]
    fn geometry_parsing() {
        assert_eq!(
            parse_geometry("1920x1080+0+0").unwrap(),
            GeometrySpec {
                width: 1920,
                height: 1080,
                x: 0,
                y: 0
            }
        );
        assert_eq!(
            parse_geometry("2560X1440-1920+40").unwrap(),
            GeometrySpec {
                width: 2560,
                height: 1440,
                x: -1920,
                y: 40
            }
        );
        assert_eq!(
            parse_geometry("800x600+-100+-50").unwrap(),
            GeometrySpec {
                width: 800,
                height: 600,
                x: -100,
                y: -50
            }
        );
        assert!(parse_geometry("200x600+0+0").is_err());
        assert!(parse_geometry("1920x1080+10").is_err());
        assert!(parse_geometry("1920x1080++10+20").is_err());
    }

    #[test]
    fn hotkey_and_cli_defaults() {
        let (opts, help) = parse_arguments(&vec_s(&["sladar-overlay"])).unwrap();
        assert!(!help);
        assert!(opts.start_menu_hidden);
        assert_eq!(opts.hotkey.modifiers, 0);
        assert_eq!(opts.hotkey.key, "Insert");
        assert_eq!(opts.hotkey.label, "Insert");

        let (opts2, _) = parse_arguments(&vec_s(&["sladar-overlay", "--show-ui"])).unwrap();
        assert!(!opts2.start_menu_hidden);

        let hk = parse_hotkey("ctrl+alt+o").unwrap();
        assert_eq!(hk.modifiers, CONTROL_MASK | MOD1_MASK);
        assert_eq!(hk.key, "o");
        assert_eq!(hk.label, "Ctrl+Alt+O");
        assert!(parse_hotkey("s").is_err());
    }

    #[test]
    fn url_validation() {
        assert!(validate_url("http://127.0.0.1:8380/").is_ok());
        assert!(validate_url("https://radar.example.ts.net/").is_ok());
        assert!(validate_url("file:///etc/passwd").is_err());
        assert!(validate_url("http://:8380/").is_err());
    }
}
