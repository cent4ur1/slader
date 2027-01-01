mod config;
mod direct_source;
mod hotkeys;
mod ipc;
mod menu_ui;
mod model;
mod options;
mod rasterizer;
mod renderer;
mod sys;
mod web_source;

use crate::config::{default_settings_path, load_overlay_settings, save_overlay_settings, OverlayConfig};
use crate::direct_source::DirectSourceRunner;
use crate::hotkeys::{HyprlandHotkeyRegistrar, X11HotkeyListener};
use crate::ipc::{send_remote_command, ControlServer};
use crate::menu_ui::{MenuAction, MenuUiState, IMGUI_WINDOW_BG};
use crate::model::{RadarSnapshot, SourceMode};
use crate::options::{
    parse_arguments, usage_text, BackendPreference, DataSourceMode, GeometrySpec, OverlayOptions, RemoteCommand,
    CONTROL_MASK, DEFAULT_MENU_HEIGHT, DEFAULT_MENU_WIDTH, MIN_WINDOW_HEIGHT, MIN_WINDOW_WIDTH, MOD1_MASK, MOD4_MASK,
    SHIFT_MASK,
};
use crate::rasterizer::EguiSoftwareRasterizer;
use crate::renderer::{
    boxes_visually_equal, compute_boxes_dirty_rect, compute_player_boxes_into, draw_overlay, minimap_screen_rect,
    CachedMapSurface, ProjectedBox,
};
use crate::sys::{
    Atom, Display, GdkEventButton, GdkEventKey, GdkEventMotion, GdkEventScroll, GdkRectangle, RuntimeLibs, Window,
    XEventBuffer, XRectangle, CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD, CAIRO_FORMAT_ARGB32,
    CAIRO_OPERATOR_CLEAR, CAIRO_OPERATOR_OVER, GDK_BUTTON_PRESS_MASK, GDK_BUTTON_RELEASE_MASK, GDK_FOCUS_CHANGE_MASK,
    GDK_KEY_PRESS_MASK, GDK_KEY_RELEASE_MASK, GDK_LEAVE_NOTIFY_MASK, GDK_POINTER_MOTION_MASK, GDK_SCROLL_DOWN,
    GDK_SCROLL_LEFT, GDK_SCROLL_MASK, GDK_SCROLL_RIGHT, GDK_SCROLL_SMOOTH, GDK_SCROLL_UP, GDK_SMOOTH_SCROLL_MASK,
    GLIB_IO_IN, GTK_WINDOW_TOPLEVEL, LAYER_SHELL_EDGE_BOTTOM, LAYER_SHELL_EDGE_LEFT, LAYER_SHELL_EDGE_RIGHT,
    LAYER_SHELL_EDGE_TOP, LAYER_SHELL_KEYBOARD_NONE, LAYER_SHELL_LAYER_OVERLAY, X11_CLIENT_MESSAGE,
    X11_NET_WM_STATE_ADD, X11_PROP_MODE_REPLACE, X11_SHAPE_INPUT, X11_SHAPE_SET, X11_SHAPE_UNSORTED,
    X11_SUBSTRUCTURE_NOTIFY_MASK, X11_SUBSTRUCTURE_REDIRECT_MASK, X11_XA_ATOM,
};
use crate::web_source::WebSseRunner;

use egui::{Context, Event, Key, Modifiers, PointerButton, Pos2, RawInput, Rect, Vec2};
use std::env;
use std::ffi::{c_char, c_int, c_long, c_uint, c_void, CString};
use std::path::PathBuf;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::Arc;
use std::time::{Duration, Instant};

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum ActiveBackend {
    WaylandLayerShell,
    WaylandToplevel,
    X11,
}

impl ActiveBackend {
    fn label(self) -> &'static str {
        match self {
            ActiveBackend::WaylandLayerShell => "Wayland (layer-shell)",
            ActiveBackend::WaylandToplevel => "Wayland (toplevel)",
            ActiveBackend::X11 => "X11",
        }
    }
}

#[derive(Default)]
struct X11Atoms {
    wm_state: Atom,
    above: Atom,
    sticky: Atom,
    skip_taskbar: Atom,
    skip_pager: Atom,
    fullscreen: Atom,
}

struct AppState {
    libs: Arc<RuntimeLibs>,
    options: OverlayOptions,
    backend: ActiveBackend,
    fullscreen: bool,
    main_loop_running: bool,
    quitting: AtomicBool,

    gdk_display: *mut c_void,
    screen: *mut c_void,
    monitor: *mut c_void,
    monitor_index: i32,
    monitor_rect: GdkRectangle,
    target_rect: GeometrySpec,

    // Window 1: transparent full-monitor click-through overlay
    overlay_window: *mut c_void,
    overlay_area: *mut c_void,
    cached_font_face: *mut c_void,
    map_cache: CachedMapSurface,
    xdisplay: *mut Display,
    xid: Window,
    xshape_available: bool,
    atoms: X11Atoms,
    last_x11_raise: Option<Instant>,
    last_shape_w: i32,
    last_shape_h: i32,
    last_shape_applied: bool,

    // Window 2: native Rust egui Dear ImGui menu (hidden until Insert is pressed)
    menu_window: *mut c_void,
    menu_area: *mut c_void,
    egui_ctx: Context,
    egui_events: Vec<Event>,
    egui_modifiers: Modifiers,
    rasterizer: EguiSoftwareRasterizer,
    menu_ui: MenuUiState,
    started_at: Instant,
    last_menu_toggle: Option<Instant>,

    // Overlay-only settings
    settings_path: PathBuf,
    config: OverlayConfig,
    config_dirty: bool,
    selected_player_id: Option<u32>,

    // Data sources
    web_runner: WebSseRunner,
    direct_runner: DirectSourceRunner,
    snapshot: RadarSnapshot,
    status_note: String,
    map_report: String,
    map_keys: Vec<String>,
    capture_hz: u32,
    web_connected: bool,
    web_attempted: bool,
    last_web_version: u64,
    last_direct_version: u64,

    // Dirty-rect & reusable scratch buffers (zero per-frame allocations)
    prev_boxes: Vec<ProjectedBox>,
    curr_boxes: Vec<ProjectedBox>,
    text_scratch: Vec<u8>,
    last_drawn_selected: Option<u32>,
    last_drawn_source: SourceMode,
    need_full_overlay_redraw: bool,
    last_minimap_draw: Instant,
    last_tick_at: Option<Instant>,
    last_menu_repaint: Instant,
    last_menu_sig: (SourceMode, u32, usize, bool),

    // Control IPC, hotkeys, GLib source IDs
    ipc: Option<ControlServer>,
    x11_hotkeys: X11HotkeyListener,
    hyprland_hotkeys: HyprlandHotkeyRegistrar,
    tick_id: c_uint,
    timeout_id: c_uint,
    save_source_id: c_uint,
    ipc_source_id: c_uint,
    sigint_source_id: c_uint,
    sigterm_source_id: c_uint,
    sigusr1_source_id: c_uint,
    debug_source_id: c_uint,
    draw_count: u64,
}

impl AppState {
    fn is_direct(&self) -> bool {
        self.config.source.mode == DataSourceMode::Memory
    }

    fn overlay_size(&self) -> (f64, f64) {
        if !self.overlay_window.is_null() {
            if let (Some(gw), Some(gh)) = (
                self.libs.gtk_widget_get_allocated_width,
                self.libs.gtk_widget_get_allocated_height,
            ) {
                let w = unsafe { gw(self.overlay_window) };
                let h = unsafe { gh(self.overlay_window) };
                if w > 1 && h > 1 {
                    return (w as f64, h as f64);
                }
            }
        }
        (self.target_rect.width.max(1) as f64, self.target_rect.height.max(1) as f64)
    }

    fn active_map_key(&self) -> String {
        if self.snapshot.source == SourceMode::Demo {
            return "de_mirage".to_string();
        }
        if !self.config.radar.map.is_empty() {
            return self.config.radar.map.clone();
        }
        if let Some(m) = self.map_report.strip_prefix("map ") {
            if !m.is_empty() {
                return m.to_string();
            }
        }
        self.snapshot.map.clone()
    }

    fn is_menu_visible(&self) -> bool {
        if self.menu_window.is_null() {
            return false;
        }
        self.libs
            .gtk_widget_get_visible
            .map_or(false, |f| unsafe { f(self.menu_window) != 0 })
    }

    fn queue_menu_redraw(&self) {
        if !self.menu_area.is_null() && self.is_menu_visible() {
            if let Some(q) = self.libs.gtk_widget_queue_draw {
                unsafe { q(self.menu_area) };
            }
        }
    }

    fn queue_overlay_full_redraw(&mut self) {
        self.need_full_overlay_redraw = true;
        if !self.overlay_area.is_null() {
            if let Some(q) = self.libs.gtk_widget_queue_draw {
                unsafe { q(self.overlay_area) };
            }
        }
    }

