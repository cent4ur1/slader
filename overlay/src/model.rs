use serde::Deserialize;

#[derive(Debug, Clone, Copy, Default, PartialEq, Deserialize)]
pub struct Vec3 {
    #[serde(default)]
    pub x: f32,
    #[serde(default)]
    pub y: f32,
    #[serde(default)]
    pub z: f32,
}

#[derive(Debug, Clone, Default, PartialEq, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct PlayerSnapshot {
    #[serde(default)]
    pub id: u32,
    #[serde(default)]
    pub name: String,
    #[serde(default)]
    pub weapon: String,
    #[serde(default)]
    pub position: Vec3,
    #[serde(default)]
    pub yaw: Option<f32>,
    #[serde(default)]
    pub pitch: Option<f32>,
    #[serde(default)]
    pub health: u16,
    #[serde(default)]
    pub armor: Option<u16>,
    #[serde(default)]
    pub team: u8,
    #[serde(default)]
    pub alive: bool,
    #[serde(default)]
    pub local: bool,
    #[serde(default)]
    pub spotted: Option<bool>,
    #[serde(default)]
    pub competitive_color: Option<u8>,
}

#[derive(Debug, Clone, Default, PartialEq, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct WorldItemSnapshot {
    #[serde(default)]
    pub id: u32,
    #[serde(default)]
    pub kind: String,
    #[serde(default)]
    pub name: String,
    #[serde(default)]
    pub position: Vec3,
    #[serde(default)]
    pub grenade: Option<String>,
    #[serde(default)]
    pub smoke_active: Option<bool>,
}

#[derive(Debug, Clone, Copy, Default, PartialEq, Eq)]
pub enum SourceMode {
    #[default]
    Waiting,
    Live,
    Demo,
}

impl SourceMode {
    pub fn from_str(s: &str) -> Self {
        match s {
            "live" => SourceMode::Live,
            "demo" => SourceMode::Demo,
            _ => SourceMode::Waiting,
        }
    }
}

#[derive(Debug, Clone, Default)]
pub struct RadarSnapshot {
    pub sequence: u64,
    pub source: SourceMode,
    pub degraded: bool,
    pub local_team: u8,
    pub map: String,
    pub diagnostic: String,
    pub players: Vec<PlayerSnapshot>,
    pub items: Vec<WorldItemSnapshot>,
}

#[derive(Deserialize)]
#[serde(rename_all = "camelCase")]
struct RawSnapshot {
    #[serde(default)]
    sequence: u64,
    #[serde(default)]
    source: String,
    #[serde(default)]
    degraded: bool,
    #[serde(default)]
    local_team: u8,
    #[serde(default)]
    map: String,
    #[serde(default)]
    diagnostic: String,
    #[serde(default)]
    players: Vec<PlayerSnapshot>,
    #[serde(default)]
    items: Vec<WorldItemSnapshot>,
}

impl RadarSnapshot {
    pub fn from_json(json: &str) -> Option<Self> {
        let mut raw: RawSnapshot = serde_json::from_str(json).ok()?;
        raw.players.truncate(64);
        raw.items.truncate(256);
        Some(Self {
            sequence: raw.sequence,
            source: SourceMode::from_str(&raw.source),
            degraded: raw.degraded,
            local_team: raw.local_team,
            map: raw.map,
            diagnostic: raw.diagnostic,
            players: raw.players,
            items: raw.items,
        })
    }

    pub fn local_player(&self) -> Option<&PlayerSnapshot> {
        self.players.iter().find(|p| p.local)
    }

    pub fn is_enemy(&self, p: &PlayerSnapshot) -> bool {
        if p.local {
            return false;
        }
        (self.local_team == 2 || self.local_team == 3)
            && (p.team == 2 || p.team == 3)
            && p.team != self.local_team
    }

    pub fn is_teammate(&self, p: &PlayerSnapshot) -> bool {
        if p.local {
            return false;
        }
        (self.local_team == 2 || self.local_team == 3)
            && (p.team == 2 || p.team == 3)
            && p.team == self.local_team
    }
}

#[derive(Debug, Clone, Copy)]
pub struct BuiltInMap {
    pub key: &'static str,
    pub label: &'static str,
    pub position_x: f64,
    pub position_y: f64,
    pub scale: f64,
    pub svg_bytes: &'static [u8],
}

pub const BUILT_IN_MAPS: &[BuiltInMap] = &[
    BuiltInMap {
        key: "de_mirage",
        label: "Mirage",
        position_x: -3230.0,
        position_y: 1713.0,
        scale: 5.0,
        svg_bytes: include_bytes!("../../web/maps/de_mirage.svg"),
    },
    BuiltInMap {
        key: "de_dust2",
        label: "Dust II",
        position_x: -2476.0,
        position_y: 3239.0,
        scale: 4.4,
        svg_bytes: include_bytes!("../../web/maps/de_dust2.svg"),
    },
    BuiltInMap {
        key: "de_anubis",
        label: "Anubis",
        position_x: -2796.0,
        position_y: 3328.0,
        scale: 5.22,
        svg_bytes: include_bytes!("../../web/maps/de_anubis.svg"),
    },
    BuiltInMap {
        key: "de_inferno",
        label: "Inferno",
        position_x: -2087.0,
        position_y: 3870.0,
        scale: 4.9,
        svg_bytes: include_bytes!("../../web/maps/de_inferno.svg"),
    },
    BuiltInMap {
        key: "de_ancient",
        label: "Ancient",
        position_x: -2953.0,
        position_y: 2164.0,
        scale: 5.0,
        svg_bytes: include_bytes!("../../web/maps/de_ancient.svg"),
    },
    BuiltInMap {
        key: "de_nuke",
        label: "Nuke",
        position_x: -3453.0,
        position_y: 2887.0,
        scale: 7.0,
        svg_bytes: include_bytes!("../../web/maps/de_nuke.svg"),
    },
    BuiltInMap {
        key: "de_cache",
        label: "Cache",
        position_x: -2000.0,
        position_y: 3250.0,
        scale: 5.5,
        svg_bytes: include_bytes!("../../web/maps/de_cache.svg"),
    },
];

pub fn canonical_map_key(key: &str) -> &str {
    if key == "demo_mirage" {
        "de_mirage"
    } else {
        key
    }
}

pub fn find_built_in_map(key: &str) -> Option<&'static BuiltInMap> {
    let canon = canonical_map_key(key);
    BUILT_IN_MAPS.iter().find(|m| m.key == canon)
}

pub fn map_label(key: &str) -> String {
    if let Some(m) = find_built_in_map(key) {
        m.label.to_string()
    } else {
        key.to_string()
    }
}
