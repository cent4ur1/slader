use crate::config::{parse_hex_rgb, OverlayConfig, RgbaColor};
use crate::model::{find_built_in_map, PlayerSnapshot, RadarSnapshot, SourceMode};
use crate::sys::{
    CairoTextExtents, RsvgRectangle, RuntimeLibs, CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD,
    CAIRO_FORMAT_ARGB32, CAIRO_LINE_JOIN_MITER, CAIRO_OPERATOR_OVER,
};
use std::ffi::{c_char, c_void, CString};
use std::f64::consts::PI;
use std::io::Write;

const BOX_EYE_HEIGHT: f64 = 64.0;
const BOX_HEIGHT: f64 = 72.0;
const BOX_HALF_WIDTH: f64 = 16.0;
const BOX_NEAR_PLANE: f64 = 8.0;
const SOURCE_UNITS_TO_METERS: f64 = 0.0254;
const MAP_CACHE_RESOLUTION: i32 = 1024;

const COMP_COLORS: [(f64, f64, f64); 5] = [
    (0x5b as f64 / 255.0, 0x9a as f64 / 255.0, 0xff as f64 / 255.0),
    (0x7a as f64 / 255.0, 0xd8 as f64 / 255.0, 0x5e as f64 / 255.0),
    (0xf2 as f64 / 255.0, 0xd7 as f64 / 255.0, 0x4f as f64 / 255.0),
    (0xff as f64 / 255.0, 0x9c as f64 / 255.0, 0x51 as f64 / 255.0),
    (0xc7 as f64 / 255.0, 0x8a as f64 / 255.0, 0xef as f64 / 255.0),
];

#[derive(Debug, Clone, Copy)]
pub struct BoxCameraFrame {
    pub origin_x: f64,
    pub origin_y: f64,
    pub origin_z: f64,
    pub forward_x: f64,
    pub forward_y: f64,
    pub forward_z: f64,
    pub right_x: f64,
    pub right_y: f64,
    pub right_z: f64,
    pub up_x: f64,
    pub up_y: f64,
    pub up_z: f64,
    pub focal: f64,
}

/// Allocation-free projected player box referencing `snapshot.players[player_index]`.
#[derive(Debug, Clone, Copy)]
pub struct ProjectedBox {
    pub player_index: usize,
    pub player_id: u32,
    pub is_teammate: bool,
    pub health: u16,
    pub depth: f64,
    pub distance_m: f64,
    pub left: f64,
    pub top: f64,
    pub right: f64,
    pub bottom: f64,
}

#[derive(Debug, Clone, Copy, Default, PartialEq, Eq)]
pub struct DirtyRect {
    pub x: i32,
    pub y: i32,
    pub width: i32,
    pub height: i32,
}

impl DirtyRect {
    pub fn is_empty(self) -> bool {
        self.width <= 0 || self.height <= 0
    }

    pub fn intersects_f64(self, x0: f64, y0: f64, x1: f64, y1: f64) -> bool {
        if self.is_empty() {
            return false;
        }
        let rx0 = self.x as f64;
        let ry0 = self.y as f64;
        let rx1 = (self.x + self.width) as f64;
        let ry1 = (self.y + self.height) as f64;
        rx0 < x1 && rx1 > x0 && ry0 < y1 && ry1 > y0
    }
}

pub fn minimap_screen_rect(cfg: &OverlayConfig, width: f64, height: f64) -> DirtyRect {
    if !cfg.radar.show_radar || cfg.radar.layout == "fullscreen" || width <= 1.0 || height <= 1.0 {
        return DirtyRect::default();
    }
    let margin = 18.0;
    let max_dim = (width.min(height) - margin * 2.0).max(160.0);
    let size = (cfg.radar.minimap_size as f64).clamp(160.0, 560.0f64.min(max_dim));
    let is_right =
        cfg.radar.minimap_position == "top-right" || cfg.radar.minimap_position == "bottom-right";
    let is_bottom =
        cfg.radar.minimap_position == "bottom-left" || cfg.radar.minimap_position == "bottom-right";
    let rx = if is_right { (width - size - margin).max(0.0) } else { margin };
    let ry = if is_bottom { (height - size - margin).max(0.0) } else { margin };
    DirtyRect {
        x: rx.floor() as i32,
        y: ry.floor() as i32,
        width: size.ceil() as i32 + 2,
        height: size.ceil() as i32 + 2,
    }
}

pub fn health_gradient_rgba(hp: i32, alpha: u8) -> RgbaColor {
    let clamped = hp.clamp(1, 100);
    let t = (clamped - 1) as f64 / 99.0;
    let (r, g, b) = if t >= 0.5 {
        let k = (t - 0.5) * 2.0;
        (
            242.0 + (46.0 - 242.0) * k,
            215.0 + (230.0 - 215.0) * k,
            79.0 + (107.0 - 79.0) * k,
        )
    } else {
        let k = t * 2.0;
        (
            255.0 + (242.0 - 255.0) * k,
            59.0 + (215.0 - 59.0) * k,
            59.0 + (79.0 - 59.0) * k,
        )
    };
    RgbaColor::new(
        r.round().clamp(0.0, 255.0) as u8,
        g.round().clamp(0.0, 255.0) as u8,
        b.round().clamp(0.0, 255.0) as u8,
        alpha,
    )
}

pub fn build_box_camera(local: Option<&PlayerSnapshot>, fov_deg: i32, width: f64) -> Option<BoxCameraFrame> {
    let local = local?;
    if width <= 1.0 {
        return None;
    }
    let yaw_deg = local.yaw? as f64;
    let pitch_deg = local.pitch? as f64;
    let px = local.position.x as f64;
    let py = local.position.y as f64;
    let pz = local.position.z as f64;
    if !px.is_finite() || !py.is_finite() || !pz.is_finite() || !yaw_deg.is_finite() || !pitch_deg.is_finite() {
        return None;
    }
    let clamped_fov = fov_deg.clamp(60, 120) as f64;
    let tan_half = (clamped_fov * PI / 360.0).tan();
    if !(tan_half > 0.0) || !tan_half.is_finite() {
        return None;
    }
    let yaw = yaw_deg * PI / 180.0;
    let pitch = pitch_deg * PI / 180.0;
    let (sp, cp) = pitch.sin_cos();
    let (sy, cy) = yaw.sin_cos();
    Some(BoxCameraFrame {
        origin_x: px,
        origin_y: py,
        origin_z: pz + BOX_EYE_HEIGHT,
        forward_x: cp * cy,
        forward_y: cp * sy,
        forward_z: -sp,
        right_x: sy,
        right_y: -cy,
        right_z: 0.0,
        up_x: sp * cy,
        up_y: sp * sy,
        up_z: cp,
        focal: (width * 0.5) / tan_half,
    })
}

