use crate::options::{DataSourceMode, DEFAULT_POLL_MS, MAX_POLL_MS, MIN_POLL_MS};
use serde::{Deserialize, Serialize};
use std::env;
use std::fs::{self, OpenOptions};
use std::io::{Read, Write};
use std::os::unix::fs::{OpenOptionsExt, PermissionsExt};
use std::path::{Path, PathBuf};

pub const MAX_SETTINGS_BYTES: usize = 32768;

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
pub struct RgbaColor {
    pub r: u8,
    pub g: u8,
    pub b: u8,
    pub a: u8,
}

impl RgbaColor {
    pub const fn new(r: u8, g: u8, b: u8, a: u8) -> Self {
        Self { r, g, b, a }
    }

    pub fn to_f64_tuple(self) -> (f64, f64, f64, f64) {
        (
            self.r as f64 / 255.0,
            self.g as f64 / 255.0,
            self.b as f64 / 255.0,
            self.a as f64 / 255.0,
        )
    }

    pub fn to_hex_rgba(self) -> String {
        format!("#{:02x}{:02x}{:02x}{:02x}", self.r, self.g, self.b, self.a)
    }

    pub fn to_egui(self) -> egui::Color32 {
        egui::Color32::from_rgba_unmultiplied(self.r, self.g, self.b, self.a)
    }

    pub fn from_egui(c: egui::Color32) -> Self {
        let [r, g, b, a] = c.to_srgba_unmultiplied();
        Self { r, g, b, a }
    }
}

pub fn parse_hex_rgb(text: &str) -> Option<(u8, u8, u8)> {
    let hex = text.trim().strip_prefix('#').unwrap_or(text.trim());
    if hex.len() != 6 || !hex.bytes().all(|b| b.is_ascii_hexdigit()) {
        return None;
    }
    let v = u32::from_str_radix(hex, 16).ok()?;
    Some(((v >> 16) as u8, (v >> 8) as u8, v as u8))
}

pub fn format_hex_rgb(r: u8, g: u8, b: u8) -> String {
    format!("#{r:02x}{g:02x}{b:02x}")
}

pub fn parse_color_text(text: &str, current_alpha: u8) -> Option<RgbaColor> {
    let t = text.trim();
    let hex = t.strip_prefix('#').unwrap_or(t);
    if hex.len() == 8 && hex.bytes().all(|b| b.is_ascii_hexdigit()) {
        let v = u32::from_str_radix(hex, 16).ok()?;
        return Some(RgbaColor::new(
            (v >> 24) as u8,
            (v >> 16) as u8,
            (v >> 8) as u8,
            v as u8,
        ));
    }
    if hex.len() == 6 && hex.bytes().all(|b| b.is_ascii_hexdigit()) {
        let v = u32::from_str_radix(hex, 16).ok()?;
        return Some(RgbaColor::new(
            (v >> 16) as u8,
            (v >> 8) as u8,
            v as u8,
            current_alpha,
        ));
    }
    let inner = t
        .strip_prefix("rgba(")
        .or_else(|| t.strip_prefix("rgb("))
        .or_else(|| t.strip_prefix("RGBA("))
        .or_else(|| t.strip_prefix("RGB("))
        .and_then(|s| s.strip_suffix(')'))
        .unwrap_or(t);
    let parts: Vec<&str> = inner.split(',').map(str::trim).collect();
    if parts.len() == 3 || parts.len() == 4 {
        let r = parts[0].parse::<i32>().ok()?.clamp(0, 255) as u8;
        let g = parts[1].parse::<i32>().ok()?.clamp(0, 255) as u8;
        let b = parts[2].parse::<i32>().ok()?.clamp(0, 255) as u8;
        let a = if parts.len() == 4 {
            let av = parts[3].parse::<f64>().ok()?;
            if av.is_finite() {
                if av <= 1.0 && parts[3].contains('.') {
                    (av * 255.0).round().clamp(0.0, 255.0) as u8
                } else {
                    av.round().clamp(0.0, 255.0) as u8
                }
            } else {
                current_alpha
            }
        } else {
            current_alpha
        };
        return Some(RgbaColor::new(r, g, b, a));
    }
    None
}

#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct SourceConfig {
    pub mode: DataSourceMode,
    pub poll_ms: u32,
}

impl Default for SourceConfig {
    fn default() -> Self {
        Self {
            mode: DataSourceMode::Web,
            poll_ms: DEFAULT_POLL_MS,
        }
    }
}