    fn set_menu_visible(&mut self, visible: bool) {
        if self.menu_window.is_null() || self.quitting.load(Ordering::Relaxed) {
            return;
        }
        if visible {
            if let Some(show) = self.libs.gtk_widget_show_all {
                unsafe { show(self.menu_window) };
            }
            if let Some(present) = self.libs.gtk_window_present {
                unsafe { present(self.menu_window) };
            }
            if let Some(focus) = self.libs.gtk_widget_grab_focus {
                if !self.menu_area.is_null() {
                    unsafe { focus(self.menu_area) };
                }
            }
            self.queue_menu_redraw();
        } else if let Some(hide) = self.libs.gtk_widget_hide {
            unsafe { hide(self.menu_window) };
        }
    }

    fn want_world_items(&self) -> bool {
        self.config.radar.show_radar
            && (self.config.radar.grenades || self.config.radar.equipment || self.config.radar.bomb)
    }

    fn sync_sources(&mut self) {
        if self.quitting.load(Ordering::Relaxed) {
            return;
        }
        if self.is_direct() {
            if self.web_runner.is_running() {
                self.web_runner.stop();
                self.web_connected = false;
                self.web_attempted = false;
                self.last_web_version = 0;
            }
            let want_items = self.want_world_items();
            if !self.direct_runner.is_running() {
                self.direct_runner.start(self.config.source.poll_ms, want_items);
            } else {
                self.direct_runner.set_poll_ms(self.config.source.poll_ms);
                self.direct_runner.set_want_items(want_items);
            }
        } else {
            if self.direct_runner.is_running() {
                self.direct_runner.stop();
                self.last_direct_version = 0;
            }
            if !self.web_runner.is_running() {
                self.web_runner.start(&self.options.url);
            }
        }
        self.queue_overlay_full_redraw();
    }

    fn handle_command(&mut self, cmd: RemoteCommand) {
        match cmd {
            RemoteCommand::ToggleMenu => {
                let now = Instant::now();
                if self
                    .last_menu_toggle
                    .map_or(false, |t| now.duration_since(t) < Duration::from_millis(100))
                {
                    return;
                }
                self.last_menu_toggle = Some(now);
                let vis = self.is_menu_visible();
                self.set_menu_visible(!vis);
            }
            RemoteCommand::ShowMenu => self.set_menu_visible(true),
            RemoteCommand::HideMenu => self.set_menu_visible(false),
            RemoteCommand::Reload => {
                if self.is_direct() {
                    self.direct_runner.stop();
                    self.last_direct_version = 0;
                    let want_items = self.want_world_items();
                    self.direct_runner.start(self.config.source.poll_ms, want_items);
                } else {
                    self.web_runner.stop();
                    self.last_web_version = 0;
                    self.web_runner.start(&self.options.url);
                }
                self.queue_overlay_full_redraw();
                self.queue_menu_redraw();
            }
            RemoteCommand::Quit => self.request_shutdown(std::ptr::null_mut()),
            RemoteCommand::None => {}
        }
    }

    fn schedule_save(&mut self) {
        self.config_dirty = true;
        if self.quitting.load(Ordering::Relaxed) || self.save_source_id != 0 {
            return;
        }
        if let Some(add) = self.libs.g_timeout_add {
            self.save_source_id = unsafe { add(250, on_save_timeout, (self as *mut AppState).cast()) };
        }
    }

    fn flush_save(&mut self) {
        if self.config_dirty {
            if save_overlay_settings(&self.settings_path, &self.config) {
                self.config_dirty = false;
            }
        }
    }

    fn cancel_source(libs: &RuntimeLibs, id: &mut c_uint) {
        if *id != 0 {
            if let Some(rem) = libs.g_source_remove {
                unsafe { rem(*id) };
            }
            *id = 0;
        }
    }

    fn poll_data(&mut self) {
        if self.quitting.load(Ordering::Relaxed) {
            return;
        }
        let mut updated = false;
        if self.is_direct() {
            let v = self.direct_runner.version();
            if v != self.last_direct_version {
                self.last_direct_version = v;
                if self.direct_runner.read_latest_into(
                    &mut self.snapshot,
                    &mut self.status_note,
                    &mut self.capture_hz,
                ) {
                    updated = true;
                }
            }
        } else {
            let v = self.web_runner.version();
            if v != self.last_web_version {
                self.last_web_version = v;
                let st = self.web_runner.latest();
                self.snapshot = st.snapshot;
                self.status_note = st.status;
                self.map_report = st.map_report;
                if !st.map_keys.is_empty() {
                    self.map_keys = st.map_keys;
                }
                self.capture_hz = st.hz;
                self.web_connected = st.connected;
                self.web_attempted = st.attempted;
                updated = true;
            }
        }

        if !updated {
            if self.is_menu_visible()
                && self.menu_ui.needs_live_repaint()
                && self.last_menu_repaint.elapsed() >= Duration::from_millis(500)
            {
                self.last_menu_repaint = Instant::now();
                self.queue_menu_redraw();
            }
            return;
        }

        let (w, h) = self.overlay_size();
        let fullscreen_radar = self.config.radar.show_radar && self.config.radar.layout == "fullscreen";
        let force_full =
            fullscreen_radar || self.need_full_overlay_redraw || self.snapshot.source != self.last_drawn_source;

        // Project player boxes ONCE into reusable `curr_boxes` buffer (reused directly by draw_overlay).
        std::mem::swap(&mut self.prev_boxes, &mut self.curr_boxes);
        compute_player_boxes_into(&self.snapshot, &self.config, w, h, &mut self.curr_boxes);

        if force_full {
            self.need_full_overlay_redraw = false;
            self.last_drawn_source = self.snapshot.source;
            self.last_drawn_selected = self.selected_player_id;
            self.last_minimap_draw = Instant::now();
            if !self.overlay_area.is_null() {
                if let Some(q) = self.libs.gtk_widget_queue_draw {
                    unsafe { q(self.overlay_area) };
                }
            }
        } else if !self.overlay_area.is_null() {
            // Dirty-rect partial redraw for moving flat boxes
            if self.config.radar.boxes
                && !boxes_visually_equal(
                    &self.prev_boxes,
                    &self.curr_boxes,
                    self.last_drawn_selected,
                    self.selected_player_id,
                )
            {
                let dirty = compute_boxes_dirty_rect(&self.prev_boxes, &self.curr_boxes, w, h);
                self.last_drawn_selected = self.selected_player_id;
                if !dirty.is_empty() {
                    if let Some(qa) = self.libs.gtk_widget_queue_draw_area {
                        unsafe { qa(self.overlay_area, dirty.x, dirty.y, dirty.width, dirty.height) };
                    } else if let Some(q) = self.libs.gtk_widget_queue_draw {
                        unsafe { q(self.overlay_area) };
                    }
                }
            }

            // Dirty-rect partial redraw strictly for the corner minimap rectangle (avoids full-screen upload)
            if self.config.radar.show_radar && !fullscreen_radar {
                let min_gap = if self.config.radar.boxes {
                    Duration::from_millis(33)
                } else {
                    Duration::from_millis(16)
                };
                if self.last_minimap_draw.elapsed() >= min_gap {
                    self.last_minimap_draw = Instant::now();
                    let mrect = minimap_screen_rect(&self.config, w, h);
                    if !mrect.is_empty() {
                        if let Some(qa) = self.libs.gtk_widget_queue_draw_area {
                            unsafe { qa(self.overlay_area, mrect.x, mrect.y, mrect.width, mrect.height) };
                        } else if let Some(q) = self.libs.gtk_widget_queue_draw {
                            unsafe { q(self.overlay_area) };
                        }
                    }
                }
            }
        }

        if self.is_menu_visible() {
            let sig = (
                self.snapshot.source,
                self.capture_hz,
                self.snapshot.players.len(),
                self.web_connected,
            );
            let sig_changed = sig != self.last_menu_sig;
            let periodic = self.menu_ui.needs_live_repaint()
                && self.last_menu_repaint.elapsed() >= Duration::from_millis(250);
            if sig_changed || periodic {
                self.last_menu_sig = sig;
                self.last_menu_repaint = Instant::now();
                self.queue_menu_redraw();
            }
        }
    }