/// Projects alive visible enemies (and optional teammates) into a caller-owned reusable `Vec`
/// with zero heap allocations once warmed up.
pub fn compute_player_boxes_into(
    snapshot: &RadarSnapshot,
    cfg: &OverlayConfig,
    width: f64,
    height: f64,
    out: &mut Vec<ProjectedBox>,
) {
    out.clear();
    if !cfg.radar.boxes || (!cfg.radar.enemies && !cfg.box_cfg.show_teammates) || width <= 1.0 || height <= 1.0 {
        return;
    }
    let local = snapshot.local_player();
    let Some(camera) = build_box_camera(local, cfg.radar.box_fov, width) else {
        return;
    };
    let local = local.unwrap();

    for (player_index, player) in snapshot.players.iter().enumerate() {
        if out.len() >= 64 {
            break;
        }
        let enemy = snapshot.is_enemy(player);
        let teammate = !enemy && snapshot.is_teammate(player);
        if !player.alive || !((enemy && cfg.radar.enemies) || (teammate && cfg.box_cfg.show_teammates)) {
            continue;
        }
        let px = player.position.x as f64;
        let py = player.position.y as f64;
        let pz = player.position.z as f64;
        if !px.is_finite() || !py.is_finite() || !pz.is_finite() {
            continue;
        }
        if cfg.radar.max_range > 0 {
            let dx = px - local.position.x as f64;
            let dy = py - local.position.y as f64;
            let dz = pz - local.position.z as f64;
            let dist = (dx * dx + dy * dy + dz * dz).sqrt() * SOURCE_UNITS_TO_METERS;
            if dist > cfg.radar.max_range as f64 {
                continue;
            }
        }

        let mut left = f64::INFINITY;
        let mut right = f64::NEG_INFINITY;
        let mut top = f64::INFINITY;
        let mut bottom = f64::NEG_INFINITY;
        let mut min_depth = f64::INFINITY;
        let mut culled = false;

        'outer: for cz in [pz, pz + BOX_HEIGHT] {
            for cx in [px - BOX_HALF_WIDTH, px + BOX_HALF_WIDTH] {
                for cy in [py - BOX_HALF_WIDTH, py + BOX_HALF_WIDTH] {
                    let dx = cx - camera.origin_x;
                    let dy = cy - camera.origin_y;
                    let dz = cz - camera.origin_z;
                    let depth = dx * camera.forward_x + dy * camera.forward_y + dz * camera.forward_z;
                    if depth <= BOX_NEAR_PLANE {
                        culled = true;
                        break 'outer;
                    }
                    let cam_x = dx * camera.right_x + dy * camera.right_y + dz * camera.right_z;
                    let cam_y = dx * camera.up_x + dy * camera.up_y + dz * camera.up_z;
                    let sx = width * 0.5 + cam_x * camera.focal / depth;
                    let sy = height * 0.5 - cam_y * camera.focal / depth;
                    left = left.min(sx);
                    right = right.max(sx);
                    top = top.min(sy);
                    bottom = bottom.max(sy);
                    min_depth = min_depth.min(depth);
                }
            }
        }
        if culled || !(right - left <= width * 3.0 && bottom - top <= height * 3.0) {
            continue;
        }
        let clamped_left = left.max(0.0);
        let clamped_right = right.min(width);
        let clamped_top = top.max(0.0);
        let clamped_bottom = bottom.min(height);
        if clamped_right - clamped_left < 2.0 || clamped_bottom - clamped_top < 2.0 {
            continue;
        }

        let cdx = px - camera.origin_x;
        let cdy = py - camera.origin_y;
        let cdz = (pz + BOX_HEIGHT * 0.5) - camera.origin_z;
        let distance_m = (cdx * cdx + cdy * cdy + cdz * cdz).sqrt() * SOURCE_UNITS_TO_METERS;
        out.push(ProjectedBox {
            player_index,
            player_id: player.id,
            is_teammate: teammate,
            health: player.health,
            depth: min_depth,
            distance_m,
            left: clamped_left,
            top: clamped_top,
            right: clamped_right,
            bottom: clamped_bottom,
        });
    }

    // Painter's order: farthest first, closest on top.
    out.sort_by(|a, b| b.depth.total_cmp(&a.depth));
}

pub fn boxes_visually_equal(
    a: &[ProjectedBox],
    b: &[ProjectedBox],
    prev_sel: Option<u32>,
    curr_sel: Option<u32>,
) -> bool {
    if a.len() != b.len() || prev_sel != curr_sel {
        return false;
    }
    for (pa, pb) in a.iter().zip(b.iter()) {
        if pa.player_id != pb.player_id
            || pa.is_teammate != pb.is_teammate
            || pa.health != pb.health
            || (pa.left - pb.left).abs() > 0.25
            || (pa.top - pb.top).abs() > 0.25
            || (pa.right - pb.right).abs() > 0.25
            || (pa.bottom - pb.bottom).abs() > 0.25
            || pa.distance_m.round() as i64 != pb.distance_m.round() as i64
        {
            return false;
        }
    }
    true
}