#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
pub struct MarkerColors {
    pub local: String,
    pub team: String,
    pub enemy: String,
    pub dead: String,
    pub unknown: String,
    pub item: String,
}

impl Default for MarkerColors {
    fn default() -> Self {
        Self {
            local: "#63edc1".to_string(),
            team: "#61c7e8".to_string(),
            enemy: "#ef7379".to_string(),
            dead: "#73838a".to_string(),
            unknown: "#b5c2cc".to_string(),
            item: "#f0b56b".to_string(),
        }
    }
}

#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct RadarConfig {
    pub show_radar: bool,
    pub layout: String,
    pub minimap_position: String,
    pub minimap_size: i32,
    pub minimap_opacity: f64,
    pub enemies: bool,
    pub teammates: bool,
    pub cones: bool,
    pub names: bool,
    pub health: bool,
    pub armor: bool,
    pub weapons: bool,
    pub grenades: bool,
    pub equipment: bool,
    pub bomb: bool,
    pub spotted: bool,
    pub boxes: bool,
    pub box_fov: i32,
    pub rotate: bool,
    pub follow: bool,
    pub high_contrast: bool,
    pub reduce_motion: bool,
    pub high_refresh: bool,
    pub transparent_background: bool,
    pub competitive_colors: bool,
    pub zoom: f64,
    pub max_range: i32,
    pub density: String,
    pub map: String,
    pub colors: MarkerColors,
}

impl Default for RadarConfig {
    fn default() -> Self {
        Self {
            show_radar: true,
            layout: "minimap".to_string(),
            minimap_position: "top-left".to_string(),
            minimap_size: 280,
            minimap_opacity: 0.88,
            enemies: true,
            teammates: false,
            cones: false,
            names: false,
            health: true,
            armor: false,
            weapons: false,
            grenades: false,
            equipment: false,
            bomb: true,
            spotted: false,
            boxes: true,
            box_fov: 90,
            rotate: true,
            follow: true,
            high_contrast: false,
            reduce_motion: false,
            high_refresh: false,
            transparent_background: true,
            competitive_colors: false,
            zoom: 1.6,
            max_range: 0,
            density: "comfortable".to_string(),
            map: String::new(),
            colors: MarkerColors::default(),
        }
    }
}

#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct BoxConfig {
    pub color: RgbaColor,
    pub teammate_color: RgbaColor,
    pub show_teammates: bool,
    pub show_name: bool,
    pub show_distance: bool,
    pub show_weapon: bool,
    pub name_color: RgbaColor,
    pub show_healthbar: bool,
    pub healthbar_copy_box: bool,
    pub show_crosshair: bool,
    pub line_width: f64,
}

impl Default for BoxConfig {
    fn default() -> Self {
        Self {
            color: RgbaColor::new(239, 115, 121, 255),
            teammate_color: RgbaColor::new(97, 199, 232, 255),
            show_teammates: false,
            show_name: true,
            show_distance: true,
            show_weapon: false,
            name_color: RgbaColor::new(231, 240, 242, 255),
            show_healthbar: true,
            healthbar_copy_box: false,
            show_crosshair: true,
            line_width: 1.5,
        }
    }
}

#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
pub struct OverlayConfig {
    pub version: u32,
    pub source: SourceConfig,
    pub radar: RadarConfig,
    #[serde(rename = "box")]
    pub box_cfg: BoxConfig,
}

impl Default for OverlayConfig {
    fn default() -> Self {
        Self {
            version: 2,
            source: SourceConfig::default(),
            radar: RadarConfig::default(),
            box_cfg: BoxConfig::default(),
        }
    }
}