    fn apply_click_through(&mut self, force: bool) {
        if self.overlay_window.is_null() || self.quitting.load(Ordering::Relaxed) {
            return;
        }
        let alloc_w = self
            .libs
            .gtk_widget_get_allocated_width
            .map_or(0, |f| unsafe { f(self.overlay_window) });
        let alloc_h = self
            .libs
            .gtk_widget_get_allocated_height
            .map_or(0, |f| unsafe { f(self.overlay_window) });
        if !force && self.last_shape_applied && alloc_w == self.last_shape_w && alloc_h == self.last_shape_h {
            return;
        }
        self.last_shape_applied = true;
        self.last_shape_w = alloc_w;
        self.last_shape_h = alloc_h;

        unsafe {
            let empty = (self.libs.cairo_region_create.unwrap())();
            (self.libs.gtk_widget_input_shape_combine_region.unwrap())(self.overlay_window, empty);
            if !self.overlay_area.is_null() {
                (self.libs.gtk_widget_input_shape_combine_region.unwrap())(self.overlay_area, empty);
            }
            let win_gdk = (self.libs.gtk_widget_get_window.unwrap())(self.overlay_window);
            if !win_gdk.is_null() {
                (self.libs.gdk_window_input_shape_combine_region.unwrap())(win_gdk, empty, 0, 0);
            }
            if !self.overlay_area.is_null() {
                let area_gdk = (self.libs.gtk_widget_get_window.unwrap())(self.overlay_area);
                if !area_gdk.is_null() && area_gdk != win_gdk {
                    (self.libs.gdk_window_input_shape_combine_region.unwrap())(area_gdk, empty, 0, 0);
                }
            }
            (self.libs.cairo_region_destroy.unwrap())(empty);
        }

        if self.backend == ActiveBackend::X11 {
            if !self.xdisplay.is_null() && self.xid != 0 && self.xshape_available {
                if let (Some(combine), Some(flush)) = (self.libs.XShapeCombineRectangles, self.libs.XFlush) {
                    x11_trap_call(&self.libs, self.gdk_display, || unsafe {
                        let empty_rect = XRectangle::default();
                        combine(
                            self.xdisplay,
                            self.xid,
                            X11_SHAPE_INPUT,
                            0,
                            0,
                            &empty_rect,
                            0,
                            X11_SHAPE_SET,
                            X11_SHAPE_UNSORTED,
                        );
                        flush(self.xdisplay);
                    });
                }
            }
        } else if let Some(q) = self.libs.gtk_widget_queue_draw {
            unsafe { q(self.overlay_window) };
        }
    }

    fn resolve_monitor(&mut self) -> Result<(), String> {
        let count = if !self.gdk_display.is_null() {
            unsafe { (self.libs.gdk_display_get_n_monitors.unwrap())(self.gdk_display) }
        } else {
            0
        };
        self.monitor = std::ptr::null_mut();
        self.monitor_index = -1;

        if let Some(idx) = self.options.monitor {
            if count <= 0 || idx >= count {
                return Err(format!(
                    "--monitor {idx} is out of range (detected monitors: {count})"
                ));
            }
            self.monitor_index = idx;
            self.monitor = unsafe { (self.libs.gdk_display_get_monitor.unwrap())(self.gdk_display, idx) };
        } else if !self.gdk_display.is_null() && count > 0 {
            self.monitor = unsafe { (self.libs.gdk_display_get_primary_monitor.unwrap())(self.gdk_display) };
            if !self.monitor.is_null() {
                for i in 0..count {
                    let m = unsafe { (self.libs.gdk_display_get_monitor.unwrap())(self.gdk_display, i) };
                    if m == self.monitor {
                        self.monitor_index = i;
                        break;
                    }
                }
            }
            if self.monitor.is_null() {
                self.monitor_index = 0;
                self.monitor = unsafe { (self.libs.gdk_display_get_monitor.unwrap())(self.gdk_display, 0) };
            }
        }

        if !self.monitor.is_null() {
            unsafe { (self.libs.gdk_monitor_get_geometry.unwrap())(self.monitor, &mut self.monitor_rect) };
        } else if !self.screen.is_null() {
            self.monitor_rect = GdkRectangle {
                x: 0,
                y: 0,
                width: unsafe { (self.libs.gdk_screen_get_width.unwrap())(self.screen) },
                height: unsafe { (self.libs.gdk_screen_get_height.unwrap())(self.screen) },
            };
        }

        self.target_rect = self.options.geometry.unwrap_or(GeometrySpec {
            width: self.monitor_rect.width,
            height: self.monitor_rect.height,
            x: self.monitor_rect.x,
            y: self.monitor_rect.y,
        });
        Ok(())
    }

    fn apply_monitor_resolution(&self) {
        if self.overlay_window.is_null() || self.quitting.load(Ordering::Relaxed) {
            return;
        }
        if self.backend == ActiveBackend::WaylandLayerShell {
            apply_wayland_layer_geometry(&self.libs, self.overlay_window, self.monitor, self.fullscreen, self.target_rect);
            return;
        }
        unsafe {
            (self.libs.gtk_window_set_default_size.unwrap())(
                self.overlay_window,
                self.target_rect.width,
                self.target_rect.height,
            );
            (self.libs.gtk_window_resize.unwrap())(
                self.overlay_window,
                self.target_rect.width,
                self.target_rect.height,
            );
            if self.backend == ActiveBackend::X11 {
                (self.libs.gtk_window_move.unwrap())(self.overlay_window, self.target_rect.x, self.target_rect.y);
            }
            if self.fullscreen {
                if !self.screen.is_null() && self.monitor_index >= 0 {
                    (self.libs.gtk_window_fullscreen_on_monitor.unwrap())(
                        self.overlay_window,
                        self.screen,
                        self.monitor_index,
                    );
                } else {
                    (self.libs.gtk_window_fullscreen.unwrap())(self.overlay_window);
                }
            }
        }
    }

    fn request_shutdown(&mut self, already_destroying: *mut c_void) {
        if self.quitting.swap(true, Ordering::SeqCst) {
            return;
        }
        if self.tick_id != 0 && !self.overlay_window.is_null() {
            if let Some(rem) = self.libs.gtk_widget_remove_tick_callback {
                unsafe { rem(self.overlay_window, self.tick_id) };
            }
            self.tick_id = 0;
        }
        Self::cancel_source(&self.libs, &mut self.timeout_id);
        Self::cancel_source(&self.libs, &mut self.save_source_id);
        Self::cancel_source(&self.libs, &mut self.debug_source_id);
        self.direct_runner.stop();
        self.web_runner.stop();
        self.x11_hotkeys.stop();
        self.hyprland_hotkeys.stop();
        self.flush_save();

        let menu_win = self.menu_window;
        let overlay_win = self.overlay_window;
        self.menu_window = std::ptr::null_mut();
        self.menu_area = std::ptr::null_mut();
        self.overlay_window = std::ptr::null_mut();
        self.overlay_area = std::ptr::null_mut();

        if !menu_win.is_null() && menu_win != already_destroying {
            unsafe { (self.libs.gtk_widget_destroy.unwrap())(menu_win) };
        }
        if !overlay_win.is_null() && overlay_win != already_destroying {
            unsafe { (self.libs.gtk_widget_destroy.unwrap())(overlay_win) };
        }
        if self.main_loop_running {
            self.main_loop_running = false;
            unsafe { (self.libs.gtk_main_quit.unwrap())() };
        }
    }
}

fn x11_trap_call(libs: &RuntimeLibs, gdk_display: *mut c_void, f: impl FnOnce()) {
    let trapped = !gdk_display.is_null()
        && libs.gdk_x11_display_error_trap_push.is_some()
        && libs.gdk_x11_display_error_trap_pop_ignored.is_some();
    if trapped {
        unsafe { (libs.gdk_x11_display_error_trap_push.unwrap())(gdk_display) };
    }
    f();
    if trapped {
        unsafe { (libs.gdk_x11_display_error_trap_pop_ignored.unwrap())(gdk_display) };
    }
}

fn x11_init_atoms(libs: &RuntimeLibs, gdk_display: *mut c_void, dpy: *mut Display) -> X11Atoms {
    let mut atoms = X11Atoms::default();
    if dpy.is_null() {
        return atoms;
    }
    let Some(intern) = libs.XInternAtom else {
        return atoms;
    };
    x11_trap_call(libs, gdk_display, || unsafe {
        let get = |name: &str| {
            let c = CString::new(name).unwrap();
            intern(dpy, c.as_ptr(), 0)
        };
        atoms.wm_state = get("_NET_WM_STATE");
        atoms.above = get("_NET_WM_STATE_ABOVE");
        atoms.sticky = get("_NET_WM_STATE_STICKY");
        atoms.skip_taskbar = get("_NET_WM_STATE_SKIP_TASKBAR");
        atoms.skip_pager = get("_NET_WM_STATE_SKIP_PAGER");
        atoms.fullscreen = get("_NET_WM_STATE_FULLSCREEN");
    });
    atoms
}

fn x11_set_premap_wm_state(
    libs: &RuntimeLibs,
    gdk_display: *mut c_void,
    dpy: *mut Display,
    xid: Window,
    atoms: &X11Atoms,
    fullscreen: bool,
) {
    if dpy.is_null() || xid == 0 || atoms.wm_state == 0 {
        return;
    }
    let (Some(chg), Some(flush)) = (libs.XChangeProperty, libs.XFlush) else {
        return;
    };
    x11_trap_call(libs, gdk_display, || unsafe {
        let mut flags = [atoms.above, atoms.sticky, atoms.skip_taskbar, atoms.skip_pager, 0];
        let mut count = 4;
        if fullscreen && atoms.fullscreen != 0 {
            flags[count] = atoms.fullscreen;
            count += 1;
        }
        chg(
            dpy,
            xid,
            atoms.wm_state,
            X11_XA_ATOM,
            32,
            X11_PROP_MODE_REPLACE,
            flags.as_ptr().cast(),
            count as c_int,
        );
        flush(dpy);
    });
}