pub fn compute_boxes_dirty_rect(
    prev: &[ProjectedBox],
    curr: &[ProjectedBox],
    width: f64,
    height: f64,
) -> DirtyRect {
    if width <= 1.0 || height <= 1.0 || (prev.is_empty() && curr.is_empty()) {
        return DirtyRect::default();
    }
    let max_w = width.ceil() as i32;
    let max_h = height.ceil() as i32;
    let mut min_x = width;
    let mut min_y = height;
    let mut max_x = 0.0f64;
    let mut max_y = 0.0f64;

    for b in prev.iter().chain(curr.iter()) {
        let cx = ((b.left + b.right) * 0.5).clamp(60.0, (width - 60.0).max(60.0));
        min_x = min_x.min((b.left - 18.0).min(cx - 260.0));
        max_x = max_x.max((b.right + 18.0).max(cx + 260.0));
        min_y = min_y.min(b.top - 48.0);
        max_y = max_y.max(b.bottom + 14.0);
    }
    let ix0 = (min_x.floor() as i32).clamp(0, max_w);
    let iy0 = (min_y.floor() as i32).clamp(0, max_h);
    let ix1 = (max_x.ceil() as i32).clamp(0, max_w);
    let iy1 = (max_y.ceil() as i32).clamp(0, max_h);
    if ix1 <= ix0 || iy1 <= iy0 {
        return DirtyRect::default();
    }
    DirtyRect {
        x: ix0,
        y: iy0,
        width: ix1 - ix0,
        height: iy1 - iy0,
    }
}

/// Writes sanitized (control-char-free, NUL-terminated) UTF-8 into a reusable byte scratch buffer.
fn write_sanitized_cstr(dst: &mut Vec<u8>, input: &str, max_chars: usize) {
    dst.clear();
    for ch in input.chars().filter(|c| !c.is_control()).take(max_chars) {
        let mut buf = [0u8; 4];
        dst.extend_from_slice(ch.encode_utf8(&mut buf).as_bytes());
    }
    dst.push(0);
}

fn write_name_distance_cstr(dst: &mut Vec<u8>, name: &str, player_id: u32, distance_m: Option<i64>) {
    dst.clear();
    let mut wrote_any = false;
    for ch in name.chars().filter(|c| !c.is_control()).take(64) {
        let mut buf = [0u8; 4];
        dst.extend_from_slice(ch.encode_utf8(&mut buf).as_bytes());
        wrote_any = true;
    }
    if !wrote_any {
        let _ = write!(dst, "Player {player_id}");
    }
    if let Some(d) = distance_m {
        let _ = write!(dst, " · {d} m");
    }
    dst.push(0);
}

/// Caches the active radar map SVG rasterized once at CS2's native 1024x1024 coordinate space.
/// Zooming and minimap resizing simply scale this cached surface via Cairo with zero SVG re-parses.
pub struct CachedMapSurface {
    pub map_key: String,
    pub surface: *mut c_void,
}

impl Default for CachedMapSurface {
    fn default() -> Self {
        Self {
            map_key: String::new(),
            surface: std::ptr::null_mut(),
        }
    }
}

impl CachedMapSurface {
    pub fn clear(&mut self, libs: &RuntimeLibs) {
        if !self.surface.is_null() {
            if let Some(destroy) = libs.cairo_surface_destroy {
                unsafe { destroy(self.surface) };
            }
            self.surface = std::ptr::null_mut();
        }
        self.map_key.clear();
    }

    pub fn get_or_render(&mut self, libs: &RuntimeLibs, map_key: &str) -> *mut c_void {
        if self.map_key == map_key && !self.surface.is_null() {
            return self.surface;
        }
        self.clear(libs);
        let Some(map) = find_built_in_map(map_key) else {
            return std::ptr::null_mut();
        };
        let (Some(rsvg_new), Some(img_create), Some(cr_create), Some(cr_destroy), Some(unref)) = (
            libs.rsvg_handle_new_from_data,
            libs.cairo_image_surface_create,
            libs.cairo_create,
            libs.cairo_destroy,
            libs.g_object_unref,
        ) else {
            return std::ptr::null_mut();
        };

        let mut err: *mut c_void = std::ptr::null_mut();
        let handle = unsafe { rsvg_new(map.svg_bytes.as_ptr(), map.svg_bytes.len(), &mut err) };
        if !err.is_null() {
            if let Some(free) = libs.g_error_free {
                unsafe { free(err) };
            }
        }
        if handle.is_null() {
            return std::ptr::null_mut();
        }

        let surf = unsafe { img_create(CAIRO_FORMAT_ARGB32, MAP_CACHE_RESOLUTION, MAP_CACHE_RESOLUTION) };
        if surf.is_null() {
            unsafe { unref(handle) };
            return std::ptr::null_mut();
        }
        let cr = unsafe { cr_create(surf) };
        if !cr.is_null() {
            let mut ok = false;
            if let Some(render_doc) = libs.rsvg_handle_render_document {
                let vp = RsvgRectangle {
                    x: 0.0,
                    y: 0.0,
                    width: MAP_CACHE_RESOLUTION as f64,
                    height: MAP_CACHE_RESOLUTION as f64,
                };
                let mut r_err: *mut c_void = std::ptr::null_mut();
                ok = unsafe { render_doc(handle, cr, &vp, &mut r_err) } != 0;
                if !r_err.is_null() {
                    if let Some(free) = libs.g_error_free {
                        unsafe { free(r_err) };
                    }
                }
            } else if let Some(render_cairo) = libs.rsvg_handle_render_cairo {
                ok = unsafe { render_cairo(handle, cr) } != 0;
            }
            unsafe { cr_destroy(cr) };
            unsafe { unref(handle) };
            if ok {
                self.map_key = map_key.to_string();
                self.surface = surf;
                return self.surface;
            }
        } else {
            unsafe { unref(handle) };
        }
        if let Some(destroy) = libs.cairo_surface_destroy {
            unsafe { destroy(surf) };
        }
        std::ptr::null_mut()
    }
}

fn hex_to_rgb_f64(hex: &str, fb: (f64, f64, f64)) -> (f64, f64, f64) {
    parse_hex_rgb(hex)
        .map(|(r, g, b)| (r as f64 / 255.0, g as f64 / 255.0, b as f64 / 255.0))
        .unwrap_or(fb)
}

