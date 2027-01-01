#![allow(dead_code, non_camel_case_types, non_snake_case)]

use crate::options::BackendPreference;
use std::ffi::{c_char, c_double, c_int, c_long, c_short, c_uchar, c_uint, c_ulong, c_ushort, c_void, CString};
use std::mem;

pub type GType = usize;
pub type GCallback = unsafe extern "C" fn();
pub type GSourceFunc = unsafe extern "C" fn(*mut c_void) -> c_int;
pub type GUnixFDSourceFunc = unsafe extern "C" fn(c_int, c_int, *mut c_void) -> c_int;
pub type GtkTickCallback = unsafe extern "C" fn(*mut c_void, *mut c_void, *mut c_void) -> c_int;

pub type Display = c_void;
pub type Window = c_ulong;
pub type Pixmap = c_ulong;
pub type Atom = c_ulong;
pub type KeySym = c_ulong;
pub type KeyCode = c_uchar;
pub type XErrorHandler = unsafe extern "C" fn(*mut Display, *mut XErrorEvent) -> c_int;

pub const GTK_WINDOW_TOPLEVEL: c_int = 0;
pub const GLIB_IO_IN: c_int = 1;

pub const CAIRO_FORMAT_ARGB32: c_int = 0;
pub const CAIRO_OPERATOR_CLEAR: c_int = 0;
pub const CAIRO_OPERATOR_OVER: c_int = 2;
pub const CAIRO_LINE_JOIN_MITER: c_int = 0;
pub const CAIRO_FONT_SLANT_NORMAL: c_int = 0;
pub const CAIRO_FONT_WEIGHT_NORMAL: c_int = 0;
pub const CAIRO_FONT_WEIGHT_BOLD: c_int = 1;

pub const LAYER_SHELL_LAYER_OVERLAY: c_int = 3;
pub const LAYER_SHELL_EDGE_LEFT: c_int = 0;
pub const LAYER_SHELL_EDGE_RIGHT: c_int = 1;
pub const LAYER_SHELL_EDGE_TOP: c_int = 2;
pub const LAYER_SHELL_EDGE_BOTTOM: c_int = 3;
pub const LAYER_SHELL_KEYBOARD_NONE: c_int = 0;

// GDK event masks (<gdk/gdktypes.h>)
pub const GDK_POINTER_MOTION_MASK: c_int = 1 << 2;
pub const GDK_BUTTON_PRESS_MASK: c_int = 1 << 8;
pub const GDK_BUTTON_RELEASE_MASK: c_int = 1 << 9;
pub const GDK_KEY_PRESS_MASK: c_int = 1 << 10;
pub const GDK_KEY_RELEASE_MASK: c_int = 1 << 11;
pub const GDK_ENTER_NOTIFY_MASK: c_int = 1 << 12;
pub const GDK_LEAVE_NOTIFY_MASK: c_int = 1 << 13;
pub const GDK_FOCUS_CHANGE_MASK: c_int = 1 << 14;
pub const GDK_SCROLL_MASK: c_int = 1 << 21;
pub const GDK_SMOOTH_SCROLL_MASK: c_int = 1 << 23;

pub const GDK_SCROLL_UP: c_int = 0;
pub const GDK_SCROLL_DOWN: c_int = 1;
pub const GDK_SCROLL_LEFT: c_int = 2;
pub const GDK_SCROLL_RIGHT: c_int = 3;
pub const GDK_SCROLL_SMOOTH: c_int = 4;

// X11 constants
pub const X11_PROP_MODE_REPLACE: c_int = 0;
pub const X11_XA_ATOM: Atom = 4;
pub const X11_SHAPE_INPUT: c_int = 2;
pub const X11_SHAPE_SET: c_int = 0;
pub const X11_SHAPE_UNSORTED: c_int = 0;
pub const X11_KEY_PRESS: c_int = 2;
pub const X11_CLIENT_MESSAGE: c_int = 33;
pub const X11_GRAB_MODE_ASYNC: c_int = 1;
pub const X11_SUBSTRUCTURE_NOTIFY_MASK: c_long = 1 << 19;
pub const X11_SUBSTRUCTURE_REDIRECT_MASK: c_long = 1 << 20;
pub const X11_NET_WM_STATE_ADD: c_long = 1;

#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct GdkRectangle {
    pub x: c_int,
    pub y: c_int,
    pub width: c_int,
    pub height: c_int,
}

#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct CairoTextExtents {
    pub x_bearing: c_double,
    pub y_bearing: c_double,
    pub width: c_double,
    pub height: c_double,
    pub x_advance: c_double,
    pub y_advance: c_double,
}