fn x11_assert_above(
    libs: &RuntimeLibs,
    gdk_display: *mut c_void,
    dpy: *mut Display,
    xid: Window,
    atoms: &X11Atoms,
) {
    if dpy.is_null() || xid == 0 || atoms.wm_state == 0 {
        return;
    }
    let (Some(root_fn), Some(send), Some(raise), Some(flush)) = (
        libs.XDefaultRootWindow,
        libs.XSendEvent,
        libs.XRaiseWindow,
        libs.XFlush,
    ) else {
        return;
    };
    x11_trap_call(libs, gdk_display, || unsafe {
        let root = root_fn(dpy);
        let mut ev = XEventBuffer::default();
        ev.xclient.event_type = X11_CLIENT_MESSAGE;
        ev.xclient.window = xid;
        ev.xclient.message_type = atoms.wm_state;
        ev.xclient.format = 32;
        ev.xclient.data_l[0] = X11_NET_WM_STATE_ADD;
        ev.xclient.data_l[1] = atoms.above as c_long;
        ev.xclient.data_l[2] = atoms.sticky as c_long;
        ev.xclient.data_l[3] = 1;
        send(
            dpy,
            root,
            0,
            X11_SUBSTRUCTURE_REDIRECT_MASK | X11_SUBSTRUCTURE_NOTIFY_MASK,
            (&mut ev as *mut XEventBuffer).cast(),
        );
        raise(dpy, xid);
        flush(dpy);
    });
}

fn apply_wayland_layer_geometry(
    libs: &RuntimeLibs,
    window: *mut c_void,
    monitor: *mut c_void,
    fullscreen: bool,
    geom: GeometrySpec,
) {
    if window.is_null() {
        return;
    }
    let (Some(anchor), Some(margin), Some(excl)) = (
        libs.gtk_layer_set_anchor,
        libs.gtk_layer_set_margin,
        libs.gtk_layer_set_exclusive_zone,
    ) else {
        return;
    };
    unsafe {
        if !monitor.is_null() {
            if let Some(set_mon) = libs.gtk_layer_set_monitor {
                set_mon(window, monitor);
            }
        }
        if fullscreen {
            anchor(window, LAYER_SHELL_EDGE_LEFT, 1);
            anchor(window, LAYER_SHELL_EDGE_RIGHT, 1);
            anchor(window, LAYER_SHELL_EDGE_TOP, 1);
            anchor(window, LAYER_SHELL_EDGE_BOTTOM, 1);
            margin(window, LAYER_SHELL_EDGE_LEFT, 0);
            margin(window, LAYER_SHELL_EDGE_RIGHT, 0);
            margin(window, LAYER_SHELL_EDGE_TOP, 0);
            margin(window, LAYER_SHELL_EDGE_BOTTOM, 0);
            excl(window, -1);
            (libs.gtk_widget_set_size_request.unwrap())(window, -1, -1);
        } else {
            anchor(window, LAYER_SHELL_EDGE_LEFT, 1);
            anchor(window, LAYER_SHELL_EDGE_TOP, 1);
            anchor(window, LAYER_SHELL_EDGE_RIGHT, 0);
            anchor(window, LAYER_SHELL_EDGE_BOTTOM, 0);
            margin(window, LAYER_SHELL_EDGE_LEFT, geom.x.max(0));
            margin(window, LAYER_SHELL_EDGE_TOP, geom.y.max(0));
            margin(window, LAYER_SHELL_EDGE_RIGHT, 0);
            margin(window, LAYER_SHELL_EDGE_BOTTOM, 0);
            excl(window, 0);
            let w = geom.width.max(MIN_WINDOW_WIDTH);
            let h = geom.height.max(MIN_WINDOW_HEIGHT);
            (libs.gtk_widget_set_size_request.unwrap())(window, w, h);
            (libs.gtk_window_resize.unwrap())(window, w, h);
        }
    }
}

fn apply_rgba_visual(libs: &RuntimeLibs, window: *mut c_void) {
    unsafe {
        let screen = (libs.gtk_widget_get_screen.unwrap())(window);
        if screen.is_null() {
            return;
        }
        let visual = (libs.gdk_screen_get_rgba_visual.unwrap())(screen);
        if !visual.is_null() {
            (libs.gtk_widget_set_visual.unwrap())(window, visual);
        } else {
            eprintln!("Sladar overlay: no ARGB visual available; transparent pixels may be opaque");
        }
    }
}

fn gdk_modifiers_to_egui(state: u32) -> Modifiers {
    Modifiers {
        alt: (state & MOD1_MASK) != 0,
        ctrl: (state & CONTROL_MASK) != 0,
        shift: (state & SHIFT_MASK) != 0,
        mac_cmd: false,
        command: (state & CONTROL_MASK) != 0,
    }
}

fn gdk_keyval_to_egui_key(keyval: u32) -> Option<Key> {
    match keyval {
        0xff08 => Some(Key::Backspace),
        0xff09 | 0xfe20 => Some(Key::Tab),
        0xff0d | 0xff8d => Some(Key::Enter),
        0xff1b => Some(Key::Escape),
        0xff50 => Some(Key::Home),
        0xff51 => Some(Key::ArrowLeft),
        0xff52 => Some(Key::ArrowUp),
        0xff53 => Some(Key::ArrowRight),
        0xff54 => Some(Key::ArrowDown),
        0xff55 => Some(Key::PageUp),
        0xff56 => Some(Key::PageDown),
        0xff57 => Some(Key::End),
        0xff63 => Some(Key::Insert),
        0xffff => Some(Key::Delete),
        0x0020 => Some(Key::Space),
        0x0061 | 0x0041 => Some(Key::A),
        0x0063 | 0x0043 => Some(Key::C),
        0x0076 | 0x0056 => Some(Key::V),
        0x0078 | 0x0058 => Some(Key::X),
        0x007a | 0x005a => Some(Key::Z),
        _ => None,
    }
}

// ============================================================================
// GTK / GDK / GLib C Callbacks
// ============================================================================

unsafe extern "C" fn on_overlay_win_draw(_widget: *mut c_void, cr: *mut c_void, data: *mut c_void) -> c_int {
    let state = &*(data as *const AppState);
    (state.libs.cairo_save.unwrap())(cr);
    (state.libs.cairo_set_source_rgba.unwrap())(cr, 0.0, 0.0, 0.0, 0.0);
    (state.libs.cairo_set_operator.unwrap())(cr, CAIRO_OPERATOR_CLEAR);
    (state.libs.cairo_paint.unwrap())(cr);
    (state.libs.cairo_restore.unwrap())(cr);
    0
}

unsafe extern "C" fn on_overlay_area_draw(widget: *mut c_void, cr: *mut c_void, data: *mut c_void) -> c_int {
    let state = &mut *(data as *mut AppState);
    (state.libs.cairo_save.unwrap())(cr);
    (state.libs.cairo_set_source_rgba.unwrap())(cr, 0.0, 0.0, 0.0, 0.0);
    (state.libs.cairo_set_operator.unwrap())(cr, CAIRO_OPERATOR_CLEAR);
    (state.libs.cairo_paint.unwrap())(cr);
    (state.libs.cairo_restore.unwrap())(cr);

    state.draw_count += 1;
    let mut w = state.target_rect.width.max(1) as f64;
    let mut h = state.target_rect.height.max(1) as f64;
    if !widget.is_null() {
        let aw = (state.libs.gtk_widget_get_allocated_width.unwrap())(widget);
        let ah = (state.libs.gtk_widget_get_allocated_height.unwrap())(widget);
        if aw > 1 && ah > 1 {
            w = aw as f64;
            h = ah as f64;
        }
    }
    let map_key = state.active_map_key();
    if state.need_full_overlay_redraw {
        compute_player_boxes_into(&state.snapshot, &state.config, w, h, &mut state.curr_boxes);
        state.need_full_overlay_redraw = false;
    }
    draw_overlay(
        &state.libs,
        cr,
        state.cached_font_face,
        &mut state.map_cache,
        &mut state.text_scratch,
        w,
        h,
        &state.snapshot,
        &state.curr_boxes,
        &state.config,
        state.selected_player_id,
        &map_key,
    );
    1
}

