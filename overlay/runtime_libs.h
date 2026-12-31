#pragma once

#include "options.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <dlfcn.h>
#include <initializer_list>
#include <string>

namespace sladar::overlay {

using GType = std::size_t;
using GCallback = void (*)();
using GSourceFunc = int (*)(void*);
using GUnixFDSourceFunc = int (*)(int, int, void*);
using GAsyncReadyCallback = void (*)(void*, void*, void*);
using GtkTickCallback = int (*)(void*, void*, void*);

using Display = void;
using Window = unsigned long;
using Pixmap = unsigned long;
using Atom = unsigned long;
using KeySym = unsigned long;
using KeyCode = unsigned char;

struct GdkRGBA {
    double red;
    double green;
    double blue;
    double alpha;
};
static_assert(sizeof(GdkRGBA) == 32, "GdkRGBA must match GTK3 ABI");

struct GdkRectangle {
    int x;
    int y;
    int width;
    int height;
};
static_assert(sizeof(GdkRectangle) == 16, "GdkRectangle must match GDK3 ABI");

struct cairo_text_extents_t {
    double x_bearing;
    double y_bearing;
    double width;
    double height;
    double x_advance;
    double y_advance;
};
static_assert(sizeof(cairo_text_extents_t) == 48, "cairo_text_extents_t must match Cairo ABI");

struct GError {
    std::uint32_t domain;
    int code;
    char* message;
};

struct GdkEventKey {
    int type;
    void* window;
    std::int8_t send_event;
    std::uint32_t time;
    unsigned int state;
    unsigned int keyval;
    int length;
    char* string;
    std::uint16_t hardware_keycode;
    std::uint8_t group;
    unsigned int is_modifier;
};

struct XRectangle {
    short x;
    short y;
    unsigned short width;
    unsigned short height;
};

struct XErrorEvent {
    int type;
    Display* display;
    unsigned long resourceid;
    unsigned long serial;
    unsigned char error_code;
    unsigned char request_code;
    unsigned char minor_code;
};

using XErrorHandler = int (*)(Display*, XErrorEvent*);

struct x_key_event_stub {
    int type;
    unsigned long serial;
    int send_event;
    Display* display;
    Window window;
    Window root;
    Window subwindow;
    unsigned long time;
    int x;
    int y;
    int x_root;
    int y_root;
    unsigned int state;
    unsigned int keycode;
    int same_screen;
};

struct x_client_message_stub {
    int type;
    unsigned long serial;
    int send_event;
    Display* display;
    Window window;
    Atom message_type;
    int format;
    union {
        char b[20];
        short s[10];
        long l[5];
    } data;
};

union x_event_buffer {
    int type;
    x_key_event_stub xkey;
    x_client_message_stub xclient;
    long pad[24];
};
static_assert(sizeof(x_event_buffer) >= 192, "XEvent buffer must hold 24 longs on 64-bit Linux");

// Dynamic runtime library bindings resolved via dlopen/dlsym so a single binary
// builds without -dev headers and runs across Debian/Ubuntu/Mint, Arch, and Fedora.
struct runtime_libs {
    void* layer_shell_handle{nullptr};
    void* glib_handle{nullptr};
    void* gobject_handle{nullptr};
    void* cairo_handle{nullptr};
    void* gdk_handle{nullptr};
    void* gtk_handle{nullptr};
    void* webkit_handle{nullptr};
    void* x11_handle{nullptr};
    void* xext_handle{nullptr};

    std::string webkit_abi;

    // GLib (libglib-2.0.so.0)
    unsigned int (*g_idle_add)(GSourceFunc, void*){nullptr};
    unsigned int (*g_timeout_add)(unsigned int, GSourceFunc, void*){nullptr};
    int (*g_source_remove)(unsigned int){nullptr};
    unsigned int (*g_unix_signal_add)(int, GSourceFunc, void*){nullptr};
    unsigned int (*g_unix_fd_add)(int, int, GUnixFDSourceFunc, void*){nullptr};
    void (*g_error_free)(GError*){nullptr};
    void* (*g_variant_new_string)(const char*){nullptr};
    void* (*g_variant_new_variant)(void*){nullptr};
    void* (*g_variant_new_dict_entry)(void*, void*){nullptr};
    void* (*g_variant_new_array)(const void*, void* const*, std::size_t){nullptr};
    void* (*g_variant_ref_sink)(void*){nullptr};
    void (*g_variant_unref)(void*){nullptr};
    int (*g_utf8_validate)(const char*, std::ptrdiff_t, const char**){nullptr};

    // GObject (libgobject-2.0.so.0)
    unsigned long (*g_signal_connect_data)(void*, const char*, GCallback, void*, void (*)(void*, void*), int){nullptr};
    int (*g_type_check_instance_is_a)(void*, GType){nullptr};
    void (*g_object_unref)(void*){nullptr};