#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct RsvgRectangle {
    pub x: c_double,
    pub y: c_double,
    pub width: c_double,
    pub height: c_double,
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct GdkEventKey {
    pub event_type: c_int,
    pub window: *mut c_void,
    pub send_event: i8,
    pub time: u32,
    pub state: c_uint,
    pub keyval: c_uint,
    pub length: c_int,
    pub string: *mut c_char,
    pub hardware_keycode: u16,
    pub group: u8,
    pub is_modifier: c_uint,
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct GdkEventButton {
    pub event_type: c_int,
    pub window: *mut c_void,
    pub send_event: i8,
    pub time: u32,
    pub x: c_double,
    pub y: c_double,
    pub axes: *mut c_double,
    pub state: c_uint,
    pub button: c_uint,
    pub device: *mut c_void,
    pub x_root: c_double,
    pub y_root: c_double,
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct GdkEventMotion {
    pub event_type: c_int,
    pub window: *mut c_void,
    pub send_event: i8,
    pub time: u32,
    pub x: c_double,
    pub y: c_double,
    pub axes: *mut c_double,
    pub state: c_uint,
    pub is_hint: i16,
    pub device: *mut c_void,
    pub x_root: c_double,
    pub y_root: c_double,
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct GdkEventScroll {
    pub event_type: c_int,
    pub window: *mut c_void,
    pub send_event: i8,
    pub time: u32,
    pub x: c_double,
    pub y: c_double,
    pub state: c_uint,
    pub direction: c_int,
    pub device: *mut c_void,
    pub x_root: c_double,
    pub y_root: c_double,
    pub delta_x: c_double,
    pub delta_y: c_double,
    pub is_stop: c_uint,
}

#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct XRectangle {
    pub x: c_short,
    pub y: c_short,
    pub width: c_ushort,
    pub height: c_ushort,
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct XErrorEvent {
    pub event_type: c_int,
    pub display: *mut Display,
    pub resourceid: c_ulong,
    pub serial: c_ulong,
    pub error_code: c_uchar,
    pub request_code: c_uchar,
    pub minor_code: c_uchar,
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct XKeyEventStub {
    pub event_type: c_int,
    pub serial: c_ulong,
    pub send_event: c_int,
    pub display: *mut Display,
    pub window: Window,
    pub root: Window,
    pub subwindow: Window,
    pub time: c_ulong,
    pub x: c_int,
    pub y: c_int,
    pub x_root: c_int,
    pub y_root: c_int,
    pub state: c_uint,
    pub keycode: c_uint,
    pub same_screen: c_int,
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct XClientMessageStub {
    pub event_type: c_int,
    pub serial: c_ulong,
    pub send_event: c_int,
    pub display: *mut Display,
    pub window: Window,
    pub message_type: Atom,
    pub format: c_int,
    pub data_l: [c_long; 5],
}

#[repr(C)]
#[derive(Clone, Copy)]
pub union XEventBuffer {
    pub event_type: c_int,
    pub xkey: XKeyEventStub,
    pub xclient: XClientMessageStub,
    pub pad: [c_long; 24],
}

impl Default for XEventBuffer {
    fn default() -> Self {
        Self { pad: [0; 24] }
    }
}

pub struct RuntimeLibs {
    pub layer_shell_handle: *mut c_void,
    pub glib_handle: *mut c_void,
    pub gobject_handle: *mut c_void,
    pub cairo_handle: *mut c_void,
    pub gdk_handle: *mut c_void,
    pub gtk_handle: *mut c_void,
    pub x11_handle: *mut c_void,
    pub xext_handle: *mut c_void,
    pub rsvg_handle: *mut c_void,

    // GLib
    pub g_idle_add: Option<unsafe extern "C" fn(GSourceFunc, *mut c_void) -> c_uint>,
    pub g_timeout_add: Option<unsafe extern "C" fn(c_uint, GSourceFunc, *mut c_void) -> c_uint>,
    pub g_source_remove: Option<unsafe extern "C" fn(c_uint) -> c_int>,
    pub g_unix_signal_add: Option<unsafe extern "C" fn(c_int, GSourceFunc, *mut c_void) -> c_uint>,
    pub g_unix_fd_add: Option<unsafe extern "C" fn(c_int, c_int, GUnixFDSourceFunc, *mut c_void) -> c_uint>,
    pub g_error_free: Option<unsafe extern "C" fn(*mut c_void)>,

    // GObject
    pub g_signal_connect_data: Option<
        unsafe extern "C" fn(
            *mut c_void,
            *const c_char,
            GCallback,
            *mut c_void,
            Option<unsafe extern "C" fn(*mut c_void, *mut c_void)>,
            c_int,
        ) -> c_ulong,
    >,
    pub g_type_check_instance_is_a: Option<unsafe extern "C" fn(*mut c_void, GType) -> c_int>,
    pub g_object_unref: Option<unsafe extern "C" fn(*mut c_void)>,

    // Cairo
    pub cairo_save: Option<unsafe extern "C" fn(*mut c_void)>,
    pub cairo_restore: Option<unsafe extern "C" fn(*mut c_void)>,
    pub cairo_set_source_rgba: Option<unsafe extern "C" fn(*mut c_void, c_double, c_double, c_double, c_double)>,
    pub cairo_set_source_surface: Option<unsafe extern "C" fn(*mut c_void, *mut c_void, c_double, c_double)>,
    pub cairo_set_operator: Option<unsafe extern "C" fn(*mut c_void, c_int)>,
    pub cairo_paint: Option<unsafe extern "C" fn(*mut c_void)>,
    pub cairo_paint_with_alpha: Option<unsafe extern "C" fn(*mut c_void, c_double)>,
    pub cairo_new_path: Option<unsafe extern "C" fn(*mut c_void)>,
    pub cairo_clip: Option<unsafe extern "C" fn(*mut c_void)>,
    pub cairo_clip_extents: Option<
        unsafe extern "C" fn(*mut c_void, *mut c_double, *mut c_double, *mut c_double, *mut c_double),
    >,
    pub cairo_translate: Option<unsafe extern "C" fn(*mut c_void, c_double, c_double)>,
    pub cairo_rotate: Option<unsafe extern "C" fn(*mut c_void, c_double)>,
    pub cairo_scale: Option<unsafe extern "C" fn(*mut c_void, c_double, c_double)>,
    pub cairo_set_line_width: Option<unsafe extern "C" fn(*mut c_void, c_double)>,
    pub cairo_set_line_join: Option<unsafe extern "C" fn(*mut c_void, c_int)>,
    pub cairo_set_dash: Option<unsafe extern "C" fn(*mut c_void, *const c_double, c_int, c_double)>,
    pub cairo_rectangle: Option<unsafe extern "C" fn(*mut c_void, c_double, c_double, c_double, c_double)>,
    pub cairo_arc: Option<unsafe extern "C" fn(*mut c_void, c_double, c_double, c_double, c_double, c_double)>,
    pub cairo_move_to: Option<unsafe extern "C" fn(*mut c_void, c_double, c_double)>,
    pub cairo_line_to: Option<unsafe extern "C" fn(*mut c_void, c_double, c_double)>,
    pub cairo_close_path: Option<unsafe extern "C" fn(*mut c_void)>,
    pub cairo_stroke: Option<unsafe extern "C" fn(*mut c_void)>,
    pub cairo_fill: Option<unsafe extern "C" fn(*mut c_void)>,
    pub cairo_select_font_face: Option<unsafe extern "C" fn(*mut c_void, *const c_char, c_int, c_int)>,
    pub cairo_toy_font_face_create: Option<unsafe extern "C" fn(*const c_char, c_int, c_int) -> *mut c_void>,
    pub cairo_set_font_face: Option<unsafe extern "C" fn(*mut c_void, *mut c_void)>,
    pub cairo_font_face_destroy: Option<unsafe extern "C" fn(*mut c_void)>,
    pub cairo_set_font_size: Option<unsafe extern "C" fn(*mut c_void, c_double)>,
    pub cairo_text_extents: Option<unsafe extern "C" fn(*mut c_void, *const c_char, *mut CairoTextExtents)>,
    pub cairo_show_text: Option<unsafe extern "C" fn(*mut c_void, *const c_char)>,
    pub cairo_region_create: Option<unsafe extern "C" fn() -> *mut c_void>,
    pub cairo_region_destroy: Option<unsafe extern "C" fn(*mut c_void)>,
    pub cairo_image_surface_create: Option<unsafe extern "C" fn(c_int, c_int, c_int) -> *mut c_void>,
    pub cairo_image_surface_create_for_data:
        Option<unsafe extern "C" fn(*mut u8, c_int, c_int, c_int, c_int) -> *mut c_void>,
    pub cairo_create: Option<unsafe extern "C" fn(*mut c_void) -> *mut c_void>,
    pub cairo_destroy: Option<unsafe extern "C" fn(*mut c_void)>,
    pub cairo_surface_destroy: Option<unsafe extern "C" fn(*mut c_void)>,
    pub cairo_surface_flush: Option<unsafe extern "C" fn(*mut c_void)>,
    pub cairo_surface_mark_dirty: Option<unsafe extern "C" fn(*mut c_void)>,

    // GDK3
    pub gdk_set_allowed_backends: Option<unsafe extern "C" fn(*const c_char)>,
    pub gdk_display_get_default: Option<unsafe extern "C" fn() -> *mut c_void>,
    pub gdk_display_get_n_monitors: Option<unsafe extern "C" fn(*mut c_void) -> c_int>,
    pub gdk_display_get_primary_monitor: Option<unsafe extern "C" fn(*mut c_void) -> *mut c_void>,
    pub gdk_display_get_monitor: Option<unsafe extern "C" fn(*mut c_void, c_int) -> *mut c_void>,
    pub gdk_monitor_get_geometry: Option<unsafe extern "C" fn(*mut c_void, *mut GdkRectangle)>,
    pub gdk_screen_is_composited: Option<unsafe extern "C" fn(*mut c_void) -> c_int>,
    pub gdk_screen_get_width: Option<unsafe extern "C" fn(*mut c_void) -> c_int>,
    pub gdk_screen_get_height: Option<unsafe extern "C" fn(*mut c_void) -> c_int>,
    pub gdk_screen_get_rgba_visual: Option<unsafe extern "C" fn(*mut c_void) -> *mut c_void>,
    pub gdk_window_input_shape_combine_region: Option<unsafe extern "C" fn(*mut c_void, *const c_void, c_int, c_int)>,
    pub gdk_keyval_from_name: Option<unsafe extern "C" fn(*const c_char) -> c_uint>,
    pub gdk_keyval_to_lower: Option<unsafe extern "C" fn(c_uint) -> c_uint>,
    pub gdk_keyval_to_unicode: Option<unsafe extern "C" fn(c_uint) -> u32>,
    pub gdk_wayland_display_get_type: Option<unsafe extern "C" fn() -> GType>,
    pub gdk_x11_display_get_type: Option<unsafe extern "C" fn() -> GType>,
    pub gdk_x11_display_get_xdisplay: Option<unsafe extern "C" fn(*mut c_void) -> *mut Display>,
    pub gdk_x11_display_error_trap_push: Option<unsafe extern "C" fn(*mut c_void)>,
    pub gdk_x11_display_error_trap_pop_ignored: Option<unsafe extern "C" fn(*mut c_void)>,
    pub gdk_x11_window_get_type: Option<unsafe extern "C" fn() -> GType>,
    pub gdk_x11_window_get_xid: Option<unsafe extern "C" fn(*mut c_void) -> Window>,

    // GTK3
    pub gtk_init_check: Option<unsafe extern "C" fn(*mut c_int, *mut *mut *mut c_char) -> c_int>,
    pub gtk_container_add: Option<unsafe extern "C" fn(*mut c_void, *mut c_void)>,
    pub gtk_window_new: Option<unsafe extern "C" fn(c_int) -> *mut c_void>,
    pub gtk_drawing_area_new: Option<unsafe extern "C" fn() -> *mut c_void>,
    pub gtk_window_set_title: Option<unsafe extern "C" fn(*mut c_void, *const c_char)>,
    pub gtk_window_set_decorated: Option<unsafe extern "C" fn(*mut c_void, c_int)>,
    pub gtk_window_set_resizable: Option<unsafe extern "C" fn(*mut c_void, c_int)>,
    pub gtk_window_set_default_size: Option<unsafe extern "C" fn(*mut c_void, c_int, c_int)>,
    pub gtk_window_resize: Option<unsafe extern "C" fn(*mut c_void, c_int, c_int)>,
    pub gtk_window_move: Option<unsafe extern "C" fn(*mut c_void, c_int, c_int)>,
    pub gtk_window_set_keep_above: Option<unsafe extern "C" fn(*mut c_void, c_int)>,
    pub gtk_window_stick: Option<unsafe extern "C" fn(*mut c_void)>,
    pub gtk_window_set_skip_taskbar_hint: Option<unsafe extern "C" fn(*mut c_void, c_int)>,
    pub gtk_window_set_skip_pager_hint: Option<unsafe extern "C" fn(*mut c_void, c_int)>,
    pub gtk_window_set_accept_focus: Option<unsafe extern "C" fn(*mut c_void, c_int)>,
    pub gtk_window_set_focus_on_map: Option<unsafe extern "C" fn(*mut c_void, c_int)>,
    pub gtk_window_fullscreen: Option<unsafe extern "C" fn(*mut c_void)>,
    pub gtk_window_fullscreen_on_monitor: Option<unsafe extern "C" fn(*mut c_void, *mut c_void, c_int)>,
    pub gtk_window_present: Option<unsafe extern "C" fn(*mut c_void)>,
    pub gtk_widget_set_app_paintable: Option<unsafe extern "C" fn(*mut c_void, c_int)>,
    pub gtk_widget_set_can_focus: Option<unsafe extern "C" fn(*mut c_void, c_int)>,
    pub gtk_widget_grab_focus: Option<unsafe extern "C" fn(*mut c_void)>,
    pub gtk_widget_get_screen: Option<unsafe extern "C" fn(*mut c_void) -> *mut c_void>,
    pub gtk_widget_set_visual: Option<unsafe extern "C" fn(*mut c_void, *mut c_void)>,
    pub gtk_widget_realize: Option<unsafe extern "C" fn(*mut c_void)>,
    pub gtk_widget_get_window: Option<unsafe extern "C" fn(*mut c_void) -> *mut c_void>,
    pub gtk_widget_show_all: Option<unsafe extern "C" fn(*mut c_void)>,
    pub gtk_widget_hide: Option<unsafe extern "C" fn(*mut c_void)>,
    pub gtk_widget_get_visible: Option<unsafe extern "C" fn(*mut c_void) -> c_int>,
    pub gtk_widget_get_allocated_width: Option<unsafe extern "C" fn(*mut c_void) -> c_int>,
    pub gtk_widget_get_allocated_height: Option<unsafe extern "C" fn(*mut c_void) -> c_int>,
    pub gtk_widget_get_scale_factor: Option<unsafe extern "C" fn(*mut c_void) -> c_int>,
    pub gtk_widget_destroy: Option<unsafe extern "C" fn(*mut c_void)>,
    pub gtk_widget_set_size_request: Option<unsafe extern "C" fn(*mut c_void, c_int, c_int)>,
    pub gtk_widget_add_events: Option<unsafe extern "C" fn(*mut c_void, c_int)>,
    pub gtk_widget_queue_draw: Option<unsafe extern "C" fn(*mut c_void)>,
    pub gtk_widget_queue_draw_area: Option<unsafe extern "C" fn(*mut c_void, c_int, c_int, c_int, c_int)>,
    pub gtk_widget_add_tick_callback: Option<
        unsafe extern "C" fn(
            *mut c_void,
            GtkTickCallback,
            *mut c_void,
            Option<unsafe extern "C" fn(*mut c_void)>,
        ) -> c_uint,
    >,
    pub gtk_widget_remove_tick_callback: Option<unsafe extern "C" fn(*mut c_void, c_uint)>,
    pub gtk_widget_input_shape_combine_region: Option<unsafe extern "C" fn(*mut c_void, *const c_void)>,
    pub gtk_main: Option<unsafe extern "C" fn()>,
    pub gtk_main_quit: Option<unsafe extern "C" fn()>,

    // Optional Wayland Layer-Shell
    pub gtk_layer_is_supported: Option<unsafe extern "C" fn() -> c_int>,
    pub gtk_layer_init_for_window: Option<unsafe extern "C" fn(*mut c_void)>,
    pub gtk_layer_set_layer: Option<unsafe extern "C" fn(*mut c_void, c_int)>,
    pub gtk_layer_set_namespace: Option<unsafe extern "C" fn(*mut c_void, *const c_char)>,
    pub gtk_layer_set_monitor: Option<unsafe extern "C" fn(*mut c_void, *mut c_void)>,
    pub gtk_layer_set_anchor: Option<unsafe extern "C" fn(*mut c_void, c_int, c_int)>,
    pub gtk_layer_set_margin: Option<unsafe extern "C" fn(*mut c_void, c_int, c_int)>,
    pub gtk_layer_set_exclusive_zone: Option<unsafe extern "C" fn(*mut c_void, c_int)>,
    pub gtk_layer_set_keyboard_mode: Option<unsafe extern "C" fn(*mut c_void, c_int)>,
    pub gtk_layer_set_keyboard_interactivity: Option<unsafe extern "C" fn(*mut c_void, c_int)>,

    // Optional X11 / XShape
    pub XInitThreads: Option<unsafe extern "C" fn() -> c_int>,
    pub XOpenDisplay: Option<unsafe extern "C" fn(*const c_char) -> *mut Display>,
    pub XCloseDisplay: Option<unsafe extern "C" fn(*mut Display) -> c_int>,
    pub XDefaultRootWindow: Option<unsafe extern "C" fn(*mut Display) -> Window>,
    pub XConnectionNumber: Option<unsafe extern "C" fn(*mut Display) -> c_int>,
    pub XPending: Option<unsafe extern "C" fn(*mut Display) -> c_int>,
    pub XNextEvent: Option<unsafe extern "C" fn(*mut Display, *mut c_void) -> c_int>,
    pub XFlush: Option<unsafe extern "C" fn(*mut Display) -> c_int>,
    pub XSync: Option<unsafe extern "C" fn(*mut Display, c_int) -> c_int>,
    pub XInternAtom: Option<unsafe extern "C" fn(*mut Display, *const c_char, c_int) -> Atom>,
    pub XChangeProperty: Option<
        unsafe extern "C" fn(*mut Display, Window, Atom, Atom, c_int, c_int, *const c_uchar, c_int) -> c_int,
    >,
    pub XSendEvent: Option<unsafe extern "C" fn(*mut Display, Window, c_int, c_long, *mut c_void) -> c_int>,
    pub XRaiseWindow: Option<unsafe extern "C" fn(*mut Display, Window) -> c_int>,
    pub XStringToKeysym: Option<unsafe extern "C" fn(*const c_char) -> KeySym>,
    pub XKeysymToKeycode: Option<unsafe extern "C" fn(*mut Display, KeySym) -> KeyCode>,
    pub XGrabKey: Option<unsafe extern "C" fn(*mut Display, c_int, c_uint, Window, c_int, c_int, c_int) -> c_int>,
    pub XUngrabKey: Option<unsafe extern "C" fn(*mut Display, c_int, c_uint, Window) -> c_int>,
    pub XSetErrorHandler: Option<unsafe extern "C" fn(Option<XErrorHandler>) -> Option<XErrorHandler>>,
    pub XGetErrorText: Option<unsafe extern "C" fn(*mut Display, c_int, *mut c_char, c_int) -> c_int>,
    pub XShapeQueryExtension: Option<unsafe extern "C" fn(*mut Display, *mut c_int, *mut c_int) -> c_int>,
    pub XShapeCombineRectangles: Option<
        unsafe extern "C" fn(*mut Display, Window, c_int, c_int, c_int, *const XRectangle, c_int, c_int, c_int),
    >,

    // Optional librsvg for calibrated SVG radar maps
    pub rsvg_handle_new_from_data:
        Option<unsafe extern "C" fn(*const u8, usize, *mut *mut c_void) -> *mut c_void>,
    pub rsvg_handle_render_document:
        Option<unsafe extern "C" fn(*mut c_void, *mut c_void, *const RsvgRectangle, *mut *mut c_void) -> c_int>,
    pub rsvg_handle_render_cairo: Option<unsafe extern "C" fn(*mut c_void, *mut c_void) -> c_int>,
}

unsafe impl Send for RuntimeLibs {}
unsafe impl Sync for RuntimeLibs {}

fn open_first(names: &[&str], flags: c_int) -> *mut c_void {
    for &name in names {
        if let Ok(c) = CString::new(name) {
            let h = unsafe { libc::dlopen(c.as_ptr(), flags) };
            if !h.is_null() {
                return h;
            }
        }
    }
    std::ptr::null_mut()
}

unsafe fn load_sym<T: Copy>(handle: *mut c_void, name: &str) -> Option<T> {
    if handle.is_null() {
        return None;
    }
    let c = CString::new(name).ok()?;
    let ptr = libc::dlsym(handle, c.as_ptr());
    if ptr.is_null() {
        None
    } else {
        Some(mem::transmute_copy::<*mut c_void, T>(&ptr))
    }
}

macro_rules! req_sym {
    ($handle:expr, $field:ident, $this:expr) => {{
        match unsafe { load_sym($handle, stringify!($field)) } {
            Some(f) => $this.$field = Some(f),
            None => return Err(format!("Missing required runtime symbol: {}", stringify!($field))),
        }
    }};
}

macro_rules! opt_sym {
    ($handle:expr, $field:ident, $this:expr) => {{
        $this.$field = unsafe { load_sym($handle, stringify!($field)) };
    }};
}

impl RuntimeLibs {
    pub fn new() -> Self {
        Self {
            layer_shell_handle: std::ptr::null_mut(),
            glib_handle: std::ptr::null_mut(),
            gobject_handle: std::ptr::null_mut(),
            cairo_handle: std::ptr::null_mut(),
            gdk_handle: std::ptr::null_mut(),
            gtk_handle: std::ptr::null_mut(),
            x11_handle: std::ptr::null_mut(),
            xext_handle: std::ptr::null_mut(),
            rsvg_handle: std::ptr::null_mut(),
            g_idle_add: None,
            g_timeout_add: None,
            g_source_remove: None,
            g_unix_signal_add: None,
            g_unix_fd_add: None,
            g_error_free: None,
            g_signal_connect_data: None,
            g_type_check_instance_is_a: None,
            g_object_unref: None,
            cairo_save: None,
            cairo_restore: None,
            cairo_set_source_rgba: None,
            cairo_set_source_surface: None,
            cairo_set_operator: None,
            cairo_paint: None,
            cairo_paint_with_alpha: None,
            cairo_new_path: None,
            cairo_clip: None,
            cairo_clip_extents: None,
            cairo_translate: None,
            cairo_rotate: None,
            cairo_scale: None,
            cairo_set_line_width: None,
            cairo_set_line_join: None,
            cairo_set_dash: None,
            cairo_rectangle: None,
            cairo_arc: None,
            cairo_move_to: None,
            cairo_line_to: None,
            cairo_close_path: None,
            cairo_stroke: None,
            cairo_fill: None,
            cairo_select_font_face: None,
            cairo_toy_font_face_create: None,
            cairo_set_font_face: None,
            cairo_font_face_destroy: None,
            cairo_set_font_size: None,
            cairo_text_extents: None,
            cairo_show_text: None,
            cairo_region_create: None,
            cairo_region_destroy: None,
            cairo_image_surface_create: None,
            cairo_image_surface_create_for_data: None,
            cairo_create: None,
            cairo_destroy: None,
            cairo_surface_destroy: None,
            cairo_surface_flush: None,
            cairo_surface_mark_dirty: None,
            gdk_set_allowed_backends: None,
            gdk_display_get_default: None,
            gdk_display_get_n_monitors: None,
            gdk_display_get_primary_monitor: None,
            gdk_display_get_monitor: None,
            gdk_monitor_get_geometry: None,
            gdk_screen_is_composited: None,
            gdk_screen_get_width: None,
            gdk_screen_get_height: None,
            gdk_screen_get_rgba_visual: None,
            gdk_window_input_shape_combine_region: None,
            gdk_keyval_from_name: None,
            gdk_keyval_to_lower: None,
            gdk_keyval_to_unicode: None,
            gdk_wayland_display_get_type: None,
            gdk_x11_display_get_type: None,
            gdk_x11_display_get_xdisplay: None,
            gdk_x11_display_error_trap_push: None,
            gdk_x11_display_error_trap_pop_ignored: None,
            gdk_x11_window_get_type: None,
            gdk_x11_window_get_xid: None,
            gtk_init_check: None,
            gtk_container_add: None,
            gtk_window_new: None,
            gtk_drawing_area_new: None,
            gtk_window_set_title: None,
            gtk_window_set_decorated: None,
            gtk_window_set_resizable: None,
            gtk_window_set_default_size: None,
            gtk_window_resize: None,
            gtk_window_move: None,
            gtk_window_set_keep_above: None,
            gtk_window_stick: None,
            gtk_window_set_skip_taskbar_hint: None,
            gtk_window_set_skip_pager_hint: None,
            gtk_window_set_accept_focus: None,
            gtk_window_set_focus_on_map: None,
            gtk_window_fullscreen: None,
            gtk_window_fullscreen_on_monitor: None,
            gtk_window_present: None,
            gtk_widget_set_app_paintable: None,
            gtk_widget_set_can_focus: None,
            gtk_widget_grab_focus: None,
            gtk_widget_get_screen: None,
            gtk_widget_set_visual: None,
            gtk_widget_realize: None,
            gtk_widget_get_window: None,
            gtk_widget_show_all: None,
            gtk_widget_hide: None,
            gtk_widget_get_visible: None,
            gtk_widget_get_allocated_width: None,
            gtk_widget_get_allocated_height: None,
            gtk_widget_get_scale_factor: None,
            gtk_widget_destroy: None,
            gtk_widget_set_size_request: None,
            gtk_widget_add_events: None,
            gtk_widget_queue_draw: None,
            gtk_widget_queue_draw_area: None,
            gtk_widget_add_tick_callback: None,
            gtk_widget_remove_tick_callback: None,
            gtk_widget_input_shape_combine_region: None,
            gtk_main: None,
            gtk_main_quit: None,
            gtk_layer_is_supported: None,
            gtk_layer_init_for_window: None,
            gtk_layer_set_layer: None,
            gtk_layer_set_namespace: None,
            gtk_layer_set_monitor: None,
            gtk_layer_set_anchor: None,
            gtk_layer_set_margin: None,
            gtk_layer_set_exclusive_zone: None,
            gtk_layer_set_keyboard_mode: None,
            gtk_layer_set_keyboard_interactivity: None,
            XInitThreads: None,
            XOpenDisplay: None,
            XCloseDisplay: None,
            XDefaultRootWindow: None,
            XConnectionNumber: None,
            XPending: None,
            XNextEvent: None,
            XFlush: None,
            XSync: None,
            XInternAtom: None,
            XChangeProperty: None,
            XSendEvent: None,
            XRaiseWindow: None,
            XStringToKeysym: None,
            XKeysymToKeycode: None,
            XGrabKey: None,
            XUngrabKey: None,
            XSetErrorHandler: None,
            XGetErrorText: None,
            XShapeQueryExtension: None,
            XShapeCombineRectangles: None,
            rsvg_handle_new_from_data: None,
            rsvg_handle_render_document: None,
            rsvg_handle_render_cairo: None,
        }
    }

    pub fn preload_optional_backends(&mut self, pref: BackendPreference) {
        let flags = libc::RTLD_LAZY | libc::RTLD_GLOBAL;
        if pref != BackendPreference::X11 {
            self.layer_shell_handle =
                open_first(&["libgtk-layer-shell.so.0", "libgtk-layer-shell.so"], flags);
        }
        if pref != BackendPreference::Wayland {
            self.x11_handle = open_first(&["libX11.so.6", "libX11.so"], flags);
            opt_sym!(self.x11_handle, XInitThreads, self);
        }
    }

    pub fn load_core(&mut self) -> Result<(), String> {
        let flags = libc::RTLD_LAZY | libc::RTLD_GLOBAL;
        self.glib_handle = open_first(&["libglib-2.0.so.0", "libglib-2.0.so"], flags);
        self.gobject_handle = open_first(&["libgobject-2.0.so.0", "libgobject-2.0.so"], flags);
        self.cairo_handle = open_first(&["libcairo.so.2", "libcairo.so"], flags);
        self.gdk_handle = open_first(&["libgdk-3.so.0", "libgdk-3.so"], flags);
        self.gtk_handle = open_first(&["libgtk-3.so.0", "libgtk-3.so"], flags);
        if self.glib_handle.is_null()
            || self.gobject_handle.is_null()
            || self.cairo_handle.is_null()
            || self.gdk_handle.is_null()
            || self.gtk_handle.is_null()
        {
            return Err(
                "Missing GTK3/GDK3/Cairo/GLib runtime libraries.\n\
                  Debian/Ubuntu/Mint: sudo apt install libgtk-3-0 libcairo2 libglib2.0-0\n\
                  Arch Linux:         sudo pacman -S gtk3 cairo glib2\n\
                  Fedora:             sudo dnf install gtk3 cairo glib2"
                    .to_string(),
            );
        }

        // GLib
        req_sym!(self.glib_handle, g_idle_add, self);
        req_sym!(self.glib_handle, g_timeout_add, self);
        req_sym!(self.glib_handle, g_source_remove, self);
        req_sym!(self.glib_handle, g_unix_signal_add, self);
        req_sym!(self.glib_handle, g_unix_fd_add, self);
        req_sym!(self.glib_handle, g_error_free, self);

        // GObject
        req_sym!(self.gobject_handle, g_signal_connect_data, self);
        req_sym!(self.gobject_handle, g_type_check_instance_is_a, self);
        req_sym!(self.gobject_handle, g_object_unref, self);

        // Cairo
        req_sym!(self.cairo_handle, cairo_save, self);
        req_sym!(self.cairo_handle, cairo_restore, self);
        req_sym!(self.cairo_handle, cairo_set_source_rgba, self);
        req_sym!(self.cairo_handle, cairo_set_source_surface, self);
        req_sym!(self.cairo_handle, cairo_set_operator, self);
        req_sym!(self.cairo_handle, cairo_paint, self);
        opt_sym!(self.cairo_handle, cairo_paint_with_alpha, self);
        req_sym!(self.cairo_handle, cairo_new_path, self);
        req_sym!(self.cairo_handle, cairo_clip, self);
        opt_sym!(self.cairo_handle, cairo_clip_extents, self);
        req_sym!(self.cairo_handle, cairo_translate, self);
        req_sym!(self.cairo_handle, cairo_rotate, self);
        req_sym!(self.cairo_handle, cairo_scale, self);
        req_sym!(self.cairo_handle, cairo_set_line_width, self);
        opt_sym!(self.cairo_handle, cairo_set_line_join, self);
        opt_sym!(self.cairo_handle, cairo_set_dash, self);
        req_sym!(self.cairo_handle, cairo_rectangle, self);
        req_sym!(self.cairo_handle, cairo_arc, self);
        req_sym!(self.cairo_handle, cairo_move_to, self);
        req_sym!(self.cairo_handle, cairo_line_to, self);
        req_sym!(self.cairo_handle, cairo_close_path, self);
        req_sym!(self.cairo_handle, cairo_stroke, self);
        req_sym!(self.cairo_handle, cairo_fill, self);
        opt_sym!(self.cairo_handle, cairo_select_font_face, self);
        opt_sym!(self.cairo_handle, cairo_toy_font_face_create, self);
        opt_sym!(self.cairo_handle, cairo_set_font_face, self);
        opt_sym!(self.cairo_handle, cairo_font_face_destroy, self);
        opt_sym!(self.cairo_handle, cairo_set_font_size, self);
        opt_sym!(self.cairo_handle, cairo_text_extents, self);
        opt_sym!(self.cairo_handle, cairo_show_text, self);
        req_sym!(self.cairo_handle, cairo_region_create, self);
        req_sym!(self.cairo_handle, cairo_region_destroy, self);
        req_sym!(self.cairo_handle, cairo_image_surface_create, self);
        req_sym!(self.cairo_handle, cairo_image_surface_create_for_data, self);
        req_sym!(self.cairo_handle, cairo_create, self);
        req_sym!(self.cairo_handle, cairo_destroy, self);
        req_sym!(self.cairo_handle, cairo_surface_destroy, self);
        opt_sym!(self.cairo_handle, cairo_surface_flush, self);
        opt_sym!(self.cairo_handle, cairo_surface_mark_dirty, self);

        // GDK3
        req_sym!(self.gdk_handle, gdk_set_allowed_backends, self);
        req_sym!(self.gdk_handle, gdk_display_get_default, self);
        req_sym!(self.gdk_handle, gdk_display_get_n_monitors, self);
        req_sym!(self.gdk_handle, gdk_display_get_primary_monitor, self);
        req_sym!(self.gdk_handle, gdk_display_get_monitor, self);
        req_sym!(self.gdk_handle, gdk_monitor_get_geometry, self);
        req_sym!(self.gdk_handle, gdk_screen_is_composited, self);
        req_sym!(self.gdk_handle, gdk_screen_get_width, self);
        req_sym!(self.gdk_handle, gdk_screen_get_height, self);
        req_sym!(self.gdk_handle, gdk_screen_get_rgba_visual, self);
        req_sym!(self.gdk_handle, gdk_window_input_shape_combine_region, self);
        req_sym!(self.gdk_handle, gdk_keyval_from_name, self);
        req_sym!(self.gdk_handle, gdk_keyval_to_lower, self);
        opt_sym!(self.gdk_handle, gdk_keyval_to_unicode, self);
        opt_sym!(self.gdk_handle, gdk_wayland_display_get_type, self);
        opt_sym!(self.gdk_handle, gdk_x11_display_get_type, self);
        opt_sym!(self.gdk_handle, gdk_x11_display_get_xdisplay, self);
        opt_sym!(self.gdk_handle, gdk_x11_display_error_trap_push, self);
        opt_sym!(self.gdk_handle, gdk_x11_display_error_trap_pop_ignored, self);
        opt_sym!(self.gdk_handle, gdk_x11_window_get_type, self);
        opt_sym!(self.gdk_handle, gdk_x11_window_get_xid, self);

        // GTK3
        req_sym!(self.gtk_handle, gtk_init_check, self);
        req_sym!(self.gtk_handle, gtk_container_add, self);
        req_sym!(self.gtk_handle, gtk_window_new, self);
        req_sym!(self.gtk_handle, gtk_drawing_area_new, self);
        req_sym!(self.gtk_handle, gtk_window_set_title, self);
        req_sym!(self.gtk_handle, gtk_window_set_decorated, self);
        req_sym!(self.gtk_handle, gtk_window_set_resizable, self);
        req_sym!(self.gtk_handle, gtk_window_set_default_size, self);
        req_sym!(self.gtk_handle, gtk_window_resize, self);
        req_sym!(self.gtk_handle, gtk_window_move, self);
        req_sym!(self.gtk_handle, gtk_window_set_keep_above, self);
        req_sym!(self.gtk_handle, gtk_window_stick, self);
        req_sym!(self.gtk_handle, gtk_window_set_skip_taskbar_hint, self);
        req_sym!(self.gtk_handle, gtk_window_set_skip_pager_hint, self);
        req_sym!(self.gtk_handle, gtk_window_set_accept_focus, self);
        req_sym!(self.gtk_handle, gtk_window_set_focus_on_map, self);
        req_sym!(self.gtk_handle, gtk_window_fullscreen, self);
        req_sym!(self.gtk_handle, gtk_window_fullscreen_on_monitor, self);
        req_sym!(self.gtk_handle, gtk_window_present, self);
        req_sym!(self.gtk_handle, gtk_widget_set_app_paintable, self);
        opt_sym!(self.gtk_handle, gtk_widget_set_can_focus, self);
        opt_sym!(self.gtk_handle, gtk_widget_grab_focus, self);
        req_sym!(self.gtk_handle, gtk_widget_get_screen, self);
        req_sym!(self.gtk_handle, gtk_widget_set_visual, self);
        req_sym!(self.gtk_handle, gtk_widget_realize, self);
        req_sym!(self.gtk_handle, gtk_widget_get_window, self);
        req_sym!(self.gtk_handle, gtk_widget_show_all, self);
        req_sym!(self.gtk_handle, gtk_widget_hide, self);
        req_sym!(self.gtk_handle, gtk_widget_get_visible, self);
        req_sym!(self.gtk_handle, gtk_widget_get_allocated_width, self);
        req_sym!(self.gtk_handle, gtk_widget_get_allocated_height, self);
        opt_sym!(self.gtk_handle, gtk_widget_get_scale_factor, self);
        req_sym!(self.gtk_handle, gtk_widget_destroy, self);
        req_sym!(self.gtk_handle, gtk_widget_set_size_request, self);
        req_sym!(self.gtk_handle, gtk_widget_add_events, self);
        req_sym!(self.gtk_handle, gtk_widget_queue_draw, self);
        opt_sym!(self.gtk_handle, gtk_widget_queue_draw_area, self);
        opt_sym!(self.gtk_handle, gtk_widget_add_tick_callback, self);
        opt_sym!(self.gtk_handle, gtk_widget_remove_tick_callback, self);
        req_sym!(self.gtk_handle, gtk_widget_input_shape_combine_region, self);
        req_sym!(self.gtk_handle, gtk_main, self);
        req_sym!(self.gtk_handle, gtk_main_quit, self);

        // Optional librsvg for SVG radar map rendering
        self.rsvg_handle = open_first(&["librsvg-2.so.2", "librsvg-2.so"], flags);
        if !self.rsvg_handle.is_null() {
            opt_sym!(self.rsvg_handle, rsvg_handle_new_from_data, self);
            opt_sym!(self.rsvg_handle, rsvg_handle_render_document, self);
            opt_sym!(self.rsvg_handle, rsvg_handle_render_cairo, self);
        }

        Ok(())
    }

    pub fn resolve_layer_shell(&mut self) -> bool {
        if self.layer_shell_handle.is_null() {
            return false;
        }
        opt_sym!(self.layer_shell_handle, gtk_layer_is_supported, self);
        opt_sym!(self.layer_shell_handle, gtk_layer_init_for_window, self);
        opt_sym!(self.layer_shell_handle, gtk_layer_set_layer, self);
        opt_sym!(self.layer_shell_handle, gtk_layer_set_namespace, self);
        opt_sym!(self.layer_shell_handle, gtk_layer_set_monitor, self);
        opt_sym!(self.layer_shell_handle, gtk_layer_set_anchor, self);
        opt_sym!(self.layer_shell_handle, gtk_layer_set_margin, self);
        opt_sym!(self.layer_shell_handle, gtk_layer_set_exclusive_zone, self);
        opt_sym!(self.layer_shell_handle, gtk_layer_set_keyboard_mode, self);
        opt_sym!(self.layer_shell_handle, gtk_layer_set_keyboard_interactivity, self);
        self.gtk_layer_is_supported.is_some()
            && self.gtk_layer_init_for_window.is_some()
            && self.gtk_layer_set_layer.is_some()
            && self.gtk_layer_set_anchor.is_some()
            && self.gtk_layer_set_margin.is_some()
            && self.gtk_layer_set_exclusive_zone.is_some()
    }

    pub fn resolve_x11(&mut self) -> bool {
        let flags = libc::RTLD_LAZY | libc::RTLD_GLOBAL;
        if self.x11_handle.is_null() {
            self.x11_handle = open_first(&["libX11.so.6", "libX11.so"], flags);
        }
        if self.x11_handle.is_null() {
            return false;
        }
        opt_sym!(self.x11_handle, XInitThreads, self);
        opt_sym!(self.x11_handle, XOpenDisplay, self);
        opt_sym!(self.x11_handle, XCloseDisplay, self);
        opt_sym!(self.x11_handle, XDefaultRootWindow, self);
        opt_sym!(self.x11_handle, XConnectionNumber, self);
        opt_sym!(self.x11_handle, XPending, self);
        opt_sym!(self.x11_handle, XNextEvent, self);
        opt_sym!(self.x11_handle, XFlush, self);
        opt_sym!(self.x11_handle, XSync, self);
        opt_sym!(self.x11_handle, XInternAtom, self);
        opt_sym!(self.x11_handle, XChangeProperty, self);
        opt_sym!(self.x11_handle, XSendEvent, self);
        opt_sym!(self.x11_handle, XRaiseWindow, self);
        opt_sym!(self.x11_handle, XStringToKeysym, self);
        opt_sym!(self.x11_handle, XKeysymToKeycode, self);
        opt_sym!(self.x11_handle, XGrabKey, self);
        opt_sym!(self.x11_handle, XUngrabKey, self);
        opt_sym!(self.x11_handle, XSetErrorHandler, self);
        opt_sym!(self.x11_handle, XGetErrorText, self);

        self.xext_handle = open_first(&["libXext.so.6", "libXext.so"], flags);
        if !self.xext_handle.is_null() {
            opt_sym!(self.xext_handle, XShapeQueryExtension, self);
            opt_sym!(self.xext_handle, XShapeCombineRectangles, self);
        }
        self.XOpenDisplay.is_some()
            && self.XCloseDisplay.is_some()
            && self.XDefaultRootWindow.is_some()
            && self.XGrabKey.is_some()
    }

    pub unsafe fn connect_signal(
        &self,
        instance: *mut c_void,
        signal: &str,
        handler: GCallback,
        data: *mut c_void,
    ) {
        if let (Some(f), Ok(c_sig)) = (self.g_signal_connect_data, CString::new(signal)) {
            f(instance, c_sig.as_ptr(), handler, data, None, 0);
        }
    }
}