impl OverlayConfig {
    pub fn sanitize(&mut self) {
        self.version = 2;
        self.source.poll_ms = self.source.poll_ms.clamp(MIN_POLL_MS, MAX_POLL_MS);
        if self.radar.layout != "minimap" && self.radar.layout != "fullscreen" {
            self.radar.layout = "minimap".to_string();
        }
        if !matches!(
            self.radar.minimap_position.as_str(),
            "top-left" | "top-right" | "bottom-left" | "bottom-right"
        ) {
            self.radar.minimap_position = "top-left".to_string();
        }
        self.radar.minimap_size = self.radar.minimap_size.clamp(160, 560);
        self.radar.minimap_opacity = (self.radar.minimap_opacity.clamp(0.0, 1.0) * 100.0).round() / 100.0;
        self.radar.box_fov = self.radar.box_fov.clamp(60, 120);
        self.radar.zoom = (self.radar.zoom.clamp(1.0, 4.0) * 10.0).round() / 10.0;
        self.radar.max_range = self.radar.max_range.clamp(0, 500);
        if self.radar.density != "compact" && self.radar.density != "comfortable" {
            self.radar.density = "comfortable".to_string();
        }
        if self.radar.map.len() > 128
            || !self
                .radar
                .map
                .bytes()
                .all(|b| b.is_ascii_alphanumeric() || b == b'_' || b == b'-')
        {
            self.radar.map.clear();
        }
        let defaults = MarkerColors::default();
        for (field, fb) in [
            (&mut self.radar.colors.local, &defaults.local),
            (&mut self.radar.colors.team, &defaults.team),
            (&mut self.radar.colors.enemy, &defaults.enemy),
            (&mut self.radar.colors.dead, &defaults.dead),
            (&mut self.radar.colors.unknown, &defaults.unknown),
            (&mut self.radar.colors.item, &defaults.item),
        ] {
            if let Some((r, g, b)) = parse_hex_rgb(field) {
                *field = format_hex_rgb(r, g, b);
            } else {
                *field = fb.clone();
            }
        }
        self.box_cfg.line_width = self.box_cfg.line_width.clamp(1.0, 4.0);
    }