    // Cairo (libcairo.so.2)
    void (*cairo_save)(void*){nullptr};
    void (*cairo_restore)(void*){nullptr};
    void (*cairo_set_source_rgba)(void*, double, double, double, double){nullptr};
    void (*cairo_set_operator)(void*, int){nullptr};
    void (*cairo_paint)(void*){nullptr};
    void (*cairo_new_path)(void*){nullptr};
    void (*cairo_set_line_width)(void*, double){nullptr};
    void (*cairo_set_line_join)(void*, int){nullptr};
    void (*cairo_set_dash)(void*, const double*, int, double){nullptr};
    void (*cairo_rectangle)(void*, double, double, double, double){nullptr};
    void (*cairo_move_to)(void*, double, double){nullptr};
    void (*cairo_line_to)(void*, double, double){nullptr};
    void (*cairo_stroke)(void*){nullptr};
    void (*cairo_fill)(void*){nullptr};
    void (*cairo_select_font_face)(void*, const char*, int, int){nullptr};
    void* (*cairo_toy_font_face_create)(const char*, int, int){nullptr};
    void (*cairo_set_font_face)(void*, void*){nullptr};
    void (*cairo_font_face_destroy)(void*){nullptr};
    int (*cairo_status)(void*){nullptr};
    void (*cairo_set_font_size)(void*, double){nullptr};
    void (*cairo_text_extents)(void*, const char*, cairo_text_extents_t*){nullptr};
    void (*cairo_show_text)(void*, const char*){nullptr};
    void (*cairo_text_path)(void*, const char*){nullptr};
    void* (*cairo_region_create)(){nullptr};
    void (*cairo_region_destroy)(void*){nullptr};

    // GDK3 (libgdk-3.so.0)
    void (*gdk_set_allowed_backends)(const char*){nullptr};
    void* (*gdk_display_get_default)(){nullptr};
    int (*gdk_display_get_n_monitors)(void*){nullptr};
    void* (*gdk_display_get_primary_monitor)(void*){nullptr};
    void* (*gdk_display_get_monitor)(void*, int){nullptr};
    void (*gdk_monitor_get_geometry)(void*, GdkRectangle*){nullptr};
    int (*gdk_screen_is_composited)(void*){nullptr};
    int (*gdk_screen_get_width)(void*){nullptr};
    int (*gdk_screen_get_height)(void*){nullptr};
    void* (*gdk_screen_get_rgba_visual)(void*){nullptr};
    void (*gdk_window_input_shape_combine_region)(void*, const void*, int, int){nullptr};
    unsigned int (*gdk_keyval_from_name)(const char*){nullptr};
    unsigned int (*gdk_keyval_to_lower)(unsigned int){nullptr};
    // Optional backend-specific GDK3 symbols
    GType (*gdk_wayland_display_get_type)(){nullptr};
    GType (*gdk_x11_display_get_type)(){nullptr};
    Display* (*gdk_x11_display_get_xdisplay)(void*){nullptr};
    void (*gdk_x11_display_error_trap_push)(void*){nullptr};
    void (*gdk_x11_display_error_trap_pop_ignored)(void*){nullptr};
    GType (*gdk_x11_window_get_type)(){nullptr};
    Window (*gdk_x11_window_get_xid)(void*){nullptr};

    // GTK3 (libgtk-3.so.0)
    int (*gtk_init_check)(int*, char***){nullptr};
    void (*gtk_container_add)(void*, void*){nullptr};
    void* (*gtk_window_new)(int){nullptr};
    void* (*gtk_overlay_new)(){nullptr};
    void (*gtk_overlay_add_overlay)(void*, void*){nullptr};
    void (*gtk_overlay_set_overlay_pass_through)(void*, void*, int){nullptr};
    void* (*gtk_drawing_area_new)(){nullptr};
    void (*gtk_window_set_title)(void*, const char*){nullptr};
    void (*gtk_window_set_decorated)(void*, int){nullptr};
    void (*gtk_window_set_resizable)(void*, int){nullptr};
    void (*gtk_window_set_default_size)(void*, int, int){nullptr};
    void (*gtk_window_resize)(void*, int, int){nullptr};
    void (*gtk_window_move)(void*, int, int){nullptr};
    void (*gtk_window_set_keep_above)(void*, int){nullptr};
    void (*gtk_window_stick)(void*){nullptr};
    void (*gtk_window_set_skip_taskbar_hint)(void*, int){nullptr};
    void (*gtk_window_set_skip_pager_hint)(void*, int){nullptr};
    void (*gtk_window_set_accept_focus)(void*, int){nullptr};
    void (*gtk_window_set_focus_on_map)(void*, int){nullptr};
    void (*gtk_window_fullscreen)(void*){nullptr};
    void (*gtk_window_fullscreen_on_monitor)(void*, void*, int){nullptr};
    void (*gtk_window_present)(void*){nullptr};
    int (*gtk_window_is_active)(void*){nullptr};
    void (*gtk_widget_set_app_paintable)(void*, int){nullptr};
    void* (*gtk_widget_get_screen)(void*){nullptr};
    void (*gtk_widget_set_visual)(void*, void*){nullptr};
    void (*gtk_widget_realize)(void*){nullptr};
    void* (*gtk_widget_get_window)(void*){nullptr};
    void (*gtk_widget_show)(void*){nullptr};
    void (*gtk_widget_show_all)(void*){nullptr};
    void (*gtk_widget_hide)(void*){nullptr};
    int (*gtk_widget_get_visible)(void*){nullptr};
    int (*gtk_widget_get_allocated_width)(void*){nullptr};
    int (*gtk_widget_get_allocated_height)(void*){nullptr};
    void (*gtk_widget_destroy)(void*){nullptr};
    void (*gtk_widget_set_size_request)(void*, int, int){nullptr};
    void (*gtk_widget_add_events)(void*, int){nullptr};
    void (*gtk_widget_queue_draw)(void*){nullptr};
    void (*gtk_widget_queue_draw_area)(void*, int, int, int, int){nullptr};
    void (*gtk_widget_queue_resize)(void*){nullptr};
    unsigned int (*gtk_widget_add_tick_callback)(void*, GtkTickCallback, void*, void (*)(void*)){nullptr};
    void (*gtk_widget_remove_tick_callback)(void*, unsigned int){nullptr};
    void (*gtk_widget_input_shape_combine_region)(void*, const void*){nullptr};
    void (*gtk_main)(){nullptr};
    void (*gtk_main_quit)(){nullptr};