unsafe extern "C" fn on_menu_area_draw(widget: *mut c_void, cr: *mut c_void, data: *mut c_void) -> c_int {
    let state = &mut *(data as *mut AppState);
    if state.quitting.load(Ordering::Relaxed) {
        return 1;
    }
    let logical_w = (state.libs.gtk_widget_get_allocated_width.unwrap())(widget).max(1);
    let logical_h = (state.libs.gtk_widget_get_allocated_height.unwrap())(widget).max(1);
    let scale = state
        .libs
        .gtk_widget_get_scale_factor
        .map_or(1, |f| f(widget).max(1)) as f32;
    let phys_w = ((logical_w as f32) * scale).round() as usize;
    let phys_h = ((logical_h as f32) * scale).round() as usize;

    let raw_input = RawInput {
        screen_rect: Some(Rect::from_min_size(
            Pos2::ZERO,
            Vec2::new(logical_w as f32, logical_h as f32),
        )),
        time: Some(state.started_at.elapsed().as_secs_f64()),
        modifiers: state.egui_modifiers,
        events: std::mem::take(&mut state.egui_events),
        ..Default::default()
    };

    let (overlay_w, _) = state.overlay_size();
    let mut cfg_changed = false;
    let mut action: Option<MenuAction> = None;

    let full_output = state.egui_ctx.run(raw_input, |ctx| {
        let (ch, act) = state.menu_ui.build(
            ctx,
            &mut state.config,
            &state.snapshot,
            &state.status_note,
            state.capture_hz,
            state.web_connected,
            state.web_attempted,
            &state.map_report,
            &state.map_keys,
            &mut state.selected_player_id,
            &state.options.url,
            &state.options.hotkey.label,
            overlay_w,
        );
        cfg_changed = ch;
        action = act;
    });

    state.rasterizer.apply_textures(&full_output.textures_delta);
    let primitives = state
        .egui_ctx
        .tessellate(full_output.shapes, scale);
    state
        .rasterizer
        .render(phys_w, phys_h, scale, IMGUI_WINDOW_BG, &primitives);

    if !state.rasterizer.buffer.is_empty() {
        let stride = (phys_w * 4) as c_int;
        let surf = (state.libs.cairo_image_surface_create_for_data.unwrap())(
            state.rasterizer.buffer.as_mut_ptr().cast::<u8>(),
            CAIRO_FORMAT_ARGB32,
            phys_w as c_int,
            phys_h as c_int,
            stride,
        );
        if !surf.is_null() {
            (state.libs.cairo_save.unwrap())(cr);
            (state.libs.cairo_set_operator.unwrap())(cr, CAIRO_OPERATOR_OVER);
            if scale > 1.01 {
                (state.libs.cairo_scale.unwrap())(cr, 1.0 / scale as f64, 1.0 / scale as f64);
            }
            (state.libs.cairo_set_source_surface.unwrap())(cr, surf, 0.0, 0.0);
            (state.libs.cairo_paint.unwrap())(cr);
            (state.libs.cairo_restore.unwrap())(cr);
            (state.libs.cairo_surface_destroy.unwrap())(surf);
        }
    }

    if cfg_changed {
        state.schedule_save();
        state.sync_sources();
        state.queue_overlay_full_redraw();
    }
    if let Some(act) = action {
        match act {
            MenuAction::Reload => state.handle_command(RemoteCommand::Reload),
            MenuAction::Hide => state.set_menu_visible(false),
            MenuAction::Quit => state.request_shutdown(std::ptr::null_mut()),
        }
    } else if full_output.viewport_output.values().any(|v| v.repaint_delay <= Duration::from_millis(50)) {
        state.queue_menu_redraw();
    }

    1
}

unsafe extern "C" fn on_menu_motion(_widget: *mut c_void, ev: *mut GdkEventMotion, data: *mut c_void) -> c_int {
    let state = &mut *(data as *mut AppState);
    if !ev.is_null() {
        let e = *ev;
        state.egui_modifiers = gdk_modifiers_to_egui(e.state);
        state
            .egui_events
            .push(Event::PointerMoved(Pos2::new(e.x as f32, e.y as f32)));
        state.queue_menu_redraw();
    }
    0
}

unsafe extern "C" fn on_menu_button(widget: *mut c_void, ev: *mut GdkEventButton, data: *mut c_void) -> c_int {
    let state = &mut *(data as *mut AppState);
    if !ev.is_null() {
        let e = *ev;
        // Ignore GTK synthetic double/triple-click events (5/6); GTK already delivers regular press (4) + release (7).
        if e.event_type != 4 && e.event_type != 7 {
            return 1;
        }
        let pressed = e.event_type == 4;
        if pressed {
            if let Some(focus) = state.libs.gtk_widget_grab_focus {
                focus(widget);
            }
        }
        let btn = match e.button {
            1 => Some(PointerButton::Primary),
            2 => Some(PointerButton::Middle),
            3 => Some(PointerButton::Secondary),
            _ => None,
        };
        state.egui_modifiers = gdk_modifiers_to_egui(e.state);
        if let Some(button) = btn {
            state.egui_events.push(Event::PointerButton {
                pos: Pos2::new(e.x as f32, e.y as f32),
                button,
                pressed,
                modifiers: state.egui_modifiers,
            });
            state.queue_menu_redraw();
        }
    }
    1
}

unsafe extern "C" fn on_menu_scroll(_widget: *mut c_void, ev: *mut GdkEventScroll, data: *mut c_void) -> c_int {
    let state = &mut *(data as *mut AppState);
    if !ev.is_null() {
        let e = *ev;
        state.egui_modifiers = gdk_modifiers_to_egui(e.state);
        let delta = match e.direction {
            GDK_SCROLL_UP => Vec2::new(0.0, 40.0),
            GDK_SCROLL_DOWN => Vec2::new(0.0, -40.0),
            GDK_SCROLL_LEFT => Vec2::new(40.0, 0.0),
            GDK_SCROLL_RIGHT => Vec2::new(-40.0, 0.0),
            GDK_SCROLL_SMOOTH => Vec2::new((-e.delta_x * 40.0) as f32, (-e.delta_y * 40.0) as f32),
            _ => Vec2::ZERO,
        };
        if delta != Vec2::ZERO {
            state.egui_events.push(Event::MouseWheel {
                unit: egui::MouseWheelUnit::Point,
                delta,
                modifiers: state.egui_modifiers,
            });
            state.queue_menu_redraw();
        }
    }
    1
}

unsafe extern "C" fn on_menu_leave(_widget: *mut c_void, _ev: *mut c_void, data: *mut c_void) -> c_int {
    let state = &mut *(data as *mut AppState);
    state.egui_events.push(Event::PointerGone);
    state.queue_menu_redraw();
    0
}

unsafe extern "C" fn on_menu_key_press(_widget: *mut c_void, ev: *mut GdkEventKey, data: *mut c_void) -> c_int {
    let state = &mut *(data as *mut AppState);
    if ev.is_null() || state.quitting.load(Ordering::Relaxed) {
        return 0;
    }
    let e = *ev;
    // Check menu toggle hotkey (default: Insert)
    if let (Some(from_name), Some(to_lower), Ok(c_key)) = (
        state.libs.gdk_keyval_from_name,
        state.libs.gdk_keyval_to_lower,
        CString::new(state.options.hotkey.key.as_str()),
    ) {
        let expected = to_lower(from_name(c_key.as_ptr()));
        let pressed = to_lower(e.keyval);
        let tracked = SHIFT_MASK | CONTROL_MASK | MOD1_MASK | MOD4_MASK;
        if expected != 0 && pressed == expected && (e.state & tracked) == state.options.hotkey.modifiers {
            state.handle_command(RemoteCommand::ToggleMenu);
            return 1;
        }
    }

    state.egui_modifiers = gdk_modifiers_to_egui(e.state);
    if let Some(key) = gdk_keyval_to_egui_key(e.keyval) {
        state.egui_events.push(Event::Key {
            key,
            physical_key: Some(key),
            pressed: true,
            repeat: false,
            modifiers: state.egui_modifiers,
        });
    }
    if !state.egui_modifiers.ctrl && !state.egui_modifiers.alt {
        if let Some(to_uni) = state.libs.gdk_keyval_to_unicode {
            let code = to_uni(e.keyval);
            if let Some(ch) = char::from_u32(code) {
                if !ch.is_control() {
                    state.egui_events.push(Event::Text(ch.to_string()));
                }
            }
        }
    }
    state.queue_menu_redraw();
    1
}

unsafe extern "C" fn on_menu_key_release(_widget: *mut c_void, ev: *mut GdkEventKey, data: *mut c_void) -> c_int {
    let state = &mut *(data as *mut AppState);
    if !ev.is_null() {
        let e = *ev;
        state.egui_modifiers = gdk_modifiers_to_egui(e.state);
        if let Some(key) = gdk_keyval_to_egui_key(e.keyval) {
            state.egui_events.push(Event::Key {
                key,
                physical_key: Some(key),
                pressed: false,
                repeat: false,
                modifiers: state.egui_modifiers,
            });
            state.queue_menu_redraw();
        }
    }
    1
}

unsafe extern "C" fn on_menu_delete_event(_widget: *mut c_void, _ev: *mut c_void, data: *mut c_void) -> c_int {
    let state = &mut *(data as *mut AppState);
    if !state.quitting.load(Ordering::Relaxed) {
        state.set_menu_visible(false);
        return 1;
    }
    0
}