    pub fn from_json_str(json: &str) -> Self {
        let Ok(raw) = serde_json::from_str::<serde_json::Value>(json) else {
            return Self::default();
        };
        let mut cfg = Self::default();
        if let Some(s) = raw.get("source").and_then(|v| v.as_object()) {
            if let Some(mode) = s.get("mode").and_then(|v| v.as_str()) {
                match mode {
                    "memory" => cfg.source.mode = DataSourceMode::Memory,
                    "web" => cfg.source.mode = DataSourceMode::Web,
                    _ => {}
                }
            }
            if let Some(poll) = s.get("pollMs").and_then(|v| v.as_f64()) {
                if poll.is_finite() {
                    cfg.source.poll_ms = poll.round().clamp(MIN_POLL_MS as f64, MAX_POLL_MS as f64) as u32;
                }
            }
        }

        let version = raw.get("version").and_then(|v| v.as_u64()).unwrap_or(1);
        let radar_obj = raw.get("radar").and_then(|v| v.as_object());
        let is_legacy_v1 =
            version < 2 || radar_obj.and_then(|r| r.get("showRadar")).and_then(|v| v.as_bool()).is_none();

        if let Some(r) = radar_obj {
            let read_bool = |key: &str, legacy_skip: bool, dst: &mut bool| {
                if is_legacy_v1 && legacy_skip {
                    return;
                }
                if let Some(b) = r.get(key).and_then(|v| v.as_bool()) {
                    *dst = b;
                }
            };
            read_bool("showRadar", true, &mut cfg.radar.show_radar);
            read_bool("enemies", true, &mut cfg.radar.enemies);
            read_bool("teammates", true, &mut cfg.radar.teammates);
            read_bool("cones", true, &mut cfg.radar.cones);
            read_bool("names", true, &mut cfg.radar.names);
            read_bool("health", true, &mut cfg.radar.health);
            read_bool("armor", true, &mut cfg.radar.armor);
            read_bool("weapons", true, &mut cfg.radar.weapons);
            read_bool("grenades", true, &mut cfg.radar.grenades);
            read_bool("equipment", true, &mut cfg.radar.equipment);
            read_bool("bomb", true, &mut cfg.radar.bomb);
            read_bool("spotted", true, &mut cfg.radar.spotted);
            read_bool("boxes", false, &mut cfg.radar.boxes);
            read_bool("rotate", true, &mut cfg.radar.rotate);
            read_bool("follow", true, &mut cfg.radar.follow);
            read_bool("highContrast", false, &mut cfg.radar.high_contrast);
            read_bool("reduceMotion", false, &mut cfg.radar.reduce_motion);
            read_bool("highRefresh", false, &mut cfg.radar.high_refresh);
            read_bool("transparentBackground", false, &mut cfg.radar.transparent_background);
            read_bool("competitiveColors", false, &mut cfg.radar.competitive_colors);

            if let Some(s) = r.get("layout").and_then(|v| v.as_str()) {
                cfg.radar.layout = s.to_string();
            }
            if let Some(s) = r.get("minimapPosition").and_then(|v| v.as_str()) {
                cfg.radar.minimap_position = s.to_string();
            }
            if let Some(n) = r.get("minimapSize").and_then(|v| v.as_f64()) {
                cfg.radar.minimap_size = n.round() as i32;
            }
            if let Some(n) = r.get("minimapOpacity").and_then(|v| v.as_f64()) {
                cfg.radar.minimap_opacity = n;
            }
            if let Some(n) = r.get("boxFov").and_then(|v| v.as_f64()) {
                cfg.radar.box_fov = n.round() as i32;
            }
            if !is_legacy_v1 {
                if let Some(n) = r.get("zoom").and_then(|v| v.as_f64()) {
                    cfg.radar.zoom = n;
                }
            }
            if let Some(n) = r.get("maxRange").and_then(|v| v.as_f64()) {
                cfg.radar.max_range = n.round() as i32;
            }
            if let Some(s) = r.get("density").and_then(|v| v.as_str()) {
                cfg.radar.density = s.to_string();
            }
            if let Some(s) = r.get("map").and_then(|v| v.as_str()) {
                cfg.radar.map = s.to_string();
            }
            if let Some(c) = r.get("colors").and_then(|v| v.as_object()) {
                for (k, dst) in [
                    ("local", &mut cfg.radar.colors.local),
                    ("team", &mut cfg.radar.colors.team),
                    ("enemy", &mut cfg.radar.colors.enemy),
                    ("dead", &mut cfg.radar.colors.dead),
                    ("unknown", &mut cfg.radar.colors.unknown),
                    ("item", &mut cfg.radar.colors.item),
                ] {
                    if let Some(s) = c.get(k).and_then(|v| v.as_str()) {
                        *dst = s.to_string();
                    }
                }
            }
        }

        if let Some(b) = raw.get("box").and_then(|v| v.as_object()) {
            let read_rgba = |key: &str, fb: RgbaColor| -> RgbaColor {
                let Some(obj) = b.get(key).and_then(|v| v.as_object()) else {
                    return fb;
                };
                let ch = |k: &str, d: u8| -> u8 {
                    obj.get(k)
                        .and_then(|v| v.as_f64())
                        .filter(|n| n.is_finite())
                        .map(|n| n.round().clamp(0.0, 255.0) as u8)
                        .unwrap_or(d)
                };
                RgbaColor::new(ch("r", fb.r), ch("g", fb.g), ch("b", fb.b), ch("a", fb.a))
            };
            cfg.box_cfg.color = read_rgba("color", cfg.box_cfg.color);
            cfg.box_cfg.teammate_color = read_rgba("teammateColor", cfg.box_cfg.teammate_color);
            cfg.box_cfg.name_color = read_rgba("nameColor", cfg.box_cfg.name_color);
            if let Some(v) = b.get("showTeammates").and_then(|v| v.as_bool()) {
                cfg.box_cfg.show_teammates = v;
            }
            if let Some(v) = b.get("showName").and_then(|v| v.as_bool()) {
                cfg.box_cfg.show_name = v;
            }
            if let Some(v) = b.get("showDistance").and_then(|v| v.as_bool()) {
                cfg.box_cfg.show_distance = v;
            }
            if let Some(v) = b.get("showWeapon").and_then(|v| v.as_bool()) {
                cfg.box_cfg.show_weapon = v;
            }
            if let Some(v) = b.get("showHealthbar").and_then(|v| v.as_bool()) {
                cfg.box_cfg.show_healthbar = v;
            }
            if let Some(v) = b.get("healthbarCopyBox").and_then(|v| v.as_bool()) {
                cfg.box_cfg.healthbar_copy_box = v;
            }
            if let Some(v) = b.get("showCrosshair").and_then(|v| v.as_bool()) {
                cfg.box_cfg.show_crosshair = v;
            }
            if let Some(n) = b.get("lineWidth").and_then(|v| v.as_f64()) {
                if n.is_finite() {
                    cfg.box_cfg.line_width = n;
                }
            }
        }

        cfg.sanitize();
        cfg
    }
}

pub fn default_settings_path() -> PathBuf {
    if let Ok(xdg) = env::var("XDG_CONFIG_HOME") {
        if xdg.starts_with('/') {
            return PathBuf::from(xdg.trim_end_matches('/')).join("sladar-overlay/settings.json");
        }
    }
    if let Ok(home) = env::var("HOME") {
        if home.starts_with('/') {
            return PathBuf::from(home.trim_end_matches('/')).join(".config/sladar-overlay/settings.json");
        }
    }
    let uid = unsafe { libc::getuid() };
    PathBuf::from(format!("/tmp/sladar-overlay-{uid}-settings.json"))
}