    // WebKit2GTK (libwebkit2gtk-4.1.so.0 or libwebkit2gtk-4.0.so.37)
    void* (*webkit_user_content_manager_new)(){nullptr};
    void* (*webkit_web_view_new_with_user_content_manager)(void*){nullptr};
    void* (*webkit_web_view_new)(){nullptr};
    void (*webkit_web_view_load_uri)(void*, const char*){nullptr};
    void (*webkit_web_view_load_html)(void*, const char*, const char*){nullptr};
    const char* (*webkit_web_view_get_uri)(void*){nullptr};
    const char* (*webkit_web_view_get_title)(void*){nullptr};
    void (*webkit_web_view_set_background_color)(void*, const GdkRGBA*){nullptr};
    void* (*webkit_web_view_get_user_content_manager)(void*){nullptr};
    void (*webkit_web_view_run_javascript)(void*, const char*, void*, GAsyncReadyCallback, void*){nullptr};
    void* (*webkit_web_view_run_javascript_finish)(void*, void*, GError**){nullptr};
    void (*webkit_javascript_result_unref)(void*){nullptr};
    void (*webkit_web_view_evaluate_javascript)(void*, const char*, std::ptrdiff_t, const char*, const char*, void*,
                                                GAsyncReadyCallback, void*){nullptr};
    void* (*webkit_web_view_evaluate_javascript_finish)(void*, void*, GError**){nullptr};
    void (*webkit_web_view_call_async_javascript_function)(void*, const char*, std::ptrdiff_t, void*, const char*,
                                                           const char*, void*, GAsyncReadyCallback, void*){nullptr};
    void* (*webkit_web_view_call_async_javascript_function_finish)(void*, void*, GError**){nullptr};
    void (*webkit_user_content_manager_add_script)(void*, void*){nullptr};
    void* (*webkit_user_script_new)(const char*, int, int, const char* const*, const char* const*){nullptr};
    void (*webkit_user_script_unref)(void*){nullptr};
    void (*webkit_user_content_manager_add_style_sheet)(void*, void*){nullptr};
    void* (*webkit_user_style_sheet_new)(const char*, int, int, const char* const*, const char* const*){nullptr};
    void (*webkit_user_style_sheet_unref)(void*){nullptr};
    std::uint32_t (*webkit_network_error_quark)(){nullptr};
    // Optional low-resource WebKit2GTK symbols
    void* (*webkit_web_context_get_default)(){nullptr};
    void (*webkit_web_context_set_cache_model)(void*, int){nullptr};
    void (*webkit_web_context_set_process_model)(void*, int){nullptr};
    void* (*webkit_web_context_get_website_data_manager)(void*){nullptr};
    void (*webkit_website_data_manager_set_memory_pressure_settings)(void*){nullptr};
    void* (*webkit_memory_pressure_settings_new)(){nullptr};
    void (*webkit_memory_pressure_settings_set_memory_limit)(void*, unsigned int){nullptr};
    void (*webkit_memory_pressure_settings_set_conservative_threshold)(void*, double){nullptr};
    void (*webkit_memory_pressure_settings_set_strict_threshold)(void*, double){nullptr};
    void (*webkit_memory_pressure_settings_set_kill_threshold)(void*, double){nullptr};
    void (*webkit_memory_pressure_settings_set_poll_interval)(void*, double){nullptr};
    void (*webkit_memory_pressure_settings_free)(void*){nullptr};
    void* (*webkit_web_view_get_settings)(void*){nullptr};
    void (*webkit_settings_set_enable_html5_local_storage)(void*, int){nullptr};
    void (*webkit_settings_set_enable_page_cache)(void*, int){nullptr};
    void (*webkit_settings_set_enable_offline_web_application_cache)(void*, int){nullptr};
    void (*webkit_settings_set_enable_html5_database)(void*, int){nullptr};
    void (*webkit_settings_set_enable_webgl)(void*, int){nullptr};
    void (*webkit_settings_set_enable_webaudio)(void*, int){nullptr};
    void (*webkit_settings_set_enable_media)(void*, int){nullptr};
    void (*webkit_settings_set_enable_media_stream)(void*, int){nullptr};
    void (*webkit_settings_set_enable_mediasource)(void*, int){nullptr};
    void (*webkit_settings_set_enable_webrtc)(void*, int){nullptr};
    void (*webkit_settings_set_enable_dns_prefetching)(void*, int){nullptr};
    void (*webkit_settings_set_enable_hyperlink_auditing)(void*, int){nullptr};
    void (*webkit_settings_set_enable_smooth_scrolling)(void*, int){nullptr};
    void (*webkit_settings_set_enable_developer_extras)(void*, int){nullptr};
    void (*webkit_settings_set_enable_write_console_messages_to_stdout)(void*, int){nullptr};
    void (*webkit_settings_set_enable_back_forward_navigation_gestures)(void*, int){nullptr};
    void (*webkit_settings_set_enable_java)(void*, int){nullptr};
    void (*webkit_settings_set_enable_plugins)(void*, int){nullptr};

    // Optional Wayland Layer-Shell (libgtk-layer-shell.so.0)
    int (*gtk_layer_is_supported)(){nullptr};
    void (*gtk_layer_init_for_window)(void*){nullptr};
    void (*gtk_layer_set_layer)(void*, int){nullptr};
    void (*gtk_layer_set_namespace)(void*, const char*){nullptr};
    void (*gtk_layer_set_monitor)(void*, void*){nullptr};
    void (*gtk_layer_set_anchor)(void*, int, int){nullptr};
    void (*gtk_layer_set_margin)(void*, int, int){nullptr};
    void (*gtk_layer_set_exclusive_zone)(void*, int){nullptr};
    void (*gtk_layer_set_keyboard_mode)(void*, int){nullptr};
    void (*gtk_layer_set_keyboard_interactivity)(void*, int){nullptr};