#[allow(clippy::too_many_arguments)]
pub unsafe fn draw_overlay(
    libs: &RuntimeLibs,
    cr: *mut c_void,
    font_face: *mut c_void,
    map_cache: &mut CachedMapSurface,
    text_scratch: &mut Vec<u8>,
    width: f64,
    height: f64,
    snapshot: &RadarSnapshot,
    boxes: &[ProjectedBox],
    cfg: &OverlayConfig,
    selected_id: Option<u32>,
    active_map_key: &str,
) {
    let (Some(save), Some(restore), Some(set_rgba), Some(set_op), Some(rect), Some(fill)) = (
        libs.cairo_save,
        libs.cairo_restore,
        libs.cairo_set_source_rgba,
        libs.cairo_set_operator,
        libs.cairo_rectangle,
        libs.cairo_fill,
    ) else {
        return;
    };

    // Query Cairo's active clip rectangle so dirty-rect partial redraws skip unrelated regions.
    let (mut clip_x0, mut clip_y0, mut clip_x1, mut clip_y1) = (0.0, 0.0, width, height);
    if let Some(clip_ext) = libs.cairo_clip_extents {
        clip_ext(cr, &mut clip_x0, &mut clip_y0, &mut clip_x1, &mut clip_y1);
    }

    save(cr);
    set_op(cr, CAIRO_OPERATOR_OVER);

    let fullscreen_radar = cfg.radar.show_radar && cfg.radar.layout == "fullscreen";
    if !cfg.radar.transparent_background && !fullscreen_radar {
        set_rgba(cr, 13.0 / 255.0, 16.0 / 255.0, 21.0 / 255.0, 1.0);
        rect(cr, clip_x0, clip_y0, clip_x1 - clip_x0, clip_y1 - clip_y0);
        fill(cr);
    }

    if fullscreen_radar {
        draw_2d_radar(
            libs,
            cr,
            font_face,
            map_cache,
            text_scratch,
            0.0,
            0.0,
            width,
            height,
            snapshot,
            cfg,
            selected_id,
            active_map_key,
            false,
        );
    }

    if cfg.radar.boxes {
        draw_flat_boxes(
            libs,
            cr,
            font_face,
            text_scratch,
            width,
            height,
            clip_x0,
            clip_y0,
            clip_x1,
            clip_y1,
            snapshot,
            boxes,
            cfg,
            selected_id,
        );
    }

    if cfg.radar.show_radar && !fullscreen_radar {
        let mrect = minimap_screen_rect(cfg, width, height);
        if mrect.intersects_f64(clip_x0, clip_y0, clip_x1, clip_y1) {
            let size = (mrect.width - 2).max(160) as f64;
            draw_2d_radar(
                libs,
                cr,
                font_face,
                map_cache,
                text_scratch,
                mrect.x as f64,
                mrect.y as f64,
                size,
                size,
                snapshot,
                cfg,
                selected_id,
                active_map_key,
                true,
            );
        }
    }

    restore(cr);
}