unsafe extern "C" fn on_screen_changed(widget: *mut c_void, _prev: *mut c_void, data: *mut c_void) {
    let state = &*(data as *const AppState);
    apply_rgba_visual(&state.libs, widget);
}

unsafe extern "C" fn on_monitors_changed(_screen: *mut c_void, data: *mut c_void) {
    let state = &mut *(data as *mut AppState);
    if state.quitting.load(Ordering::Relaxed) || !state.fullscreen {
        return;
    }
    if state.resolve_monitor().is_ok() {
        state.apply_monitor_resolution();
        state.apply_click_through(true);
        state.queue_overlay_full_redraw();
    }
}

unsafe extern "C" fn on_overlay_size_allocate(_widget: *mut c_void, _alloc: *mut c_void, data: *mut c_void) {
    let state = &mut *(data as *mut AppState);
    if !state.quitting.load(Ordering::Relaxed) {
        state.need_full_overlay_redraw = true;
        state.apply_click_through(false);
    }
}

unsafe extern "C" fn on_overlay_map_or_state(_widget: *mut c_void, _ev: *mut c_void, data: *mut c_void) -> c_int {
    let state = &mut *(data as *mut AppState);
    if !state.quitting.load(Ordering::Relaxed) {
        state.apply_click_through(false);
        if state.backend == ActiveBackend::X11 {
            let now = Instant::now();
            if state
                .last_x11_raise
                .map_or(true, |t| now.duration_since(t) >= Duration::from_millis(500))
            {
                state.last_x11_raise = Some(now);
                x11_assert_above(&state.libs, state.gdk_display, state.xdisplay, state.xid, &state.atoms);
            }
        }
    }
    0
}

unsafe extern "C" fn on_any_window_destroy(widget: *mut c_void, data: *mut c_void) {
    let state = &mut *(data as *mut AppState);
    state.request_shutdown(widget);
}

unsafe extern "C" fn on_overlay_tick(_widget: *mut c_void, _clock: *mut c_void, data: *mut c_void) -> c_int {
    let state = &mut *(data as *mut AppState);
    if state.quitting.load(Ordering::Relaxed) {
        state.tick_id = 0;
        return 0;
    }
    state.last_tick_at = Some(Instant::now());
    state.poll_data();
    1
}

unsafe extern "C" fn on_poll_timeout(data: *mut c_void) -> c_int {
    let state = &mut *(data as *mut AppState);
    if state.quitting.load(Ordering::Relaxed) {
        state.timeout_id = 0;
        return 0;
    }
    if state.tick_id == 0
        || state
            .last_tick_at
            .map_or(true, |t| t.elapsed() >= Duration::from_millis(120))
    {
        state.poll_data();
    }
    1
}

unsafe extern "C" fn on_save_timeout(data: *mut c_void) -> c_int {
    let state = &mut *(data as *mut AppState);
    state.save_source_id = 0;
    state.flush_save();
    0
}

unsafe extern "C" fn on_control_socket_ready(_fd: c_int, _cond: c_int, data: *mut c_void) -> c_int {
    let state = &mut *(data as *mut AppState);
    if state.quitting.load(Ordering::Relaxed) {
        state.ipc_source_id = 0;
        return 0;
    }
    for _ in 0..16 {
        let Some(cmd) = state.ipc.as_ref().and_then(|s| s.accept_one()) else {
            break;
        };
        if cmd != RemoteCommand::None {
            state.handle_command(cmd);
        }
        if state.quitting.load(Ordering::Relaxed) {
            state.ipc_source_id = 0;
            return 0;
        }
    }
    1
}

unsafe extern "C" fn on_hotkey_toggle_idle(data: *mut c_void) -> c_int {
    let state = &mut *(data as *mut AppState);
    if !state.quitting.load(Ordering::Relaxed) {
        state.handle_command(RemoteCommand::ToggleMenu);
    }
    0
}

unsafe extern "C" fn on_sigint(data: *mut c_void) -> c_int {
    let state = &mut *(data as *mut AppState);
    state.sigint_source_id = 0;
    state.request_shutdown(std::ptr::null_mut());
    0
}

unsafe extern "C" fn on_sigterm(data: *mut c_void) -> c_int {
    let state = &mut *(data as *mut AppState);
    state.sigterm_source_id = 0;
    state.request_shutdown(std::ptr::null_mut());
    0
}

unsafe extern "C" fn on_sigusr1(data: *mut c_void) -> c_int {
    let state = &mut *(data as *mut AppState);
    state.handle_command(RemoteCommand::ToggleMenu);
    1
}

unsafe extern "C" fn on_debug_timeout(data: *mut c_void) -> c_int {
    let state = &mut *(data as *mut AppState);
    if state.quitting.load(Ordering::Relaxed) {
        state.debug_source_id = 0;
        return 0;
    }
    let rss_mb = read_self_rss_mb();
    eprintln!(
        "Sladar overlay [debug/rust]: source={} hz={} draws={} rss={}MB",
        if state.is_direct() { "memory" } else { "web" },
        state.capture_hz,
        state.draw_count,
        rss_mb
    );
    1
}

fn read_self_rss_mb() -> u64 {
    let Ok(statm) = std::fs::read_to_string("/proc/self/statm") else {
        return 0;
    };
    let mut parts = statm.split_whitespace();
    let _total = parts.next();
    let rss_pages: u64 = parts.next().and_then(|s| s.parse().ok()).unwrap_or(0);
    let page_size = unsafe { libc::sysconf(libc::_SC_PAGESIZE) }.max(0) as u64;
    (rss_pages * page_size) / (1024 * 1024)
}