    // Optional X11 / XShape (libX11.so.6, libXext.so.6)
    int (*XInitThreads)(){nullptr};
    Display* (*XOpenDisplay)(const char*){nullptr};
    int (*XCloseDisplay)(Display*){nullptr};
    Window (*XDefaultRootWindow)(Display*){nullptr};
    int (*XConnectionNumber)(Display*){nullptr};
    int (*XPending)(Display*){nullptr};
    int (*XNextEvent)(Display*, void*){nullptr};
    int (*XFlush)(Display*){nullptr};
    int (*XSync)(Display*, int){nullptr};
    Atom (*XInternAtom)(Display*, const char*, int){nullptr};
    int (*XChangeProperty)(Display*, Window, Atom, Atom, int, int, const unsigned char*, int){nullptr};
    int (*XSendEvent)(Display*, Window, int, long, void*){nullptr};
    int (*XRaiseWindow)(Display*, Window){nullptr};
    KeySym (*XStringToKeysym)(const char*){nullptr};
    KeyCode (*XKeysymToKeycode)(Display*, KeySym){nullptr};
    int (*XGrabKey)(Display*, int, unsigned int, Window, int, int, int){nullptr};
    int (*XUngrabKey)(Display*, int, unsigned int, Window){nullptr};
    XErrorHandler (*XSetErrorHandler)(XErrorHandler){nullptr};
    int (*XGetErrorText)(Display*, int, char*, int){nullptr};
    int (*XShapeQueryExtension)(Display*, int*, int*){nullptr};
    void (*XShapeCombineRectangles)(Display*, Window, int, int, int, const XRectangle*, int, int, int){nullptr};
    void (*XShapeCombineMask)(Display*, Window, int, int, int, Pixmap, int){nullptr};

    static void* open_first(std::initializer_list<const char*> candidates, int flags) {
        for (const char* name : candidates) {
            if (void* handle = dlopen(name, flags)) {
                return handle;
            }
        }
        return nullptr;
    }

    template <typename Fn>
    static bool load_sym(void* handle, const char* name, Fn& out) {
        static_assert(sizeof(Fn) == sizeof(void*));
        if (!handle) {
            out = nullptr;
            return false;
        }
        void* sym = dlsym(handle, name);
        if (!sym) {
            out = nullptr;
            return false;
        }
        std::memcpy(&out, &sym, sizeof(out));
        return true;
    }

    template <typename Fn>
    static bool require_sym(void* handle, const char* name, Fn& out, std::string& error) {
        if (!load_sym(handle, name, out)) {
            error = std::string{"Missing required runtime symbol: "} + name;
            return false;
        }
        return true;
    }

    // Must be called BEFORE opening GTK/GDK/Wayland so gtk-layer-shell's Wayland proxy shim registers first.
    void preload_optional_backends(backend_preference pref) {
        if (pref != backend_preference::x11) {
            layer_shell_handle =
                open_first({"libgtk-layer-shell.so.0", "libgtk-layer-shell.so"}, RTLD_LAZY | RTLD_GLOBAL);
        }
        if (pref != backend_preference::wayland) {
            x11_handle = open_first({"libX11.so.6", "libX11.so"}, RTLD_LAZY | RTLD_GLOBAL);
            if (x11_handle) {
                load_sym(x11_handle, "XInitThreads", XInitThreads);
            }
        }
    }

