use crate::model::{PlayerSnapshot, RadarSnapshot, SourceMode, Vec3, WorldItemSnapshot};
use std::ffi::c_void;

const SLADAR_MAX_PLAYERS: usize = 64;
const SLADAR_MAX_ITEMS: usize = 256;

#[repr(C)]
#[derive(Clone, Copy)]
struct SladarPodPlayer {
    id: u32,
    x: f32,
    y: f32,
    z: f32,
    yaw: f32,
    pitch: f32,
    health: u16,
    armor: u16,
    team: u8,
    alive: u8,
    local: u8,
    has_yaw: u8,
    has_pitch: u8,
    has_armor: u8,
    spotted: i8,
    competitive_color: i8,
    name: [u8; 128],
    weapon: [u8; 48],
}

#[repr(C)]
#[derive(Clone, Copy)]
struct SladarPodItem {
    id: u32,
    x: f32,
    y: f32,
    z: f32,
    kind: u8,
    grenade: u8,
    smoke_active: i8,
    pad_: u8,
    name: [u8; 48],
}

#[repr(C)]
struct SladarPodSnapshot {
    sequence: u64,
    player_count: u32,
    item_count: u32,
    capture_hz: u32,
    source: u8,
    degraded: u8,
    local_team: u8,
    pad_: u8,
    map: [u8; 64],
    diagnostic: [u8; 256],
    status: [u8; 256],
    players: [SladarPodPlayer; SLADAR_MAX_PLAYERS],
    items: [SladarPodItem; SLADAR_MAX_ITEMS],
}

extern "C" {
    fn sladar_direct_create() -> *mut c_void;
    fn sladar_direct_destroy(handle: *mut c_void);
    fn sladar_direct_start(handle: *mut c_void, poll_ms: u32, want_items: i32);
    fn sladar_direct_set_poll_ms(handle: *mut c_void, poll_ms: u32);
    fn sladar_direct_set_want_items(handle: *mut c_void, want_items: i32);
    fn sladar_direct_stop(handle: *mut c_void);
    fn sladar_direct_version(handle: *mut c_void) -> u64;
    fn sladar_direct_pod_size() -> usize;
    fn sladar_direct_latest_pod(handle: *mut c_void, out: *mut SladarPodSnapshot) -> i32;
}

fn cbuf_to_string(buf: &[u8]) -> String {
    let end = buf.iter().position(|&b| b == 0).unwrap_or(buf.len());
    String::from_utf8_lossy(&buf[..end]).into_owned()
}

pub struct DirectSourceRunner {
    handle: *mut c_void,
    running: bool,
    pod_scratch: Box<SladarPodSnapshot>,
}

impl DirectSourceRunner {
    pub fn new() -> Self {
        debug_assert_eq!(
            unsafe { sladar_direct_pod_size() },
            std::mem::size_of::<SladarPodSnapshot>(),
            "Rust/C++ SladarPodSnapshot ABI size mismatch"
        );
        let handle = unsafe { sladar_direct_create() };
        let pod_scratch = unsafe { Box::<SladarPodSnapshot>::new_zeroed().assume_init() };
        Self {
            handle,
            running: false,
            pod_scratch,
        }
    }

    pub fn is_running(&self) -> bool {
        self.running
    }

    pub fn start(&mut self, poll_ms: u32, want_items: bool) {
        if self.handle.is_null() {
            return;
        }
        unsafe {
            sladar_direct_start(self.handle, poll_ms, i32::from(want_items));
        }
        self.running = true;
    }

    pub fn set_poll_ms(&self, poll_ms: u32) {
        if !self.handle.is_null() {
            unsafe { sladar_direct_set_poll_ms(self.handle, poll_ms) };
        }
    }

    pub fn set_want_items(&self, want_items: bool) {
        if !self.handle.is_null() {
            unsafe { sladar_direct_set_want_items(self.handle, i32::from(want_items)) };
        }
    }

    pub fn stop(&mut self) {
        if !self.handle.is_null() && self.running {
            unsafe { sladar_direct_stop(self.handle) };
        }
        self.running = false;
    }