pub fn load_overlay_settings(path: &Path) -> Option<OverlayConfig> {
    let mut file = OpenOptions::new()
        .read(true)
        .custom_flags(libc::O_NOFOLLOW | libc::O_CLOEXEC)
        .open(path)
        .ok()?;
    let meta = file.metadata().ok()?;
    if !meta.is_file() || meta.len() == 0 || meta.len() as usize > MAX_SETTINGS_BYTES {
        return None;
    }
    let mut text = String::new();
    file.read_to_string(&mut text).ok()?;
    let trimmed = text.trim();
    if trimmed.len() < 2 || !trimmed.starts_with('{') || !trimmed.ends_with('}') {
        return None;
    }
    Some(OverlayConfig::from_json_str(trimmed))
}

pub fn save_overlay_settings(path: &Path, cfg: &OverlayConfig) -> bool {
    let Ok(json) = serde_json::to_string(cfg) else {
        return false;
    };
    if json.len() > MAX_SETTINGS_BYTES {
        return false;
    }
    if let Some(parent) = path.parent() {
        if !parent.as_os_str().is_empty() && fs::create_dir_all(parent).is_err() {
            return false;
        }
        let _ = fs::set_permissions(parent, fs::Permissions::from_mode(0o700));
    }
    let tmp = PathBuf::from(format!("{}.tmp.{}", path.display(), std::process::id()));
    let Ok(mut file) = OpenOptions::new()
        .write(true)
        .create(true)
        .truncate(true)
        .mode(0o600)
        .custom_flags(libc::O_NOFOLLOW | libc::O_CLOEXEC)
        .open(&tmp)
    else {
        return false;
    };
    if file.write_all(json.as_bytes()).is_err() {
        let _ = fs::remove_file(&tmp);
        return false;
    }
    let _ = file.set_permissions(fs::Permissions::from_mode(0o600));
    drop(file);
    if fs::rename(&tmp, path).is_err() {
        let _ = fs::remove_file(&tmp);
        return false;
    }
    true
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::os::unix::fs::MetadataExt;

    #[test]
    fn settings_roundtrip_and_permissions() {
        let base = PathBuf::from(format!("/tmp/sladar-rs-cfg-{}", std::process::id()));
        let file = base.join("nested/settings.json");
        let mut cfg = OverlayConfig::default();
        cfg.box_cfg.show_teammates = true;
        cfg.box_cfg.color = RgbaColor::new(255, 0, 0, 220);
        cfg.box_cfg.teammate_color = RgbaColor::new(0, 180, 255, 200);
        assert!(save_overlay_settings(&file, &cfg));
        let meta = fs::metadata(&file).unwrap();
        assert_eq!(meta.mode() & 0o777, 0o600);
        let loaded = load_overlay_settings(&file).unwrap();
        assert_eq!(loaded, cfg);
        let _ = fs::remove_dir_all(&base);
    }

    #[test]
    fn legacy_v1_migration_preserves_box_settings() {
        let legacy = r#"{"version":1,"radar":{"boxes":true,"enemies":true,"boxFov":105,"maxRange":40},"box":{"color":{"r":10,"g":20,"b":30,"a":200},"healthbarCopyBox":true,"lineWidth":2.5}}"#;
        let cfg = OverlayConfig::from_json_str(legacy);
        assert!(cfg.radar.show_radar);
        assert_eq!(cfg.radar.box_fov, 105);
        assert_eq!(cfg.radar.max_range, 40);
        assert_eq!(cfg.box_cfg.color, RgbaColor::new(10, 20, 30, 200));
        assert_eq!(cfg.box_cfg.teammate_color, RgbaColor::new(97, 199, 232, 255));
        assert!(!cfg.box_cfg.show_teammates);
        assert!(cfg.box_cfg.healthbar_copy_box);
        assert!((cfg.box_cfg.line_width - 2.5).abs() < 1e-6);
    }

    #[test]
    fn color_text_parsing() {
        assert_eq!(parse_color_text("#ff0080", 200), Some(RgbaColor::new(255, 0, 128, 200)));
        assert_eq!(parse_color_text("#11223344", 255), Some(RgbaColor::new(0x11, 0x22, 0x33, 0x44)));
        assert_eq!(parse_color_text("rgba(10, 20, 30, 0.5)", 255), Some(RgbaColor::new(10, 20, 30, 128)));
        assert_eq!(parse_color_text("10, 20, 30, 40", 255), Some(RgbaColor::new(10, 20, 30, 40)));
    }
}