    bool load_core(std::string& error) {
        constexpr int flags = RTLD_LAZY | RTLD_GLOBAL;
        glib_handle = open_first({"libglib-2.0.so.0", "libglib-2.0.so"}, flags);
        gobject_handle = open_first({"libgobject-2.0.so.0", "libgobject-2.0.so"}, flags);
        cairo_handle = open_first({"libcairo.so.2", "libcairo.so"}, flags);
        gdk_handle = open_first({"libgdk-3.so.0", "libgdk-3.so"}, flags);
        gtk_handle = open_first({"libgtk-3.so.0", "libgtk-3.so"}, flags);
        if (!glib_handle || !gobject_handle || !cairo_handle || !gdk_handle || !gtk_handle) {
            error = "Missing GTK3/GDK3/Cairo/GLib runtime libraries.\n"
                    "  Debian/Ubuntu/Mint: sudo apt install libgtk-3-0 libcairo2 libglib2.0-0\n"
                    "  Arch Linux:         sudo pacman -S gtk3 cairo glib2\n"
                    "  Fedora:             sudo dnf install gtk3 cairo glib2";
            return false;
        }

        webkit_handle = open_first({"libwebkit2gtk-4.1.so.0", "libwebkit2gtk-4.1.so"}, flags);
        if (webkit_handle) {
            webkit_abi = "4.1";
        } else {
            webkit_handle = open_first({"libwebkit2gtk-4.0.so.37", "libwebkit2gtk-4.0.so"}, flags);
            if (webkit_handle) {
                webkit_abi = "4.0";
            }
        }
        if (!webkit_handle) {
            error = "Missing WebKit2GTK runtime library (libwebkit2gtk-4.1.so.0 or libwebkit2gtk-4.0.so.37).\n"
                    "  Debian/Ubuntu/Mint: sudo apt install libwebkit2gtk-4.1-0\n"
                    "  Arch Linux:         sudo pacman -S webkit2gtk-4.1\n"
                    "  Fedora:             sudo dnf install webkit2gtk4.1";
            return false;
        }

        bool ok = true;
        ok = ok && require_sym(glib_handle, "g_idle_add", g_idle_add, error);
        ok = ok && require_sym(glib_handle, "g_timeout_add", g_timeout_add, error);
        ok = ok && require_sym(glib_handle, "g_source_remove", g_source_remove, error);
        ok = ok && require_sym(glib_handle, "g_unix_signal_add", g_unix_signal_add, error);
        ok = ok && require_sym(glib_handle, "g_unix_fd_add", g_unix_fd_add, error);
        ok = ok && require_sym(glib_handle, "g_error_free", g_error_free, error);
        load_sym(glib_handle, "g_variant_new_string", g_variant_new_string);
        load_sym(glib_handle, "g_variant_new_variant", g_variant_new_variant);
        load_sym(glib_handle, "g_variant_new_dict_entry", g_variant_new_dict_entry);
        load_sym(glib_handle, "g_variant_new_array", g_variant_new_array);
        load_sym(glib_handle, "g_variant_ref_sink", g_variant_ref_sink);
        load_sym(glib_handle, "g_variant_unref", g_variant_unref);
        load_sym(glib_handle, "g_utf8_validate", g_utf8_validate);

        ok = ok && require_sym(gobject_handle, "g_signal_connect_data", g_signal_connect_data, error);
        ok = ok && require_sym(gobject_handle, "g_type_check_instance_is_a", g_type_check_instance_is_a, error);
        ok = ok && require_sym(gobject_handle, "g_object_unref", g_object_unref, error);

        ok = ok && require_sym(cairo_handle, "cairo_save", cairo_save, error);
        ok = ok && require_sym(cairo_handle, "cairo_restore", cairo_restore, error);
        ok = ok && require_sym(cairo_handle, "cairo_set_source_rgba", cairo_set_source_rgba, error);
        ok = ok && require_sym(cairo_handle, "cairo_set_operator", cairo_set_operator, error);
        ok = ok && require_sym(cairo_handle, "cairo_paint", cairo_paint, error);
        ok = ok && require_sym(cairo_handle, "cairo_region_create", cairo_region_create, error);
        ok = ok && require_sym(cairo_handle, "cairo_region_destroy", cairo_region_destroy, error);
        load_sym(cairo_handle, "cairo_new_path", cairo_new_path);
        load_sym(cairo_handle, "cairo_set_line_width", cairo_set_line_width);
        load_sym(cairo_handle, "cairo_set_line_join", cairo_set_line_join);
        load_sym(cairo_handle, "cairo_set_dash", cairo_set_dash);
        load_sym(cairo_handle, "cairo_rectangle", cairo_rectangle);
        load_sym(cairo_handle, "cairo_move_to", cairo_move_to);
        load_sym(cairo_handle, "cairo_line_to", cairo_line_to);
        load_sym(cairo_handle, "cairo_stroke", cairo_stroke);
        load_sym(cairo_handle, "cairo_fill", cairo_fill);
        load_sym(cairo_handle, "cairo_select_font_face", cairo_select_font_face);
        load_sym(cairo_handle, "cairo_toy_font_face_create", cairo_toy_font_face_create);
        load_sym(cairo_handle, "cairo_set_font_face", cairo_set_font_face);
        load_sym(cairo_handle, "cairo_font_face_destroy", cairo_font_face_destroy);
        load_sym(cairo_handle, "cairo_status", cairo_status);
        load_sym(cairo_handle, "cairo_set_font_size", cairo_set_font_size);
        load_sym(cairo_handle, "cairo_text_extents", cairo_text_extents);
        load_sym(cairo_handle, "cairo_show_text", cairo_show_text);
        load_sym(cairo_handle, "cairo_text_path", cairo_text_path);

        ok = ok && require_sym(gdk_handle, "gdk_set_allowed_backends", gdk_set_allowed_backends, error);
        ok = ok && require_sym(gdk_handle, "gdk_display_get_default", gdk_display_get_default, error);
        ok = ok && require_sym(gdk_handle, "gdk_display_get_n_monitors", gdk_display_get_n_monitors, error);
        ok = ok && require_sym(gdk_handle, "gdk_display_get_primary_monitor", gdk_display_get_primary_monitor, error);
        ok = ok && require_sym(gdk_handle, "gdk_display_get_monitor", gdk_display_get_monitor, error);
        ok = ok && require_sym(gdk_handle, "gdk_monitor_get_geometry", gdk_monitor_get_geometry, error);
        ok = ok && require_sym(gdk_handle, "gdk_screen_is_composited", gdk_screen_is_composited, error);
        ok = ok && require_sym(gdk_handle, "gdk_screen_get_width", gdk_screen_get_width, error);
        ok = ok && require_sym(gdk_handle, "gdk_screen_get_height", gdk_screen_get_height, error);
        ok = ok && require_sym(gdk_handle, "gdk_screen_get_rgba_visual", gdk_screen_get_rgba_visual, error);
        ok = ok && require_sym(gdk_handle, "gdk_window_input_shape_combine_region",
                               gdk_window_input_shape_combine_region, error);
        ok = ok && require_sym(gdk_handle, "gdk_keyval_from_name", gdk_keyval_from_name, error);
        ok = ok && require_sym(gdk_handle, "gdk_keyval_to_lower", gdk_keyval_to_lower, error);

        load_sym(gdk_handle, "gdk_wayland_display_get_type", gdk_wayland_display_get_type);
        load_sym(gdk_handle, "gdk_x11_display_get_type", gdk_x11_display_get_type);
        load_sym(gdk_handle, "gdk_x11_display_get_xdisplay", gdk_x11_display_get_xdisplay);
        load_sym(gdk_handle, "gdk_x11_display_error_trap_push", gdk_x11_display_error_trap_push);
        load_sym(gdk_handle, "gdk_x11_display_error_trap_pop_ignored", gdk_x11_display_error_trap_pop_ignored);
        load_sym(gdk_handle, "gdk_x11_window_get_type", gdk_x11_window_get_type);
        load_sym(gdk_handle, "gdk_x11_window_get_xid", gdk_x11_window_get_xid);

        ok = ok && require_sym(gtk_handle, "gtk_init_check", gtk_init_check, error);
        ok = ok && require_sym(gtk_handle, "gtk_container_add", gtk_container_add, error);
        ok = ok && require_sym(gtk_handle, "gtk_window_new", gtk_window_new, error);
        ok = ok && require_sym(gtk_handle, "gtk_overlay_new", gtk_overlay_new, error);
        ok = ok && require_sym(gtk_handle, "gtk_overlay_add_overlay", gtk_overlay_add_overlay, error);
        load_sym(gtk_handle, "gtk_overlay_set_overlay_pass_through", gtk_overlay_set_overlay_pass_through);
        ok = ok && require_sym(gtk_handle, "gtk_drawing_area_new", gtk_drawing_area_new, error);
        ok = ok && require_sym(gtk_handle, "gtk_window_set_title", gtk_window_set_title, error);
        ok = ok && require_sym(gtk_handle, "gtk_window_set_decorated", gtk_window_set_decorated, error);
        ok = ok && require_sym(gtk_handle, "gtk_window_set_resizable", gtk_window_set_resizable, error);
        ok = ok && require_sym(gtk_handle, "gtk_window_set_default_size", gtk_window_set_default_size, error);
        ok = ok && require_sym(gtk_handle, "gtk_window_resize", gtk_window_resize, error);
        ok = ok && require_sym(gtk_handle, "gtk_window_move", gtk_window_move, error);
        ok = ok && require_sym(gtk_handle, "gtk_window_set_keep_above", gtk_window_set_keep_above, error);
        ok = ok && require_sym(gtk_handle, "gtk_window_stick", gtk_window_stick, error);
        ok = ok && require_sym(gtk_handle, "gtk_window_set_skip_taskbar_hint", gtk_window_set_skip_taskbar_hint, error);
        ok = ok && require_sym(gtk_handle, "gtk_window_set_skip_pager_hint", gtk_window_set_skip_pager_hint, error);
        ok = ok && require_sym(gtk_handle, "gtk_window_set_accept_focus", gtk_window_set_accept_focus, error);
        ok = ok && require_sym(gtk_handle, "gtk_window_set_focus_on_map", gtk_window_set_focus_on_map, error);
        ok = ok && require_sym(gtk_handle, "gtk_window_fullscreen", gtk_window_fullscreen, error);
        ok = ok && require_sym(gtk_handle, "gtk_window_fullscreen_on_monitor", gtk_window_fullscreen_on_monitor, error);
        ok = ok && require_sym(gtk_handle, "gtk_window_present", gtk_window_present, error);
        load_sym(gtk_handle, "gtk_window_is_active", gtk_window_is_active);
        ok = ok && require_sym(gtk_handle, "gtk_widget_set_app_paintable", gtk_widget_set_app_paintable, error);
        ok = ok && require_sym(gtk_handle, "gtk_widget_get_screen", gtk_widget_get_screen, error);
        ok = ok && require_sym(gtk_handle, "gtk_widget_set_visual", gtk_widget_set_visual, error);
        ok = ok && require_sym(gtk_handle, "gtk_widget_realize", gtk_widget_realize, error);
        ok = ok && require_sym(gtk_handle, "gtk_widget_get_window", gtk_widget_get_window, error);
        ok = ok && require_sym(gtk_handle, "gtk_widget_show", gtk_widget_show, error);
        ok = ok && require_sym(gtk_handle, "gtk_widget_show_all", gtk_widget_show_all, error);
        ok = ok && require_sym(gtk_handle, "gtk_widget_hide", gtk_widget_hide, error);
        ok = ok && require_sym(gtk_handle, "gtk_widget_get_visible", gtk_widget_get_visible, error);
        ok = ok && require_sym(gtk_handle, "gtk_widget_get_allocated_width", gtk_widget_get_allocated_width, error);
        ok = ok && require_sym(gtk_handle, "gtk_widget_get_allocated_height", gtk_widget_get_allocated_height, error);
        ok = ok && require_sym(gtk_handle, "gtk_widget_destroy", gtk_widget_destroy, error);
        ok = ok && require_sym(gtk_handle, "gtk_widget_set_size_request", gtk_widget_set_size_request, error);
        ok = ok && require_sym(gtk_handle, "gtk_widget_add_events", gtk_widget_add_events, error);
        ok = ok && require_sym(gtk_handle, "gtk_widget_queue_draw", gtk_widget_queue_draw, error);
        load_sym(gtk_handle, "gtk_widget_queue_draw_area", gtk_widget_queue_draw_area);
        load_sym(gtk_handle, "gtk_widget_queue_resize", gtk_widget_queue_resize);
        load_sym(gtk_handle, "gtk_widget_add_tick_callback", gtk_widget_add_tick_callback);
        load_sym(gtk_handle, "gtk_widget_remove_tick_callback", gtk_widget_remove_tick_callback);
        ok = ok && require_sym(gtk_handle, "gtk_widget_input_shape_combine_region",
                               gtk_widget_input_shape_combine_region, error);
        ok = ok && require_sym(gtk_handle, "gtk_main", gtk_main, error);
        ok = ok && require_sym(gtk_handle, "gtk_main_quit", gtk_main_quit, error);

        ok = ok && require_sym(webkit_handle, "webkit_user_content_manager_new",
                               webkit_user_content_manager_new, error);
        ok = ok && require_sym(webkit_handle, "webkit_web_view_new_with_user_content_manager",
                               webkit_web_view_new_with_user_content_manager, error);
        ok = ok && require_sym(webkit_handle, "webkit_web_view_new", webkit_web_view_new, error);
        ok = ok && require_sym(webkit_handle, "webkit_web_view_load_uri", webkit_web_view_load_uri, error);
        ok = ok && require_sym(webkit_handle, "webkit_web_view_load_html", webkit_web_view_load_html, error);
        ok = ok && require_sym(webkit_handle, "webkit_web_view_get_uri", webkit_web_view_get_uri, error);
        ok = ok && require_sym(webkit_handle, "webkit_web_view_get_title", webkit_web_view_get_title, error);
        ok = ok && require_sym(webkit_handle, "webkit_web_view_set_background_color",
                               webkit_web_view_set_background_color, error);
        ok = ok && require_sym(webkit_handle, "webkit_web_view_get_user_content_manager",
                               webkit_web_view_get_user_content_manager, error);
        ok = ok && require_sym(webkit_handle, "webkit_web_view_run_javascript", webkit_web_view_run_javascript, error);
        load_sym(webkit_handle, "webkit_web_view_run_javascript_finish", webkit_web_view_run_javascript_finish);
        load_sym(webkit_handle, "webkit_javascript_result_unref", webkit_javascript_result_unref);
        load_sym(webkit_handle, "webkit_web_view_evaluate_javascript", webkit_web_view_evaluate_javascript);
        load_sym(webkit_handle, "webkit_web_view_evaluate_javascript_finish",
                 webkit_web_view_evaluate_javascript_finish);
        load_sym(webkit_handle, "webkit_web_view_call_async_javascript_function",
                 webkit_web_view_call_async_javascript_function);
        load_sym(webkit_handle, "webkit_web_view_call_async_javascript_function_finish",
                 webkit_web_view_call_async_javascript_function_finish);
        ok = ok && require_sym(webkit_handle, "webkit_user_content_manager_add_script",
                               webkit_user_content_manager_add_script, error);
        ok = ok && require_sym(webkit_handle, "webkit_user_script_new", webkit_user_script_new, error);
        ok = ok && require_sym(webkit_handle, "webkit_user_script_unref", webkit_user_script_unref, error);
        ok = ok && require_sym(webkit_handle, "webkit_user_content_manager_add_style_sheet",
                               webkit_user_content_manager_add_style_sheet, error);
        ok = ok && require_sym(webkit_handle, "webkit_user_style_sheet_new", webkit_user_style_sheet_new, error);
        ok = ok && require_sym(webkit_handle, "webkit_user_style_sheet_unref", webkit_user_style_sheet_unref, error);
        ok = ok && require_sym(webkit_handle, "webkit_network_error_quark", webkit_network_error_quark, error);

        if (!ok) {
            return false;
        }

        // Optional low-resource WebKit2GTK tuning symbols.
        load_sym(webkit_handle, "webkit_web_context_get_default", webkit_web_context_get_default);
        load_sym(webkit_handle, "webkit_web_context_set_cache_model", webkit_web_context_set_cache_model);
        load_sym(webkit_handle, "webkit_web_context_set_process_model", webkit_web_context_set_process_model);
        load_sym(webkit_handle, "webkit_web_context_get_website_data_manager",
                 webkit_web_context_get_website_data_manager);
        load_sym(webkit_handle, "webkit_website_data_manager_set_memory_pressure_settings",
                 webkit_website_data_manager_set_memory_pressure_settings);
        load_sym(webkit_handle, "webkit_memory_pressure_settings_new", webkit_memory_pressure_settings_new);
        load_sym(webkit_handle, "webkit_memory_pressure_settings_set_memory_limit",
                 webkit_memory_pressure_settings_set_memory_limit);
        load_sym(webkit_handle, "webkit_memory_pressure_settings_set_conservative_threshold",
                 webkit_memory_pressure_settings_set_conservative_threshold);
        load_sym(webkit_handle, "webkit_memory_pressure_settings_set_strict_threshold",
                 webkit_memory_pressure_settings_set_strict_threshold);
        load_sym(webkit_handle, "webkit_memory_pressure_settings_set_kill_threshold",
                 webkit_memory_pressure_settings_set_kill_threshold);
        load_sym(webkit_handle, "webkit_memory_pressure_settings_set_poll_interval",
                 webkit_memory_pressure_settings_set_poll_interval);
        load_sym(webkit_handle, "webkit_memory_pressure_settings_free", webkit_memory_pressure_settings_free);
        load_sym(webkit_handle, "webkit_web_view_get_settings", webkit_web_view_get_settings);
        load_sym(webkit_handle, "webkit_settings_set_enable_html5_local_storage",
                 webkit_settings_set_enable_html5_local_storage);
        load_sym(webkit_handle, "webkit_settings_set_enable_page_cache", webkit_settings_set_enable_page_cache);
        load_sym(webkit_handle, "webkit_settings_set_enable_offline_web_application_cache",
                 webkit_settings_set_enable_offline_web_application_cache);
        load_sym(webkit_handle, "webkit_settings_set_enable_html5_database", webkit_settings_set_enable_html5_database);
        load_sym(webkit_handle, "webkit_settings_set_enable_webgl", webkit_settings_set_enable_webgl);
        load_sym(webkit_handle, "webkit_settings_set_enable_webaudio", webkit_settings_set_enable_webaudio);
        load_sym(webkit_handle, "webkit_settings_set_enable_media", webkit_settings_set_enable_media);
        load_sym(webkit_handle, "webkit_settings_set_enable_media_stream", webkit_settings_set_enable_media_stream);
        load_sym(webkit_handle, "webkit_settings_set_enable_mediasource", webkit_settings_set_enable_mediasource);
        load_sym(webkit_handle, "webkit_settings_set_enable_webrtc", webkit_settings_set_enable_webrtc);
        load_sym(webkit_handle, "webkit_settings_set_enable_dns_prefetching",
                 webkit_settings_set_enable_dns_prefetching);
        load_sym(webkit_handle, "webkit_settings_set_enable_hyperlink_auditing",
                 webkit_settings_set_enable_hyperlink_auditing);
        load_sym(webkit_handle, "webkit_settings_set_enable_smooth_scrolling",
                 webkit_settings_set_enable_smooth_scrolling);
        load_sym(webkit_handle, "webkit_settings_set_enable_developer_extras",
                 webkit_settings_set_enable_developer_extras);
        load_sym(webkit_handle, "webkit_settings_set_enable_write_console_messages_to_stdout",
                 webkit_settings_set_enable_write_console_messages_to_stdout);
        load_sym(webkit_handle, "webkit_settings_set_enable_back_forward_navigation_gestures",
                 webkit_settings_set_enable_back_forward_navigation_gestures);
        load_sym(webkit_handle, "webkit_settings_set_enable_java", webkit_settings_set_enable_java);
        load_sym(webkit_handle, "webkit_settings_set_enable_plugins", webkit_settings_set_enable_plugins);

        return true;
    }