fn main() {
    unsafe {
        libc::signal(libc::SIGPIPE, libc::SIG_IGN);
    }

    let args: Vec<String> = env::args().collect();
    let (options, help) = match parse_arguments(&args) {
        Ok(v) => v,
        Err(err) => {
            eprintln!("{err}\nUse --help for usage.");
            std::process::exit(2);
        }
    };
    if help {
        print!("{}", usage_text());
        return;
    }

    if options.command != RemoteCommand::None {
        if let Err(err) = send_remote_command(&options.socket_path, options.command) {
            eprintln!("Sladar overlay: {err}");
            std::process::exit(1);
        }
        return;
    }

    let settings_path = default_settings_path();
    let mut config = load_overlay_settings(&settings_path).unwrap_or_default();
    if let Some(m) = options.source_override {
        config.source.mode = m;
    }
    if let Some(p) = options.poll_ms_override {
        config.source.poll_ms = p;
    }
    config.sanitize();

    let mut libs = RuntimeLibs::new();
    libs.preload_optional_backends(options.backend);
    if let Some(xinit) = libs.XInitThreads {
        unsafe { xinit() };
    }
    if let Err(err) = libs.load_core() {
        eprintln!("Sladar overlay: {err}");
        std::process::exit(1);
    }

    unsafe {
        match options.backend {
            BackendPreference::Wayland => {
                let s = CString::new("wayland").unwrap();
                (libs.gdk_set_allowed_backends.unwrap())(s.as_ptr());
            }
            BackendPreference::X11 => {
                let s = CString::new("x11").unwrap();
                (libs.gdk_set_allowed_backends.unwrap())(s.as_ptr());
            }
            BackendPreference::AutoDetect => {}
        }

        let prog = CString::new(args.first().map_or("sladar-overlay", String::as_str)).unwrap();
        let mut argv_ptrs = [prog.as_ptr() as *mut c_char, std::ptr::null_mut()];
        let mut argc: c_int = 1;
        let mut argv_ptr = argv_ptrs.as_mut_ptr();
        if (libs.gtk_init_check.unwrap())(&mut argc, &mut argv_ptr) == 0 {
            eprintln!("Sladar overlay: could not open a Wayland or X11 display");
            std::process::exit(1);
        }
    }

    let gdk_display = unsafe { (libs.gdk_display_get_default.unwrap())() };
    let is_wayland = !gdk_display.is_null()
        && libs.gdk_wayland_display_get_type.is_some()
        && unsafe {
            (libs.g_type_check_instance_is_a.unwrap())(gdk_display, (libs.gdk_wayland_display_get_type.unwrap())())
                != 0
        };
    let is_x11 = !is_wayland
        && !gdk_display.is_null()
        && libs.gdk_x11_display_get_type.is_some()
        && unsafe {
            (libs.g_type_check_instance_is_a.unwrap())(gdk_display, (libs.gdk_x11_display_get_type.unwrap())()) != 0
        };

    let backend = if is_wayland {
        if libs.resolve_layer_shell() && unsafe { (libs.gtk_layer_is_supported.unwrap())() != 0 } {
            ActiveBackend::WaylandLayerShell
        } else {
            if libs.layer_shell_handle.is_null() {
                eprintln!(
                    "Sladar overlay: libgtk-layer-shell.so.0 not found; using Wayland toplevel mode\n\
                     For Sway/Hyprland/KDE overlay-layer stacking, install gtk-layer-shell."
                );
            }
            ActiveBackend::WaylandToplevel
        }
    } else if is_x11 {
        libs.resolve_x11();
        ActiveBackend::X11
    } else {
        eprintln!("Sladar overlay: unsupported GDK display backend (Wayland or X11 required)");
        std::process::exit(1);
    };

    let libs = Arc::new(libs);
    let fullscreen = options.geometry.is_none();
    let menu_ui = MenuUiState::new(&config);

    let mut state = Box::new(AppState {
        libs: Arc::clone(&libs),
        options,
        backend,
        fullscreen,
        main_loop_running: false,
        quitting: AtomicBool::new(false),
        gdk_display,
        screen: std::ptr::null_mut(),
        monitor: std::ptr::null_mut(),
        monitor_index: -1,
        monitor_rect: GdkRectangle {
            x: 0,
            y: 0,
            width: 1920,
            height: 1080,
        },
        target_rect: GeometrySpec {
            width: 1920,
            height: 1080,
            x: 0,
            y: 0,
        },
        overlay_window: std::ptr::null_mut(),
        overlay_area: std::ptr::null_mut(),
        cached_font_face: std::ptr::null_mut(),
        map_cache: CachedMapSurface::default(),
        xdisplay: std::ptr::null_mut(),
        xid: 0,
        xshape_available: false,
        atoms: X11Atoms::default(),
        last_x11_raise: None,
        last_shape_w: 0,
        last_shape_h: 0,
        last_shape_applied: false,
        menu_window: std::ptr::null_mut(),
        menu_area: std::ptr::null_mut(),
        egui_ctx: Context::default(),
        egui_events: Vec::new(),
        egui_modifiers: Modifiers::NONE,
        rasterizer: EguiSoftwareRasterizer::new(),
        menu_ui,
        started_at: Instant::now(),
        last_menu_toggle: None,
        settings_path,
        config,
        config_dirty: false,
        selected_player_id: None,
        web_runner: WebSseRunner::new(),
        direct_runner: DirectSourceRunner::new(),
        snapshot: RadarSnapshot::default(),
        status_note: String::new(),
        map_report: String::new(),
        map_keys: Vec::new(),
        capture_hz: 0,
        web_connected: false,
        web_attempted: false,
        last_web_version: 0,
        last_direct_version: 0,
        prev_boxes: Vec::with_capacity(64),
        curr_boxes: Vec::with_capacity(64),
        text_scratch: Vec::with_capacity(256),
        last_drawn_selected: None,
        last_drawn_source: SourceMode::Waiting,
        need_full_overlay_redraw: true,
        last_minimap_draw: Instant::now(),
        last_tick_at: None,
        last_menu_repaint: Instant::now(),
        last_menu_sig: (SourceMode::Waiting, 0, 0, false),
        ipc: None,
        x11_hotkeys: X11HotkeyListener::new(),
        hyprland_hotkeys: HyprlandHotkeyRegistrar::new(),
        tick_id: 0,
        timeout_id: 0,
        save_source_id: 0,
        ipc_source_id: 0,
        sigint_source_id: 0,
        sigterm_source_id: 0,
        sigusr1_source_id: 0,
        debug_source_id: 0,
        draw_count: 0,
    });

    let state_ptr: *mut c_void = (&mut *state as *mut AppState).cast();

    // -------------------------------------------------------------------------
    // Window 1: Full-monitor transparent click-through overlay
    // -------------------------------------------------------------------------
    unsafe {
        let overlay_win = (libs.gtk_window_new.unwrap())(GTK_WINDOW_TOPLEVEL);
        state.overlay_window = overlay_win;
        let title = CString::new("Sladar overlay").unwrap();
        (libs.gtk_window_set_title.unwrap())(overlay_win, title.as_ptr());
        (libs.gtk_window_set_decorated.unwrap())(overlay_win, 0);
        (libs.gtk_window_set_resizable.unwrap())(overlay_win, 1);
        (libs.gtk_widget_set_app_paintable.unwrap())(overlay_win, 1);

        state.screen = (libs.gtk_widget_get_screen.unwrap())(overlay_win);
        apply_rgba_visual(&libs, overlay_win);
        if !state.screen.is_null() && (libs.gdk_screen_is_composited.unwrap())(state.screen) == 0 {
            eprintln!("Sladar overlay: no compositor detected; transparent regions will render opaque");
        }

        if let Err(err) = state.resolve_monitor() {
            eprintln!("Sladar overlay: {err}");
            (libs.gtk_widget_destroy.unwrap())(overlay_win);
            std::process::exit(1);
        }

        if state.backend == ActiveBackend::WaylandLayerShell {
            (libs.gtk_layer_init_for_window.unwrap())(overlay_win);
            (libs.gtk_layer_set_layer.unwrap())(overlay_win, LAYER_SHELL_LAYER_OVERLAY);
            if let Some(set_ns) = libs.gtk_layer_set_namespace {
                let ns = CString::new("sladar-overlay").unwrap();
                set_ns(overlay_win, ns.as_ptr());
            }
            apply_wayland_layer_geometry(&libs, overlay_win, state.monitor, state.fullscreen, state.target_rect);
            if let Some(set_kb) = libs.gtk_layer_set_keyboard_mode {
                set_kb(overlay_win, LAYER_SHELL_KEYBOARD_NONE);
            } else if let Some(set_ki) = libs.gtk_layer_set_keyboard_interactivity {
                set_ki(overlay_win, 0);
            }
        } else {
            (libs.gtk_window_set_keep_above.unwrap())(overlay_win, 1);
            (libs.gtk_window_stick.unwrap())(overlay_win);
            (libs.gtk_window_set_skip_taskbar_hint.unwrap())(overlay_win, 1);
            (libs.gtk_window_set_skip_pager_hint.unwrap())(overlay_win, 1);
            (libs.gtk_window_set_accept_focus.unwrap())(overlay_win, 0);
            (libs.gtk_window_set_focus_on_map.unwrap())(overlay_win, 0);
            state.apply_monitor_resolution();
        }

        if let Some(create_font) = libs.cairo_toy_font_face_create {
            let fam = CString::new("sans-serif").unwrap();
            state.cached_font_face = create_font(fam.as_ptr(), CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
        }

        libs.connect_signal(overlay_win, "screen-changed", std::mem::transmute::<*const (), _>(on_screen_changed as *const ()), state_ptr);
        libs.connect_signal(overlay_win, "draw", std::mem::transmute::<*const (), _>(on_overlay_win_draw as *const ()), state_ptr);
        libs.connect_signal(overlay_win, "size-allocate", std::mem::transmute::<*const (), _>(on_overlay_size_allocate as *const ()), state_ptr);
        libs.connect_signal(overlay_win, "map-event", std::mem::transmute::<*const (), _>(on_overlay_map_or_state as *const ()), state_ptr);
        libs.connect_signal(overlay_win, "window-state-event", std::mem::transmute::<*const (), _>(on_overlay_map_or_state as *const ()), state_ptr);
        libs.connect_signal(overlay_win, "destroy", std::mem::transmute::<*const (), _>(on_any_window_destroy as *const ()), state_ptr);
        if !state.screen.is_null() {
            libs.connect_signal(state.screen, "monitors-changed", std::mem::transmute::<*const (), _>(on_monitors_changed as *const ()), state_ptr);
            libs.connect_signal(state.screen, "size-changed", std::mem::transmute::<*const (), _>(on_monitors_changed as *const ()), state_ptr);
        }

        let overlay_area = (libs.gtk_drawing_area_new.unwrap())();
        state.overlay_area = overlay_area;
        (libs.gtk_widget_set_app_paintable.unwrap())(overlay_area, 1);
        libs.connect_signal(overlay_area, "draw", std::mem::transmute::<*const (), _>(on_overlay_area_draw as *const ()), state_ptr);
        (libs.gtk_container_add.unwrap())(overlay_win, overlay_area);

        (libs.gtk_widget_realize.unwrap())(overlay_win);

        if state.backend == ActiveBackend::X11 {
            let gdk_win = (libs.gtk_widget_get_window.unwrap())(overlay_win);
            if !gdk_win.is_null() {
                if let (Some(wt), Some(xid_fn)) = (libs.gdk_x11_window_get_type, libs.gdk_x11_window_get_xid) {
                    if (libs.g_type_check_instance_is_a.unwrap())(gdk_win, wt()) != 0 {
                        state.xid = xid_fn(gdk_win);
                    }
                }
            }
            if let Some(get_xdpy) = libs.gdk_x11_display_get_xdisplay {
                state.xdisplay = get_xdpy(state.gdk_display);
            }
            if !state.xdisplay.is_null() {
                if let Some(qshape) = libs.XShapeQueryExtension {
                    let mut ev = 0;
                    let mut err = 0;
                    let mut avail = false;
                    x11_trap_call(&libs, state.gdk_display, || {
                        avail = qshape(state.xdisplay, &mut ev, &mut err) != 0;
                    });
                    state.xshape_available = avail;
                }
            }
            state.atoms = x11_init_atoms(&libs, state.gdk_display, state.xdisplay);
            x11_set_premap_wm_state(&libs, state.gdk_display, state.xdisplay, state.xid, &state.atoms, state.fullscreen);
        }

        state.apply_click_through(true);
        (libs.gtk_widget_show_all.unwrap())(overlay_win);
        state.apply_click_through(true);
        if state.backend == ActiveBackend::X11 {
            state.last_x11_raise = Some(Instant::now());
            x11_assert_above(&libs, state.gdk_display, state.xdisplay, state.xid, &state.atoms);
        }

        // ---------------------------------------------------------------------
        // Window 2: Native Rust Dear ImGui Menu (hidden until Insert is pressed)
        // ---------------------------------------------------------------------
        let menu_win = (libs.gtk_window_new.unwrap())(GTK_WINDOW_TOPLEVEL);
        state.menu_window = menu_win;
        let menu_title = CString::new("Sladar Overlay — ImGui Menu").unwrap();
        (libs.gtk_window_set_title.unwrap())(menu_win, menu_title.as_ptr());
        (libs.gtk_window_set_decorated.unwrap())(menu_win, 1);
        (libs.gtk_window_set_resizable.unwrap())(menu_win, 1);
        (libs.gtk_window_set_default_size.unwrap())(menu_win, DEFAULT_MENU_WIDTH, DEFAULT_MENU_HEIGHT);
        (libs.gtk_window_resize.unwrap())(menu_win, DEFAULT_MENU_WIDTH, DEFAULT_MENU_HEIGHT);
        (libs.gtk_window_set_keep_above.unwrap())(menu_win, 1);

        let menu_area = (libs.gtk_drawing_area_new.unwrap())();
        state.menu_area = menu_area;
        if let Some(can_focus) = libs.gtk_widget_set_can_focus {
            can_focus(menu_area, 1);
        }
        let mask = GDK_POINTER_MOTION_MASK
            | GDK_BUTTON_PRESS_MASK
            | GDK_BUTTON_RELEASE_MASK
            | GDK_KEY_PRESS_MASK
            | GDK_KEY_RELEASE_MASK
            | GDK_LEAVE_NOTIFY_MASK
            | GDK_FOCUS_CHANGE_MASK
            | GDK_SCROLL_MASK
            | GDK_SMOOTH_SCROLL_MASK;
        (libs.gtk_widget_add_events.unwrap())(menu_area, mask);
        (libs.gtk_widget_add_events.unwrap())(menu_win, GDK_KEY_PRESS_MASK | GDK_KEY_RELEASE_MASK);

        libs.connect_signal(menu_win, "delete-event", std::mem::transmute::<*const (), _>(on_menu_delete_event as *const ()), state_ptr);
        libs.connect_signal(menu_win, "key-press-event", std::mem::transmute::<*const (), _>(on_menu_key_press as *const ()), state_ptr);
        libs.connect_signal(menu_win, "key-release-event", std::mem::transmute::<*const (), _>(on_menu_key_release as *const ()), state_ptr);
        libs.connect_signal(menu_win, "destroy", std::mem::transmute::<*const (), _>(on_any_window_destroy as *const ()), state_ptr);

        libs.connect_signal(menu_area, "draw", std::mem::transmute::<*const (), _>(on_menu_area_draw as *const ()), state_ptr);
        libs.connect_signal(menu_area, "motion-notify-event", std::mem::transmute::<*const (), _>(on_menu_motion as *const ()), state_ptr);
        libs.connect_signal(menu_area, "button-press-event", std::mem::transmute::<*const (), _>(on_menu_button as *const ()), state_ptr);
        libs.connect_signal(menu_area, "button-release-event", std::mem::transmute::<*const (), _>(on_menu_button as *const ()), state_ptr);
        libs.connect_signal(menu_area, "scroll-event", std::mem::transmute::<*const (), _>(on_menu_scroll as *const ()), state_ptr);
        libs.connect_signal(menu_area, "leave-notify-event", std::mem::transmute::<*const (), _>(on_menu_leave as *const ()), state_ptr);
        libs.connect_signal(menu_area, "key-press-event", std::mem::transmute::<*const (), _>(on_menu_key_press as *const ()), state_ptr);
        libs.connect_signal(menu_area, "key-release-event", std::mem::transmute::<*const (), _>(on_menu_key_release as *const ()), state_ptr);

        (libs.gtk_container_add.unwrap())(menu_win, menu_area);
        if !state.options.start_menu_hidden {
            state.set_menu_visible(true);
        }

        // Start native frame-clock pump + fallback timer
        if let Some(add_tick) = libs.gtk_widget_add_tick_callback {
            state.tick_id = add_tick(overlay_win, on_overlay_tick, state_ptr, None);
        }
        state.timeout_id = (libs.g_timeout_add.unwrap())(if state.tick_id != 0 { 80 } else { 8 }, on_poll_timeout, state_ptr);

        // Start data source
        state.sync_sources();

        // Start Unix control socket
        match ControlServer::start(&state.options.socket_path) {
            Ok(srv) => {
                if let Some(fd) = srv.raw_fd() {
                    state.ipc_source_id =
                        (libs.g_unix_fd_add.unwrap())(fd, GLIB_IO_IN, on_control_socket_ready, state_ptr);
                }
                state.ipc = Some(srv);
            }
            Err(err) => eprintln!("Sladar overlay: {err}"),
        }

        // Start global Insert hotkey (Hyprland IPC on Hyprland, XGrabKey on X11/XWayland)
        if state.backend == ActiveBackend::X11 {
            if let Err(err) = state
                .x11_hotkeys
                .start(&libs, &state.options.hotkey, on_hotkey_toggle_idle, state_ptr as usize)
            {
                eprintln!("Sladar overlay: {err}");
            }
        } else {
            let mut global_hotkey_active = false;
            if state
                .hyprland_hotkeys
                .start(&state.options.hotkey, &state.options.socket_path, None, None)
            {
                global_hotkey_active = true;
            } else if env::var_os("DISPLAY").is_some() {
                // Best-effort XWayland grab fallback
                let mut x11_libs = RuntimeLibs::new();
                if x11_libs.load_core().is_ok() && x11_libs.resolve_x11() {
                    let x11_arc = Arc::new(x11_libs);
                    if state
                        .x11_hotkeys
                        .start(&x11_arc, &state.options.hotkey, on_hotkey_toggle_idle, state_ptr as usize)
                        .is_ok()
                    {
                        global_hotkey_active = true;
                    }
                }
            }
            if !global_hotkey_active {
                eprintln!(
                    "Sladar overlay: bind {} in your Wayland compositor to 'sladar-overlay --toggle' to toggle the menu globally",
                    state.options.hotkey.label
                );
            }
        }

        state.sigint_source_id = (libs.g_unix_signal_add.unwrap())(libc::SIGINT, on_sigint, state_ptr);
        state.sigterm_source_id = (libs.g_unix_signal_add.unwrap())(libc::SIGTERM, on_sigterm, state_ptr);
        state.sigusr1_source_id = (libs.g_unix_signal_add.unwrap())(libc::SIGUSR1, on_sigusr1, state_ptr);
        if state.options.debug_telemetry {
            state.debug_source_id = (libs.g_timeout_add.unwrap())(6000, on_debug_timeout, state_ptr);
        }

        eprintln!(
            "Sladar overlay [Rust, {}, source: {}] {}x{} click-through overlay (press {} for menu, {})",
            state.backend.label(),
            if state.is_direct() { "direct-memory" } else { "web" },
            state.target_rect.width,
            state.target_rect.height,
            state.options.hotkey.label,
            state.options.url
        );
        eprintln!(
            "Sladar overlay: overlay-only settings stored at {}",
            state.settings_path.display()
        );

        state.main_loop_running = true;
        (libs.gtk_main.unwrap())();
        state.main_loop_running = false;

        // Clean shutdown
        state.quitting.store(true, Ordering::SeqCst);
        state.direct_runner.stop();
        state.web_runner.stop();
        state.x11_hotkeys.stop();
        state.hyprland_hotkeys.stop();
        AppState::cancel_source(&libs, &mut state.timeout_id);
        AppState::cancel_source(&libs, &mut state.save_source_id);
        AppState::cancel_source(&libs, &mut state.debug_source_id);
        state.flush_save();
        AppState::cancel_source(&libs, &mut state.ipc_source_id);
        AppState::cancel_source(&libs, &mut state.sigint_source_id);
        AppState::cancel_source(&libs, &mut state.sigterm_source_id);
        AppState::cancel_source(&libs, &mut state.sigusr1_source_id);
        if let Some(mut ipc) = state.ipc.take() {
            ipc.stop();
        }
        state.map_cache.clear(&libs);
        if !state.cached_font_face.is_null() {
            if let Some(destroy_ff) = libs.cairo_font_face_destroy {
                destroy_ff(state.cached_font_face);
            }
            state.cached_font_face = std::ptr::null_mut();
        }
    }
}