    pub fn version(&self) -> u64 {
        if self.handle.is_null() {
            return 0;
        }
        unsafe { sladar_direct_version(self.handle) }
    }

    /// Reads the latest POD snapshot into `out_snapshot` reusing its `Vec` capacities
    /// with zero JSON serialization or deserialization overhead.
    pub fn read_latest_into(
        &mut self,
        out_snapshot: &mut RadarSnapshot,
        out_status: &mut String,
        out_hz: &mut u32,
    ) -> bool {
        if self.handle.is_null() {
            return false;
        }
        let ok = unsafe { sladar_direct_latest_pod(self.handle, &mut *self.pod_scratch) };
        if ok == 0 {
            return false;
        }
        let pod = &*self.pod_scratch;
        out_snapshot.sequence = pod.sequence;
        out_snapshot.source = match pod.source {
            1 => SourceMode::Live,
            2 => SourceMode::Demo,
            _ => SourceMode::Waiting,
        };
        out_snapshot.degraded = pod.degraded != 0;
        out_snapshot.local_team = pod.local_team;
        out_snapshot.map = cbuf_to_string(&pod.map);
        out_snapshot.diagnostic = cbuf_to_string(&pod.diagnostic);
        *out_status = cbuf_to_string(&pod.status);
        *out_hz = pod.capture_hz;

        let pcount = (pod.player_count as usize).min(SLADAR_MAX_PLAYERS);
        out_snapshot.players.clear();
        out_snapshot.players.reserve(pcount);
        for p in &pod.players[..pcount] {
            out_snapshot.players.push(PlayerSnapshot {
                id: p.id,
                name: cbuf_to_string(&p.name),
                weapon: cbuf_to_string(&p.weapon),
                position: Vec3 {
                    x: p.x,
                    y: p.y,
                    z: p.z,
                },
                yaw: (p.has_yaw != 0).then_some(p.yaw),
                pitch: (p.has_pitch != 0).then_some(p.pitch),
                health: p.health,
                armor: (p.has_armor != 0).then_some(p.armor),
                team: p.team,
                alive: p.alive != 0,
                local: p.local != 0,
                spotted: match p.spotted {
                    0 => Some(false),
                    1 => Some(true),
                    _ => None,
                },
                competitive_color: if p.competitive_color >= 0 {
                    Some(p.competitive_color as u8)
                } else {
                    None
                },
            });
        }

        let icount = (pod.item_count as usize).min(SLADAR_MAX_ITEMS);
        out_snapshot.items.clear();
        out_snapshot.items.reserve(icount);
        for it in &pod.items[..icount] {
            let kind = match it.kind {
                0 => "grenade",
                1 => "bomb",
                _ => "equipment",
            };
            let grenade = match it.grenade {
                1 => Some("smoke".to_string()),
                2 => Some("flashbang".to_string()),
                3 => Some("he".to_string()),
                4 => Some("molotov".to_string()),
                5 => Some("incendiary".to_string()),
                6 => Some("decoy".to_string()),
                7 => Some("fire".to_string()),
                _ => None,
            };
            out_snapshot.items.push(WorldItemSnapshot {
                id: it.id,
                kind: kind.to_string(),
                name: cbuf_to_string(&it.name),
                position: Vec3 {
                    x: it.x,
                    y: it.y,
                    z: it.z,
                },
                grenade,
                smoke_active: match it.smoke_active {
                    0 => Some(false),
                    1 => Some(true),
                    _ => None,
                },
            });
        }
        true
    }
}

impl Drop for DirectSourceRunner {
    fn drop(&mut self) {
        self.stop();
        if !self.handle.is_null() {
            unsafe { sladar_direct_destroy(self.handle) };
            self.handle = std::ptr::null_mut();
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn pod_abi_layout_matches_cpp() {
        assert_eq!(
            unsafe { sladar_direct_pod_size() },
            std::mem::size_of::<SladarPodSnapshot>()
        );
    }
}