    bool resolve_layer_shell() {
        if (!layer_shell_handle) {
            return false;
        }
        bool ok = true;
        ok = ok && load_sym(layer_shell_handle, "gtk_layer_is_supported", gtk_layer_is_supported);
        ok = ok && load_sym(layer_shell_handle, "gtk_layer_init_for_window", gtk_layer_init_for_window);
        ok = ok && load_sym(layer_shell_handle, "gtk_layer_set_layer", gtk_layer_set_layer);
        ok = ok && load_sym(layer_shell_handle, "gtk_layer_set_namespace", gtk_layer_set_namespace);
        ok = ok && load_sym(layer_shell_handle, "gtk_layer_set_monitor", gtk_layer_set_monitor);
        ok = ok && load_sym(layer_shell_handle, "gtk_layer_set_anchor", gtk_layer_set_anchor);
        ok = ok && load_sym(layer_shell_handle, "gtk_layer_set_margin", gtk_layer_set_margin);
        ok = ok && load_sym(layer_shell_handle, "gtk_layer_set_exclusive_zone", gtk_layer_set_exclusive_zone);
        load_sym(layer_shell_handle, "gtk_layer_set_keyboard_mode", gtk_layer_set_keyboard_mode);
        load_sym(layer_shell_handle, "gtk_layer_set_keyboard_interactivity", gtk_layer_set_keyboard_interactivity);
        return ok;
    }