#[allow(clippy::too_many_arguments)]
unsafe fn draw_flat_boxes(
    libs: &RuntimeLibs,
    cr: *mut c_void,
    font_face: *mut c_void,
    text_scratch: &mut Vec<u8>,
    width: f64,
    height: f64,
    clip_x0: f64,
    clip_y0: f64,
    clip_x1: f64,
    clip_y1: f64,
    snapshot: &RadarSnapshot,
    boxes: &[ProjectedBox],
    cfg: &OverlayConfig,
    selected_id: Option<u32>,
) {
    let (
        Some(save),
        Some(restore),
        Some(set_rgba),
        Some(rect),
        Some(stroke),
        Some(fill),
        Some(set_lw),
        Some(new_path),
        Some(move_to),
        Some(line_to),
    ) = (
        libs.cairo_save,
        libs.cairo_restore,
        libs.cairo_set_source_rgba,
        libs.cairo_rectangle,
        libs.cairo_stroke,
        libs.cairo_fill,
        libs.cairo_set_line_width,
        libs.cairo_new_path,
        libs.cairo_move_to,
        libs.cairo_line_to,
    )
    else {
        return;
    };

    save(cr);

    if cfg.box_cfg.show_crosshair {
        let cx = width * 0.5;
        let cy = height * 0.5;
        if clip_x0 <= cx + 14.0 && clip_x1 >= cx - 14.0 && clip_y0 <= cy + 14.0 && clip_y1 >= cy - 14.0 {
            set_rgba(cr, 231.0 / 255.0, 240.0 / 255.0, 242.0 / 255.0, 0.45);
            set_lw(cr, 1.0);
            new_path(cr);
            move_to(cr, cx - 12.0, cy);
            line_to(cr, cx - 5.0, cy);
            move_to(cr, cx + 5.0, cy);
            line_to(cr, cx + 12.0, cy);
            move_to(cr, cx, cy - 12.0);
            line_to(cr, cx, cy - 5.0);
            move_to(cr, cx, cy + 5.0);
            line_to(cr, cx, cy + 12.0);
            stroke(cr);
        }
    }

    if !matches!(snapshot.source, SourceMode::Live | SourceMode::Demo) || boxes.is_empty() {
        restore(cr);
        return;
    }

    let (enemy_r, enemy_g, enemy_b, enemy_a) = cfg.box_cfg.color.to_f64_tuple();
    let (team_r, team_g, team_b, team_a) = cfg.box_cfg.teammate_color.to_f64_tuple();
    let (name_r, name_g, name_b, name_a) = cfg.box_cfg.name_color.to_f64_tuple();

    if let Some(set_join) = libs.cairo_set_line_join {
        set_join(cr, CAIRO_LINE_JOIN_MITER);
    }

    let can_text = (libs.cairo_set_font_face.is_some() && !font_face.is_null()
        || libs.cairo_select_font_face.is_some())
        && libs.cairo_set_font_size.is_some()
        && libs.cairo_text_extents.is_some()
        && libs.cairo_show_text.is_some();
    if can_text {
        if !font_face.is_null() {
            if let Some(set_ff) = libs.cairo_set_font_face {
                set_ff(cr, font_face);
            }
        } else if let Some(sel_ff) = libs.cairo_select_font_face {
            let fam = CString::new("sans-serif").unwrap();
            sel_ff(cr, fam.as_ptr(), CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
        }
        if let Some(set_fs) = libs.cairo_set_font_size {
            set_fs(cr, 11.5);
        }
    }

    let dash = [4.0f64, 3.0];
    for b in boxes {
        // Skip boxes completely outside the current dirty clip region
        let cx = ((b.left + b.right) * 0.5).clamp(60.0, (width - 60.0).max(60.0));
        if clip_x1 < (b.left - 18.0).min(cx - 260.0)
            || clip_x0 > (b.right + 18.0).max(cx + 260.0)
            || clip_y1 < b.top - 48.0
            || clip_y0 > b.bottom + 14.0
        {
            continue;
        }

        let w = b.right - b.left;
        let h = b.bottom - b.top;
        let (box_r, box_g, box_b, box_a) = if b.is_teammate {
            (team_r, team_g, team_b, team_a)
        } else {
            (enemy_r, enemy_g, enemy_b, enemy_a)
        };

        // Clean flat box outline (no corner brackets)
        set_rgba(cr, box_r, box_g, box_b, box_a);
        set_lw(cr, cfg.box_cfg.line_width);
        rect(cr, b.left, b.top, w, h);
        stroke(cr);

        // Selected player highlight
        if selected_id == Some(b.player_id) {
            if let Some(set_dash) = libs.cairo_set_dash {
                set_rgba(cr, 1.0, 1.0, 1.0, 1.0);
                set_lw(cr, 1.0);
                set_dash(cr, dash.as_ptr(), dash.len() as i32, 0.0);
                rect(cr, b.left - 4.0, b.top - 4.0, w + 8.0, h + 8.0);
                stroke(cr);
                set_dash(cr, std::ptr::null(), 0, 0.0);
            }
        }

        // Vertical healthbar on the left
        if cfg.box_cfg.show_healthbar {
            let bar_w = 4.0;
            let bar_left = b.left - bar_w - 4.0;
            let hp = (b.health as i32).clamp(0, 100);
            let bar_alpha = if cfg.box_cfg.healthbar_copy_box { box_a } else { 1.0 };
            set_rgba(cr, 0.0, 0.0, 0.0, 0.78 * bar_alpha);
            rect(cr, bar_left - 1.0, b.top - 1.0, bar_w + 2.0, h + 2.0);
            fill(cr);
            if hp > 0 {
                let fill_h = (h * hp as f64 / 100.0).max(1.0);
                let fill_top = b.bottom - fill_h;
                if cfg.box_cfg.healthbar_copy_box {
                    set_rgba(cr, box_r, box_g, box_b, box_a);
                } else {
                    let gcol = health_gradient_rgba(hp, 255);
                    let (gr, gg, gb, _) = gcol.to_f64_tuple();
                    set_rgba(cr, gr, gg, gb, 1.0);
                }
                rect(cr, bar_left, fill_top, bar_w, fill_h);
                fill(cr);
            }
        }

        // Top nametag & optional weapon line (zero heap allocation via scratch buffer)
        if !can_text {
            continue;
        }
        let Some(player) = snapshot.players.get(b.player_index) else {
            continue;
        };
        let want_name = cfg.box_cfg.show_name;
        let want_weapon = (cfg.box_cfg.show_weapon || cfg.radar.weapons) && !player.weapon.is_empty();
        let line_count = usize::from(want_name) + usize::from(want_weapon);
        if line_count == 0 {
            continue;
        }

        let base_y = (b.top - 8.0 - ((line_count - 1) as f64) * 13.0).max(14.0);
        let text_extents = libs.cairo_text_extents.unwrap();
        let show_text = libs.cairo_show_text.unwrap();
        let mut line_idx = 0usize;

        let draw_line = |buf: &[u8], idx: usize| {
            let c_ptr = buf.as_ptr() as *const c_char;
            let mut ext = CairoTextExtents::default();
            text_extents(cr, c_ptr, &mut ext);
            if !ext.width.is_finite() || !ext.x_bearing.is_finite() {
                return;
            }
            let tx = cx - (ext.width * 0.5 + ext.x_bearing);
            let ty = base_y + (idx as f64) * 13.0;
            // Single crisp drop shadow (2x faster than multi-offset passes)
            set_rgba(cr, 4.0 / 255.0, 8.0 / 255.0, 10.0 / 255.0, 0.92 * name_a);
            move_to(cr, tx + 1.0, ty + 1.0);
            show_text(cr, c_ptr);
            move_to(cr, tx, ty);
            set_rgba(cr, name_r, name_g, name_b, if idx == 0 { name_a } else { name_a * 0.8 });
            show_text(cr, c_ptr);
        };

        if want_name {
            let dist = cfg.box_cfg.show_distance.then_some(b.distance_m.round() as i64);
            write_name_distance_cstr(text_scratch, &player.name, b.player_id, dist);
            draw_line(text_scratch, line_idx);
            line_idx += 1;
        }
        if want_weapon {
            write_sanitized_cstr(text_scratch, &player.weapon, 48);
            if text_scratch.len() > 1 {
                draw_line(text_scratch, line_idx);
            }
        }
    }

    restore(cr);
}

#[allow(clippy::too_many_arguments)]
unsafe fn draw_2d_radar(
    libs: &RuntimeLibs,
    cr: *mut c_void,
    font_face: *mut c_void,
    map_cache: &mut CachedMapSurface,
    text_scratch: &mut Vec<u8>,
    rx: f64,
    ry: f64,
    rw: f64,
    rh: f64,
    snapshot: &RadarSnapshot,
    cfg: &OverlayConfig,
    selected_id: Option<u32>,
    active_map_key: &str,
    is_minimap: bool,
) {
    let (
        Some(save),
        Some(restore),
        Some(set_rgba),
        Some(rect),
        Some(clip),
        Some(fill),
        Some(stroke),
        Some(set_lw),
        Some(arc),
        Some(move_to),
        Some(line_to),
        Some(new_path),
        Some(close_path),
        Some(translate),
        Some(rotate),
        Some(scale_fn),
    ) = (
        libs.cairo_save,
        libs.cairo_restore,
        libs.cairo_set_source_rgba,
        libs.cairo_rectangle,
        libs.cairo_clip,
        libs.cairo_fill,
        libs.cairo_stroke,
        libs.cairo_set_line_width,
        libs.cairo_arc,
        libs.cairo_move_to,
        libs.cairo_line_to,
        libs.cairo_new_path,
        libs.cairo_close_path,
        libs.cairo_translate,
        libs.cairo_rotate,
        libs.cairo_scale,
    )
    else {
        return;
    };

    save(cr);
    rect(cr, rx, ry, rw, rh);
    clip(cr);

    // Background fill
    let bg_alpha = if is_minimap {
        cfg.radar.minimap_opacity
    } else if cfg.radar.transparent_background {
        0.0
    } else {
        1.0
    };
    if bg_alpha > 0.005 {
        set_rgba(cr, 16.0 / 255.0, 18.0 / 255.0, 22.0 / 255.0, bg_alpha);
        rect(cr, rx, ry, rw, rh);
        fill(cr);
    }

    let local = snapshot.local_player();
    let built_in = find_built_in_map(active_map_key);
    let zoom = cfg.radar.zoom.clamp(1.0, 4.0);
    let map_side = rw.min(rh);

    // World -> normalized [0..1024] map transform
    let (map_origin_x, map_origin_y, map_scale) = if let Some(m) = built_in {
        (m.position_x, m.position_y, m.scale)
    } else {
        let (cx, cy) = local
            .map(|l| (l.position.x as f64, l.position.y as f64))
            .unwrap_or((0.0, 0.0));
        (cx - 2560.0, cy + 2560.0, 5.0)
    };

    let world_to_map = |wx: f64, wy: f64| -> (f64, f64) {
        ((wx - map_origin_x) / map_scale, (map_origin_y - wy) / map_scale)
    };

    let (focus_mx, focus_my) = if cfg.radar.follow {
        if let Some(l) = local {
            world_to_map(l.position.x as f64, l.position.y as f64)
        } else {
            (512.0, 512.0)
        }
    } else {
        (512.0, 512.0)
    };

    let rot_rad = if cfg.radar.rotate {
        if let Some(yaw) = local.and_then(|l| l.yaw) {
            (yaw as f64 - 90.0) * PI / 180.0
        } else {
            0.0
        }
    } else {
        0.0
    };

    let px_per_map = (map_side * zoom) / (MAP_CACHE_RESOLUTION as f64);
    let center_x = rx + rw * 0.5;
    let center_y = ry + rh * 0.5;

    let (sin_r, cos_r) = rot_rad.sin_cos();
    let world_to_screen = |wx: f64, wy: f64| -> (f64, f64) {
        let (mx, my) = world_to_map(wx, wy);
        let dx = (mx - focus_mx) * px_per_map;
        let dy = (my - focus_my) * px_per_map;
        (center_x + dx * cos_r - dy * sin_r, center_y + dx * sin_r + dy * cos_r)
    };

    // Draw fixed 1024x1024 cached SVG surface scaled smoothly by px_per_map (zero re-rasterization on zoom)
    save(cr);
    translate(cr, center_x, center_y);
    if rot_rad.abs() > 1e-6 {
        rotate(cr, rot_rad);
    }
    let map_surf = if let Some(m) = built_in {
        map_cache.get_or_render(libs, m.key)
    } else {
        std::ptr::null_mut()
    };
    if !map_surf.is_null() {
        if let (Some(set_surf), Some(paint_alpha)) = (libs.cairo_set_source_surface, libs.cairo_paint_with_alpha) {
            scale_fn(cr, px_per_map, px_per_map);
            set_surf(cr, map_surf, -focus_mx, -focus_my);
            paint_alpha(cr, if cfg.radar.high_contrast { 0.96 } else { 0.85 });
        }
    } else {
        // Fallback tactical grid
        set_rgba(cr, 1.0, 1.0, 1.0, 0.08);
        set_lw(cr, 1.0);
        let step = 64.0 * px_per_map;
        if step >= 12.0 {
            for k in -12..=12 {
                let d = k as f64 * step;
                new_path(cr);
                move_to(cr, -rw, d);
                line_to(cr, rw, d);
                move_to(cr, d, -rh);
                line_to(cr, d, rh);
                stroke(cr);
            }
        }
    }
    restore(cr);

    // Draw world items (grenades, C4, dropped equipment)
    let (item_r, item_g, item_b) = hex_to_rgb_f64(&cfg.radar.colors.item, (0.94, 0.71, 0.42));
    for item in &snapshot.items {
        let show = match item.kind.as_str() {
            "grenade" => cfg.radar.grenades,
            "bomb" => cfg.radar.bomb,
            "equipment" => cfg.radar.equipment,
            _ => false,
        };
        if !show {
            continue;
        }
        let (sx, sy) = world_to_screen(item.position.x as f64, item.position.y as f64);
        if sx < rx - 32.0 || sx > rx + rw + 32.0 || sy < ry - 32.0 || sy > ry + rh + 32.0 {
            continue;
        }
        if item.kind == "bomb" {
            set_rgba(cr, 1.0, 0.84, 0.25, 0.95);
            rect(cr, sx - 5.0, sy - 5.0, 10.0, 10.0);
            fill(cr);
            set_rgba(cr, 0.05, 0.05, 0.05, 0.95);
            set_lw(cr, 1.2);
            rect(cr, sx - 5.0, sy - 5.0, 10.0, 10.0);
            stroke(cr);
        } else if item.kind == "grenade" {
            let gkind = item.grenade.as_deref().unwrap_or("");
            if gkind == "smoke" && item.smoke_active == Some(true) {
                let rad = (144.0 / map_scale) * px_per_map;
                set_rgba(cr, 0.75, 0.78, 0.80, 0.35);
                new_path(cr);
                arc(cr, sx, sy, rad.max(8.0), 0.0, 2.0 * PI);
                fill(cr);
                set_rgba(cr, 0.85, 0.88, 0.90, 0.7);
                set_lw(cr, 1.0);
                new_path(cr);
                arc(cr, sx, sy, rad.max(8.0), 0.0, 2.0 * PI);
                stroke(cr);
            } else {
                let (gr, gg, gb) = match gkind {
                    "fire" | "molotov" | "incendiary" => (1.0, 0.60, 0.33),
                    "he" => (1.0, 0.52, 0.52),
                    "flashbang" => (1.0, 0.95, 0.68),
                    "decoy" => (0.74, 0.69, 1.0),
                    _ => (0.75, 0.78, 0.80),
                };
                set_rgba(cr, gr, gg, gb, 0.9);
                new_path(cr);
                arc(cr, sx, sy, 4.0, 0.0, 2.0 * PI);
                fill(cr);
            }
        } else {
            set_rgba(cr, item_r, item_g, item_b, 0.85);
            rect(cr, sx - 3.0, sy - 3.0, 6.0, 6.0);
            fill(cr);
        }
    }

    // Draw players on 2D radar
    let (local_r, local_g, local_b) = hex_to_rgb_f64(&cfg.radar.colors.local, (0.39, 0.93, 0.76));
    let (team_r, team_g, team_b) = hex_to_rgb_f64(&cfg.radar.colors.team, (0.38, 0.78, 0.91));
    let (enemy_r, enemy_g, enemy_b) = hex_to_rgb_f64(&cfg.radar.colors.enemy, (0.94, 0.45, 0.47));
    let (dead_r, dead_g, dead_b) = hex_to_rgb_f64(&cfg.radar.colors.dead, (0.45, 0.51, 0.54));
    let (unk_r, unk_g, unk_b) = hex_to_rgb_f64(&cfg.radar.colors.unknown, (0.71, 0.76, 0.80));

    let can_text = (libs.cairo_set_font_face.is_some() && !font_face.is_null()
        || libs.cairo_select_font_face.is_some())
        && libs.cairo_set_font_size.is_some()
        && libs.cairo_text_extents.is_some()
        && libs.cairo_show_text.is_some();
    if can_text {
        if !font_face.is_null() {
            if let Some(set_ff) = libs.cairo_set_font_face {
                set_ff(cr, font_face);
            }
        }
        if let Some(set_fs) = libs.cairo_set_font_size {
            set_fs(cr, 10.0);
        }
    }

    for player in &snapshot.players {
        let is_enemy = snapshot.is_enemy(player);
        let is_team = snapshot.is_teammate(player);
        if is_enemy && !cfg.radar.enemies {
            continue;
        }
        if is_team && !cfg.radar.teammates {
            continue;
        }
        if cfg.radar.max_range > 0 && !player.local {
            if let Some(l) = local {
                let dx = (player.position.x - l.position.x) as f64;
                let dy = (player.position.y - l.position.y) as f64;
                let dz = (player.position.z - l.position.z) as f64;
                if (dx * dx + dy * dy + dz * dz).sqrt() * SOURCE_UNITS_TO_METERS > cfg.radar.max_range as f64 {
                    continue;
                }
            }
        }

        let (sx, sy) = world_to_screen(player.position.x as f64, player.position.y as f64);
        if sx < rx - 24.0 || sx > rx + rw + 24.0 || sy < ry - 24.0 || sy > ry + rh + 24.0 {
            continue;
        }

        let (cr_r, cr_g, cr_b) = if !player.alive {
            (dead_r, dead_g, dead_b)
        } else if player.local {
            (local_r, local_g, local_b)
        } else if is_team {
            if cfg.radar.competitive_colors {
                if let Some(idx) = player.competitive_color {
                    COMP_COLORS.get(idx as usize).copied().unwrap_or((team_r, team_g, team_b))
                } else {
                    (team_r, team_g, team_b)
                }
            } else {
                (team_r, team_g, team_b)
            }
        } else if is_enemy {
            (enemy_r, enemy_g, enemy_b)
        } else {
            (unk_r, unk_g, unk_b)
        };

        // Facing direction cone (angle projection only, not wall LOS)
        if cfg.radar.cones && player.alive {
            if let Some(yaw) = player.yaw {
                let dir = -(yaw as f64) * PI / 180.0 + rot_rad;
                let spread = 24.0 * PI / 180.0;
                let len = 34.0;
                set_rgba(cr, cr_r, cr_g, cr_b, 0.18);
                new_path(cr);
                move_to(cr, sx, sy);
                line_to(cr, sx + (dir - spread).cos() * len, sy + (dir - spread).sin() * len);
                line_to(cr, sx + (dir + spread).cos() * len, sy + (dir + spread).sin() * len);
                close_path(cr);
                fill(cr);
            }
        }

        let radius = if player.local { 6.0 } else { 5.0 };
        if !player.alive {
            set_rgba(cr, cr_r, cr_g, cr_b, 0.8);
            set_lw(cr, 1.5);
            new_path(cr);
            move_to(cr, sx - 4.0, sy - 4.0);
            line_to(cr, sx + 4.0, sy + 4.0);
            move_to(cr, sx + 4.0, sy - 4.0);
            line_to(cr, sx - 4.0, sy + 4.0);
            stroke(cr);
        } else {
            if cfg.radar.spotted && player.spotted == Some(true) && is_enemy {
                set_rgba(cr, 1.0, 0.92, 0.4, 0.9);
                set_lw(cr, 1.5);
                new_path(cr);
                arc(cr, sx, sy, radius + 3.0, 0.0, 2.0 * PI);
                stroke(cr);
            }
            set_rgba(cr, cr_r, cr_g, cr_b, 0.96);
            new_path(cr);
            arc(cr, sx, sy, radius, 0.0, 2.0 * PI);
            fill(cr);
            set_rgba(cr, 0.04, 0.05, 0.07, 0.95);
            set_lw(cr, 1.2);
            new_path(cr);
            arc(cr, sx, sy, radius, 0.0, 2.0 * PI);
            stroke(cr);

            if let Some(yaw) = player.yaw {
                let dir = -(yaw as f64) * PI / 180.0 + rot_rad;
                set_rgba(cr, 1.0, 1.0, 1.0, 0.9);
                set_lw(cr, 1.4);
                new_path(cr);
                move_to(cr, sx, sy);
                line_to(cr, sx + dir.cos() * (radius + 5.0), sy + dir.sin() * (radius + 5.0));
                stroke(cr);
            }

            if cfg.radar.health {
                let hp = (player.health as i32).clamp(0, 100);
                let bw = 18.0;
                let bx = sx - bw * 0.5;
                let by = sy + radius + 3.0;
                set_rgba(cr, 0.0, 0.0, 0.0, 0.78);
                rect(cr, bx - 0.5, by - 0.5, bw + 1.0, 3.5);
                fill(cr);
                if hp > 0 {
                    let hc = health_gradient_rgba(hp, 255);
                    let (hr, hg, hb, _) = hc.to_f64_tuple();
                    set_rgba(cr, hr, hg, hb, 0.95);
                    rect(cr, bx, by, bw * (hp as f64 / 100.0), 2.5);
                    fill(cr);
                }
            }
            if cfg.radar.armor {
                if let Some(armor) = player.armor {
                    if armor > 0 {
                        let bw = 18.0;
                        let bx = sx - bw * 0.5;
                        let by = sy + radius + if cfg.radar.health { 7.5 } else { 3.0 };
                        set_rgba(cr, 0.35, 0.72, 1.0, 0.9);
                        rect(cr, bx, by, bw * ((armor as f64).min(100.0) / 100.0), 2.0);
                        fill(cr);
                    }
                }
            }
        }

        if selected_id == Some(player.id) {
            set_rgba(cr, 1.0, 1.0, 1.0, 0.95);
            set_lw(cr, 1.5);
            new_path(cr);
            arc(cr, sx, sy, radius + 5.0, 0.0, 2.0 * PI);
            stroke(cr);
        }

        if can_text && (cfg.radar.names || (cfg.radar.weapons && !player.weapon.is_empty())) {
            text_scratch.clear();
            if cfg.radar.names {
                for ch in player.name.chars().filter(|c| !c.is_control()).take(20) {
                    let mut buf = [0u8; 4];
                    text_scratch.extend_from_slice(ch.encode_utf8(&mut buf).as_bytes());
                }
            }
            if cfg.radar.weapons && !player.weapon.is_empty() {
                if !text_scratch.is_empty() {
                    text_scratch.push(b' ');
                }
                for ch in player.weapon.chars().filter(|c| !c.is_control()).take(16) {
                    let mut buf = [0u8; 4];
                    text_scratch.extend_from_slice(ch.encode_utf8(&mut buf).as_bytes());
                }
            }
            if !text_scratch.is_empty() {
                text_scratch.push(0);
                let c_ptr = text_scratch.as_ptr() as *const c_char;
                let mut ext = CairoTextExtents::default();
                (libs.cairo_text_extents.unwrap())(cr, c_ptr, &mut ext);
                let tx = sx - (ext.width * 0.5 + ext.x_bearing);
                let ty = sy - radius - 4.0;
                set_rgba(cr, 0.0, 0.0, 0.0, 0.85);
                move_to(cr, tx + 1.0, ty + 1.0);
                (libs.cairo_show_text.unwrap())(cr, c_ptr);
                set_rgba(cr, 0.94, 0.96, 0.98, 0.95);
                move_to(cr, tx, ty);
                (libs.cairo_show_text.unwrap())(cr, c_ptr);
            }
        }
    }

    // Crisp minimap border when opacity > 1%
    if is_minimap && cfg.radar.minimap_opacity > 0.01 {
        set_rgba(cr, 1.0, 1.0, 1.0, 0.18);
        set_lw(cr, 1.0);
        rect(cr, rx + 0.5, ry + 0.5, rw - 1.0, rh - 1.0);
        stroke(cr);
    }

    restore(cr);
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::model::Vec3;

    #[test]
    fn health_gradient_endpoints() {
        assert_eq!(health_gradient_rgba(100, 255), RgbaColor::new(46, 230, 107, 255));
        assert_eq!(health_gradient_rgba(1, 255), RgbaColor::new(255, 59, 59, 255));
        let mid = health_gradient_rgba(50, 255);
        assert!(mid.r > 230 && mid.g > 200 && mid.b < 100);
    }

    #[test]
    fn box_projection_reuses_buffer_and_teammate_toggle() {
        let mut snap = RadarSnapshot {
            sequence: 1,
            source: SourceMode::Live,
            local_team: 3,
            ..Default::default()
        };
        snap.players.push(PlayerSnapshot {
            id: 1,
            name: "Local".to_string(),
            team: 3,
            alive: true,
            local: true,
            health: 100,
            position: Vec3 { x: 0.0, y: 0.0, z: 0.0 },
            yaw: Some(0.0),
            pitch: Some(0.0),
            ..Default::default()
        });
        snap.players.push(PlayerSnapshot {
            id: 2,
            name: "Enemy".to_string(),
            team: 2,
            alive: true,
            health: 80,
            position: Vec3 { x: 300.0, y: 0.0, z: 0.0 },
            ..Default::default()
        });
        snap.players.push(PlayerSnapshot {
            id: 3,
            name: "Behind".to_string(),
            team: 2,
            alive: true,
            health: 80,
            position: Vec3 { x: -300.0, y: 0.0, z: 0.0 },
            ..Default::default()
        });
        snap.players.push(PlayerSnapshot {
            id: 4,
            name: "Teammate".to_string(),
            team: 3,
            alive: true,
            health: 95,
            position: Vec3 { x: 300.0, y: 50.0, z: 0.0 },
            ..Default::default()
        });

        let mut cfg = OverlayConfig::default();
        let mut boxes = Vec::with_capacity(64);
        compute_player_boxes_into(&snap, &cfg, 1920.0, 1080.0, &mut boxes);
        assert_eq!(boxes.len(), 1);
        assert_eq!(boxes[0].player_id, 2);
        assert_eq!(boxes[0].player_index, 1);
        assert!(!boxes[0].is_teammate);
        assert!(((boxes[0].left + boxes[0].right) * 0.5 - 960.0).abs() < 1.0);

        cfg.box_cfg.show_teammates = true;
        compute_player_boxes_into(&snap, &cfg, 1920.0, 1080.0, &mut boxes);
        assert_eq!(boxes.len(), 2);
        assert!(boxes.iter().any(|b| b.player_id == 2 && !b.is_teammate));
        assert!(boxes.iter().any(|b| b.player_id == 4 && b.is_teammate));

        cfg.radar.enemies = false;
        compute_player_boxes_into(&snap, &cfg, 1920.0, 1080.0, &mut boxes);
        assert_eq!(boxes.len(), 1);
        assert_eq!(boxes[0].player_id, 4);
        assert!(boxes[0].is_teammate);
    }

    #[test]
    fn minimap_rect_corners_and_intersection() {
        let mut cfg = OverlayConfig::default();
        cfg.radar.minimap_size = 280;
        cfg.radar.minimap_position = "top-left".to_string();
        let tl = minimap_screen_rect(&cfg, 1920.0, 1080.0);
        assert_eq!((tl.x, tl.y), (18, 18));
        assert!(tl.intersects_f64(0.0, 0.0, 50.0, 50.0));
        assert!(!tl.intersects_f64(900.0, 500.0, 1000.0, 600.0));

        cfg.radar.minimap_position = "bottom-right".to_string();
        let br = minimap_screen_rect(&cfg, 1920.0, 1080.0);
        assert_eq!((br.x, br.y), (1920 - 280 - 18, 1080 - 280 - 18));
    }
}