    bool resolve_x11() {
        if (!x11_handle) {
            x11_handle = open_first({"libX11.so.6", "libX11.so"}, RTLD_LAZY | RTLD_GLOBAL);
        }
        if (!x11_handle) {
            return false;
        }
        bool ok = true;
        load_sym(x11_handle, "XInitThreads", XInitThreads);
        ok = ok && load_sym(x11_handle, "XOpenDisplay", XOpenDisplay);
        ok = ok && load_sym(x11_handle, "XCloseDisplay", XCloseDisplay);
        ok = ok && load_sym(x11_handle, "XDefaultRootWindow", XDefaultRootWindow);
        ok = ok && load_sym(x11_handle, "XConnectionNumber", XConnectionNumber);
        ok = ok && load_sym(x11_handle, "XPending", XPending);
        ok = ok && load_sym(x11_handle, "XNextEvent", XNextEvent);
        ok = ok && load_sym(x11_handle, "XFlush", XFlush);
        ok = ok && load_sym(x11_handle, "XSync", XSync);
        ok = ok && load_sym(x11_handle, "XInternAtom", XInternAtom);
        ok = ok && load_sym(x11_handle, "XChangeProperty", XChangeProperty);
        ok = ok && load_sym(x11_handle, "XSendEvent", XSendEvent);
        ok = ok && load_sym(x11_handle, "XRaiseWindow", XRaiseWindow);
        ok = ok && load_sym(x11_handle, "XStringToKeysym", XStringToKeysym);
        ok = ok && load_sym(x11_handle, "XKeysymToKeycode", XKeysymToKeycode);
        ok = ok && load_sym(x11_handle, "XGrabKey", XGrabKey);
        ok = ok && load_sym(x11_handle, "XUngrabKey", XUngrabKey);
        ok = ok && load_sym(x11_handle, "XSetErrorHandler", XSetErrorHandler);
        ok = ok && load_sym(x11_handle, "XGetErrorText", XGetErrorText);

        xext_handle = open_first({"libXext.so.6", "libXext.so"}, RTLD_LAZY | RTLD_GLOBAL);
        if (xext_handle) {
            load_sym(xext_handle, "XShapeQueryExtension", XShapeQueryExtension);
            load_sym(xext_handle, "XShapeCombineRectangles", XShapeCombineRectangles);
            load_sym(xext_handle, "XShapeCombineMask", XShapeCombineMask);
        }
        return ok;
    }
};

}  // namespace sladar::overlay
