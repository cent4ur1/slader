// Sladar native overlay shell: Wayland & X11 transparent, resizable, low-resource
// GTK3/WebKit2GTK host for the Sladar web UI. All radar data still comes from the
// loopback HTTP/SSE API.
#include "control_ipc.h"
#include "options.h"
#include "runtime_libs.h"
#include "wayland_backend.h"
#include "x11_backend.h"

#include <algorithm>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>

namespace sladar::overlay {
namespace {

constexpr int gtk_window_toplevel = 0;
constexpr int gtk_orientation_horizontal = 0;
constexpr int gtk_align_end = 2;
constexpr int gtk_align_center = 3;
constexpr unsigned int gtk_style_provider_priority_application = 600;
constexpr int gdk_window_type_hint_utility = 5;
constexpr int gdk_button_press = 4;
constexpr int gdk_double_button_press = 5;
constexpr int gdk_button_release = 7;
constexpr unsigned int gdk_key_f11 = 0xFFC8U;
constexpr int gdk_event_mask_interactive = (1 << 2) | (1 << 8) | (1 << 9) | (1 << 10) | (1 << 13);
constexpr int cairo_operator_clear = 0;
constexpr int glib_io_in = 1;

constexpr int webkit_cache_model_document_viewer = 0;
constexpr int webkit_process_model_shared_secondary = 0;
constexpr int webkit_inject_top_frame = 1;
constexpr int webkit_script_at_document_start = 0;
constexpr int webkit_style_level_user = 0;
constexpr int webkit_load_finished = 3;
constexpr int webkit_network_error_cancelled = 302;
constexpr int webkit_process_crashed = 0;
constexpr int webkit_process_oom = 1;

constexpr unsigned int retry_delay_ms = 2000;
constexpr unsigned int crash_reload_delay_ms = 1000;

enum class active_backend {
    wayland_layer_shell,
    wayland_toplevel,
    x11,
};

const char* backend_label(active_backend backend) {
    switch (backend) {
        case active_backend::wayland_layer_shell:
            return "Wayland (layer-shell)";
        case active_backend::wayland_toplevel:
            return "Wayland (toplevel)";
        case active_backend::x11:
            return "X11";
    }
    return "unknown";
}

constexpr const char* gtk_hud_css = R"css(
.sladar-hud {
  background-color: rgba(23, 26, 32, 0.92);
  border: 1px solid #2e343f;
  border-radius: 999px;
  padding: 3px 6px;
}
.sladar-hud-grip {
  color: #a3acba;
  font-size: 12px;
  font-weight: 600;
  padding: 2px 8px;
}
.sladar-hud-btn {
  background-image: none;
  background-color: #1e222a;
  color: #eef1f6;
  border: 1px solid #2e343f;
  border-radius: 999px;
  padding: 2px 10px;
  min-height: 24px;
  font-size: 12px;
  font-weight: 600;
}
.sladar-hud-btn:hover {
  background-color: #2a303b;
  border-color: #63edc1;
  color: #63edc1;
}
.sladar-hud-accent {
  border-color: #63edc1;
  color: #63edc1;
}
)css";

constexpr const char* web_overlay_stylesheet = R"css(
html {
  background: transparent !important;
}
html.sladar-overlay-hide-controls.sladar-overlay-passthrough .topbar,
html.sladar-overlay-hide-controls.sladar-overlay-passthrough #map-controls {
  opacity: 0 !important;
  pointer-events: none !important;
}
html.sladar-overlay-interactive::after {
  content: "";
  position: fixed;
  inset: 0;
  border: 2px solid rgba(99, 237, 193, 0.55);
  box-shadow: inset 0 0 0 1px rgba(16, 18, 22, 0.6);
  pointer-events: none;
  z-index: 2147483646;
}
#sladar-overlay-toast {
  position: fixed;
  left: 50%;
  bottom: 18px;
  transform: translateX(-50%);
  z-index: 2147483647;
  padding: 5px 12px;
  border-radius: 999px;
  border: 1px solid #2e343f;
  background: rgba(23, 26, 32, 0.92);
  color: #eef1f6;
  font: 600 12px/1.3 system-ui, sans-serif;
  pointer-events: none;
  opacity: 0;
  transition: opacity 160ms ease-out;
  white-space: nowrap;
}
#sladar-overlay-toast.is-visible {
  opacity: 1;
}
@media (prefers-reduced-motion: reduce) {
  #sladar-overlay-toast {
    transition: none;
  }
}
)css";

std::string build_init_script(bool click_through, std::string_view hint_text, bool hide_controls) {
    const std::string escaped_hint = escape_js_string(hint_text);
    const std::string passthrough = click_through ? "true" : "false";
    const std::string hide = hide_controls ? "true" : "false";

    return R"js(
(() => {
  try {
    const key = 'sladar.settings.v1';
    const data = JSON.parse(localStorage.getItem(key) || 'null');
    const settings = data && data.version === 1 && data.settings && typeof data.settings === 'object'
      ? data.settings : null;
    if (!settings || settings.transparentBackground !== true) {
      const next = settings ? { ...settings, transparentBackground: true } : { transparentBackground: true };
      localStorage.setItem(key, JSON.stringify({ version: 1, settings: next }));
    }
  } catch (_) { /* storage is optional */ }

  let toastTimer = 0;
  window.__sladarOverlaySetMode = (passthrough, hint, hideControls, announce) => {
    const root = document.documentElement;
    if (root) {
      root.classList.toggle('sladar-overlay-passthrough', Boolean(passthrough));
      root.classList.toggle('sladar-overlay-interactive', !passthrough);
      root.classList.toggle('sladar-overlay-hide-controls', Boolean(hideControls));
    }
    if (!document.body) return;
    let toast = document.getElementById('sladar-overlay-toast');
    if (!toast) {
      toast = document.createElement('div');
      toast.id = 'sladar-overlay-toast';
      toast.setAttribute('role', 'status');
      toast.setAttribute('aria-live', 'polite');
      document.body.appendChild(toast);
    }
    clearTimeout(toastTimer);
    if (passthrough && announce) {
      toast.textContent = 'Click-through on · ' + hint;
      toast.className = 'is-visible';
      toastTimer = setTimeout(() => { toast.className = ''; }, 1500);
    } else {
      toast.className = '';
    }
  };

  const applyInitial = () => {
    window.__sladarOverlaySetMode()js" +
           passthrough + ", '" + escaped_hint + "', " + hide + R"js(, false);
  };
  if (document.readyState === 'loading') {
    document.addEventListener('DOMContentLoaded', applyInitial, { once: true });
  } else {
    applyInitial();
  }
})();
)js";
}

std::string build_mode_sync_script(bool passthrough, std::string_view hint_text, bool hide_controls, bool announce) {
    return "if (typeof window.__sladarOverlaySetMode === 'function') { window.__sladarOverlaySetMode(" +
           std::string{passthrough ? "true" : "false"} + ", '" + escape_js_string(hint_text) + "', " +
           std::string{hide_controls ? "true" : "false"} + ", " + std::string{announce ? "true" : "false"} + "); }";
}

std::string build_waiting_html(std::string_view url, std::string_view detail) {
    const std::string escaped_url = escape_html(url);
    const std::string escaped_detail = escape_html(detail);
    return R"html(<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<style>
  html, body {
    margin: 0;
    width: 100%;
    height: 100%;
    overflow: hidden;
    background: transparent !important;
    font: 12px/1.4 system-ui, sans-serif;
  }
  .wait-pill {
    position: fixed;
    right: 18px;
    bottom: 18px;
    display: inline-flex;
    align-items: center;
    gap: 8px;
    max-width: min(56ch, calc(100vw - 36px));
    padding: 7px 12px;
    border-radius: 8px;
    border: 1px solid #2e343f;
    background: rgba(23, 26, 32, 0.92);
    color: #eef1f6;
    pointer-events: none;
    overflow-wrap: anywhere;
  }
  .wait-dot {
    width: 7px;
    height: 7px;
    border-radius: 50%;
    background: #f0b56b;
    flex: none;
  }
  .wait-detail {
    color: #a3acba;
  }
</style>
</head>
<body>
  <div class="wait-pill" role="status">
    <span class="wait-dot"></span>
    <span>Waiting for Sladar at )html" +
           escaped_url + R"html(<span class="wait-detail"> · )html" + escaped_detail + R"html(</span></span>
  </div>
</body>
</html>)html";
}

template <typename F>
void connect_signal(const runtime_libs& libs, void* instance, const char* signal, F handler, void* data = nullptr) {
    libs.g_signal_connect_data(instance, signal, reinterpret_cast<GCallback>(handler), data, nullptr, 0);
}

struct overlay_state {
    runtime_libs libs;
    overlay_options options;
    active_backend backend{active_backend::x11};
    bool fullscreen{true};
    bool click_through{true};
    bool hide_controls{false};
    bool main_loop_running{false};
    bool quitting{false};
    bool xshape_available{false};
    bool showing_waiting_page{false};

    void* gdk_display{nullptr};
    void* screen{nullptr};
    void* monitor{nullptr};
    int monitor_index{-1};
    GdkRectangle monitor_rect{0, 0, 1920, 1080};
    geometry_spec floating_rect{default_window_width, default_window_height, 0, 0};

    void* window{nullptr};
    void* view{nullptr};
    void* hud_bar{nullptr};
    void* mode_button{nullptr};
    Display* xdisplay{nullptr};
    Window xid{0};

    resize_edge hovered_edge{resize_edge::none};
    layer_drag_state layer_drag;

    control_server ipc;
    unsigned int ipc_source_id{0};
    unsigned int retry_source_id{0};
    unsigned int sigint_source_id{0};
    unsigned int sigterm_source_id{0};
    unsigned int sigusr1_source_id{0};
    unsigned int sigusr2_source_id{0};

    std::string toggle_hint;
    std::string last_load_error;
};

void cancel_source(overlay_state& state, unsigned int& source_id) {
    if (source_id != 0) {
        state.libs.g_source_remove(source_id);
        source_id = 0;
    }
}

void apply_rgba_visual(const runtime_libs& libs, void* window) {
    void* screen = libs.gtk_widget_get_screen(window);
    if (!screen) {
        return;
    }
    if (void* visual = libs.gdk_screen_get_rgba_visual(screen)) {
        libs.gtk_widget_set_visual(window, visual);
    } else {
        std::fprintf(stderr, "Sladar overlay: no ARGB visual available; transparent pixels may be opaque\n");
    }
}

void configure_low_resource_webkit(const runtime_libs& libs, void* view, unsigned int memory_limit_mb) {
    if (libs.webkit_web_context_get_default) {
        if (void* context = libs.webkit_web_context_get_default()) {
            if (libs.webkit_web_context_set_cache_model) {
                libs.webkit_web_context_set_cache_model(context, webkit_cache_model_document_viewer);
            }
            if (libs.webkit_web_context_set_process_model) {
                libs.webkit_web_context_set_process_model(context, webkit_process_model_shared_secondary);
            }
            if (libs.webkit_web_context_set_favicon_database_directory) {
                libs.webkit_web_context_set_favicon_database_directory(context, nullptr);
            }
            if (memory_limit_mb > 0 && libs.webkit_web_context_get_website_data_manager &&
                libs.webkit_website_data_manager_set_memory_pressure_settings &&
                libs.webkit_memory_pressure_settings_new && libs.webkit_memory_pressure_settings_set_memory_limit &&
                libs.webkit_memory_pressure_settings_free) {
                if (void* data_manager = libs.webkit_web_context_get_website_data_manager(context)) {
                    if (void* pressure = libs.webkit_memory_pressure_settings_new()) {
                        libs.webkit_memory_pressure_settings_set_memory_limit(pressure, memory_limit_mb);
                        libs.webkit_website_data_manager_set_memory_pressure_settings(data_manager, pressure);
                        libs.webkit_memory_pressure_settings_free(pressure);
                    }
                }
            }
        }
    }

    if (!view || !libs.webkit_web_view_get_settings) {
        return;
    }
    void* settings = libs.webkit_web_view_get_settings(view);
    if (!settings) {
        return;
    }
    auto disable = [&](void (*setter)(void*, int)) {
        if (setter) {
            setter(settings, 0);
        }
    };
    disable(libs.webkit_settings_set_enable_page_cache);
    disable(libs.webkit_settings_set_enable_offline_web_application_cache);
    disable(libs.webkit_settings_set_enable_html5_database);
    disable(libs.webkit_settings_set_enable_webgl);
    disable(libs.webkit_settings_set_enable_webaudio);
    disable(libs.webkit_settings_set_enable_media);
    disable(libs.webkit_settings_set_enable_media_stream);
    disable(libs.webkit_settings_set_enable_mediasource);
    disable(libs.webkit_settings_set_enable_webrtc);
    disable(libs.webkit_settings_set_enable_dns_prefetching);
    disable(libs.webkit_settings_set_enable_hyperlink_auditing);
    disable(libs.webkit_settings_set_enable_smooth_scrolling);
    disable(libs.webkit_settings_set_enable_developer_extras);
    disable(libs.webkit_settings_set_enable_write_console_messages_to_stdout);
    disable(libs.webkit_settings_set_enable_back_forward_navigation_gestures);
    disable(libs.webkit_settings_set_enable_site_specific_quirks);
    disable(libs.webkit_settings_set_enable_java);
    disable(libs.webkit_settings_set_enable_plugins);
}

void set_view_cursor(overlay_state& state, resize_edge edge) {
    if (edge == state.hovered_edge || !state.view || !state.gdk_display) {
        return;
    }
    state.hovered_edge = edge;
    void* view_win = state.libs.gtk_widget_get_window(state.view);
    if (!view_win) {
        return;
    }
    if (edge == resize_edge::none) {
        state.libs.gdk_window_set_cursor(view_win, nullptr);
        return;
    }
    void* cursor = state.libs.gdk_cursor_new_from_name(state.gdk_display, cursor_name_for_edge(edge));
    state.libs.gdk_window_set_cursor(view_win, cursor);
    if (cursor) {
        state.libs.g_object_unref(cursor);
    }
}

void apply_input_shape(const overlay_state& state) {
    if (!state.window) {
        return;
    }
    const runtime_libs& libs = state.libs;
    void* win_gdk = libs.gtk_widget_get_window(state.window);
    void* view_gdk = state.view ? libs.gtk_widget_get_window(state.view) : nullptr;

    if (state.click_through) {
        void* empty_region = libs.cairo_region_create();
        libs.gtk_widget_input_shape_combine_region(state.window, empty_region);
        if (state.view) {
            libs.gtk_widget_input_shape_combine_region(state.view, empty_region);
        }
        if (win_gdk) {
            libs.gdk_window_input_shape_combine_region(win_gdk, empty_region, 0, 0);
        }
        if (view_gdk && view_gdk != win_gdk) {
            libs.gdk_window_input_shape_combine_region(view_gdk, empty_region, 0, 0);
        }
        libs.cairo_region_destroy(empty_region);
    } else {
        libs.gtk_widget_input_shape_combine_region(state.window, nullptr);
        if (state.view) {
            libs.gtk_widget_input_shape_combine_region(state.view, nullptr);
        }
        if (win_gdk) {
            libs.gdk_window_input_shape_combine_region(win_gdk, nullptr, 0, 0);
        }
        if (view_gdk && view_gdk != win_gdk) {
            libs.gdk_window_input_shape_combine_region(view_gdk, nullptr, 0, 0);
        }
    }

    if (state.backend == active_backend::x11) {
        x11_apply_xshape_input(libs, state.xdisplay, state.xid, state.xshape_available, state.click_through);
    }
}

void sync_page_mode(const overlay_state& state, bool announce) {
    if (!state.view || state.quitting) {
        return;
    }
    const std::string js =
        build_mode_sync_script(state.click_through, state.toggle_hint, state.hide_controls, announce);
    state.libs.webkit_web_view_run_javascript(state.view, js.c_str(), nullptr, nullptr, nullptr);
}

void update_mode_button_label(const overlay_state& state) {
    if (state.mode_button) {
        state.libs.gtk_button_set_label(state.mode_button, state.fullscreen ? "Window" : "Full");
    }
}

void apply_window_geometry_mode(overlay_state& state) {
    if (!state.window || state.quitting) {
        return;
    }
    const runtime_libs& libs = state.libs;
    update_mode_button_label(state);

    if (state.backend == active_backend::wayland_layer_shell) {
        wayland_layer_apply_geometry(libs, state.window, state.fullscreen, state.floating_rect);
        return;
    }

    if (state.fullscreen) {
        libs.gtk_window_set_decorated(state.window, 0);
        libs.gtk_window_move(state.window, state.monitor_rect.x, state.monitor_rect.y);
        libs.gtk_window_resize(state.window, state.monitor_rect.width, state.monitor_rect.height);
        if (state.screen && state.monitor_index >= 0) {
            libs.gtk_window_fullscreen_on_monitor(state.window, state.screen, state.monitor_index);
        } else {
            libs.gtk_window_fullscreen(state.window);
        }
    } else {
        libs.gtk_window_unfullscreen(state.window);
        libs.gtk_window_set_decorated(state.window, state.options.decorated ? 1 : 0);
        libs.gtk_window_resize(state.window, state.floating_rect.width, state.floating_rect.height);
        if (state.backend == active_backend::x11) {
            libs.gtk_window_move(state.window, state.floating_rect.x, state.floating_rect.y);
        }
    }
}

void capture_current_floating_rect(overlay_state& state) {
    if (!state.window || state.fullscreen) {
        return;
    }
    if (state.backend == active_backend::wayland_layer_shell) {
        return;
    }
    int w = 0;
    int h = 0;
    state.libs.gtk_window_get_size(state.window, &w, &h);
    if (w >= min_window_width && h >= min_window_height) {
        state.floating_rect.width = w;
        state.floating_rect.height = h;
    }
    if (state.backend == active_backend::x11) {
        int x = 0;
        int y = 0;
        state.libs.gtk_window_get_position(state.window, &x, &y);
        state.floating_rect.x = x;
        state.floating_rect.y = y;
    }
}

void set_fullscreen(overlay_state& state, bool fullscreen) {
    if (state.fullscreen == fullscreen) {
        return;
    }
    if (!state.fullscreen) {
        capture_current_floating_rect(state);
    }
    state.fullscreen = fullscreen;
    apply_window_geometry_mode(state);
    apply_input_shape(state);
    if (state.backend == active_backend::x11) {
        x11_assert_above_stacking(state.libs, state.xdisplay, state.xid);
    }
}

void apply_interaction_mode(overlay_state& state, bool announce) {
    if (!state.window || state.quitting) {
        return;
    }
    const runtime_libs& libs = state.libs;
    state.layer_drag.active = false;
    set_view_cursor(state, resize_edge::none);

    if (state.hud_bar) {
        if (state.click_through) {
            libs.gtk_widget_hide(state.hud_bar);
        } else {
            libs.gtk_widget_show_all(state.hud_bar);
        }
    }

    const int interactive = state.click_through ? 0 : 1;
    if (state.backend == active_backend::wayland_layer_shell) {
        wayland_layer_set_interactive(libs, state.window, !state.click_through);
    } else {
        libs.gtk_window_set_accept_focus(state.window, interactive);
        libs.gtk_window_set_focus_on_map(state.window, interactive);
    }

    apply_input_shape(state);

    if (!state.click_through) {
        if (state.backend != active_backend::wayland_layer_shell) {
            libs.gtk_window_present(state.window);
        }
    } else if (state.backend == active_backend::x11) {
        libs.gtk_window_set_keep_above(state.window, 1);
        x11_assert_above_stacking(libs, state.xdisplay, state.xid);
    }

    sync_page_mode(state, announce);
}

void set_click_through(overlay_state& state, bool passthrough, bool announce) {
    if (state.quitting || !state.window) {
        return;
    }
    state.click_through = passthrough;
    apply_interaction_mode(state, announce);
    std::fprintf(stderr, "Sladar overlay: click-through %s\n", state.click_through ? "on" : "off");
}

void request_shutdown(overlay_state& state) {
    if (state.quitting) {
        return;
    }
    state.quitting = true;
    cancel_source(state, state.retry_source_id);
    if (state.window) {
        state.libs.gtk_widget_destroy(state.window);
    } else if (state.main_loop_running) {
        state.main_loop_running = false;
        state.libs.gtk_main_quit();
    }
}

void handle_remote_command(overlay_state& state, remote_command cmd) {
    switch (cmd) {
        case remote_command::toggle_click_through:
            set_click_through(state, !state.click_through, true);
            break;
        case remote_command::set_passthrough:
            set_click_through(state, true, true);
            break;
        case remote_command::set_interactive:
            set_click_through(state, false, true);
            break;
        case remote_command::toggle_controls:
            state.hide_controls = !state.hide_controls;
            sync_page_mode(state, false);
            std::fprintf(stderr, "Sladar overlay: hide-controls %s\n", state.hide_controls ? "on" : "off");
            break;
        case remote_command::toggle_fullscreen:
            set_fullscreen(state, !state.fullscreen);
            std::fprintf(stderr, "Sladar overlay: mode %s\n", state.fullscreen ? "fullscreen" : "windowed");
            break;
        case remote_command::reload:
            if (state.view && !state.quitting) {
                state.showing_waiting_page = false;
                state.libs.webkit_web_view_load_uri(state.view, state.options.url.c_str());
            }
            break;
        case remote_command::quit:
            request_shutdown(state);
            break;
        case remote_command::none:
            break;
    }
}

void begin_window_move(overlay_state& state, const GdkEventButton* event) {
    if (!event || state.click_through || !state.window) {
        return;
    }
    if (state.fullscreen) {
        if (state.backend == active_backend::wayland_layer_shell) {
            state.floating_rect = geometry_spec{state.monitor_rect.width, state.monitor_rect.height, 0, 0};
        }
        set_fullscreen(state, false);
    }
    if (state.backend == active_backend::wayland_layer_shell) {
        state.layer_drag = layer_drag_state{true, true, resize_edge::none, event->x, event->y, 0.0, 0.0};
    } else {
        state.libs.gtk_window_begin_move_drag(state.window, static_cast<int>(event->button),
                                              static_cast<int>(event->x_root), static_cast<int>(event->y_root),
                                              event->time);
    }
}

void begin_window_resize(overlay_state& state, resize_edge edge, const GdkEventButton* event) {
    if (!event || edge == resize_edge::none || state.click_through || !state.window) {
        return;
    }
    const int current_w = state.libs.gtk_widget_get_allocated_width(state.window);
    const int current_h = state.libs.gtk_widget_get_allocated_height(state.window);
    if (state.fullscreen) {
        if (current_w >= min_window_width && current_h >= min_window_height) {
            const int origin_x = state.backend == active_backend::wayland_layer_shell ? 0 : state.monitor_rect.x;
            const int origin_y = state.backend == active_backend::wayland_layer_shell ? 0 : state.monitor_rect.y;
            state.floating_rect = geometry_spec{current_w, current_h, origin_x, origin_y};
        }
        set_fullscreen(state, false);
    }
    if (state.backend == active_backend::wayland_layer_shell) {
        state.layer_drag = layer_drag_state{true,
                                            false,
                                            edge,
                                            event->x,
                                            event->y,
                                            static_cast<double>(state.floating_rect.width) - event->x,
                                            static_cast<double>(state.floating_rect.height) - event->y};
    } else {
        state.libs.gtk_window_begin_resize_drag(state.window, static_cast<int>(edge), static_cast<int>(event->button),
                                                static_cast<int>(event->x_root), static_cast<int>(event->y_root),
                                                event->time);
    }
}

// GTK / GDK / WebKit / GLib callbacks

int on_window_draw(void*, void* cr, void* user_data) {
    const auto* state = static_cast<const overlay_state*>(user_data);
    if (!state) {
        return 0;
    }
    state->libs.cairo_save(cr);
    state->libs.cairo_set_source_rgba(cr, 0.0, 0.0, 0.0, 0.0);
    state->libs.cairo_set_operator(cr, cairo_operator_clear);
    state->libs.cairo_paint(cr);
    state->libs.cairo_restore(cr);
    return 0;
}

void on_screen_changed(void* widget, void*, void* user_data) {
    const auto* state = static_cast<const overlay_state*>(user_data);
    if (state) {
        apply_rgba_visual(state->libs, widget);
    }
}

void on_size_allocate(void*, void*, void* user_data) {
    auto* state = static_cast<overlay_state*>(user_data);
    if (!state || state->quitting) {
        return;
    }
    if (!state->fullscreen && state->backend != active_backend::wayland_layer_shell) {
        capture_current_floating_rect(*state);
    }
    if (state->click_through) {
        apply_input_shape(*state);
    }
}

void on_window_destroy(void*, void* user_data) {
    auto* state = static_cast<overlay_state*>(user_data);
    if (state) {
        state->quitting = true;
        cancel_source(*state, state->retry_source_id);
        state->window = nullptr;
        state->view = nullptr;
        state->hud_bar = nullptr;
        state->mode_button = nullptr;
        if (state->main_loop_running) {
            state->main_loop_running = false;
            state->libs.gtk_main_quit();
        }
    }
}

int on_window_key_press(void*, GdkEventKey* event, void* user_data) {
    auto* state = static_cast<overlay_state*>(user_data);
    if (!state || !event || state->click_through || state->quitting) {
        return 0;
    }
    if (event->keyval == gdk_key_f11) {
        set_fullscreen(*state, !state->fullscreen);
        return 1;
    }
    return 0;
}

int on_view_motion(void* widget, GdkEventMotion* event, void* user_data) {
    auto* state = static_cast<overlay_state*>(user_data);
    if (!state || !event || state->click_through || state->quitting) {
        return 0;
    }
    if (state->layer_drag.active && state->backend == active_backend::wayland_layer_shell) {
        const geometry_spec next = apply_layer_drag(state->floating_rect, state->layer_drag, event->x, event->y,
                                                    state->monitor_rect.width, state->monitor_rect.height);
        if (next != state->floating_rect) {
            state->floating_rect = next;
            wayland_layer_apply_geometry(state->libs, state->window, false, state->floating_rect);
        }
        return 1;
    }
    const int width = state->libs.gtk_widget_get_allocated_width(widget);
    const int height = state->libs.gtk_widget_get_allocated_height(widget);
    set_view_cursor(*state, hit_test_resize_edge(event->x, event->y, width, height));
    return 0;
}

int on_view_leave(void*, void*, void* user_data) {
    auto* state = static_cast<overlay_state*>(user_data);
    if (state && !state->layer_drag.active) {
        set_view_cursor(*state, resize_edge::none);
    }
    return 0;
}

int on_view_button_press(void* widget, GdkEventButton* event, void* user_data) {
    auto* state = static_cast<overlay_state*>(user_data);
    if (!state || !event || state->click_through || state->quitting) {
        return 0;
    }
    if (event->type != gdk_button_press || event->button != 1) {
        return 0;
    }
    if ((event->state & mod1_mask) != 0) {
        begin_window_move(*state, event);
        return 1;
    }
    const int width = state->libs.gtk_widget_get_allocated_width(widget);
    const int height = state->libs.gtk_widget_get_allocated_height(widget);
    const resize_edge edge = hit_test_resize_edge(event->x, event->y, width, height);
    if (edge != resize_edge::none) {
        begin_window_resize(*state, edge, event);
        return 1;
    }
    return 0;
}

int on_pointer_button_release(void*, GdkEventButton* event, void* user_data) {
    auto* state = static_cast<overlay_state*>(user_data);
    if (!state || !event || event->type != gdk_button_release) {
        return 0;
    }
    if (state->layer_drag.active) {
        state->layer_drag.active = false;
        return 1;
    }
    return 0;
}

int on_grip_button_press(void*, GdkEventButton* event, void* user_data) {
    auto* state = static_cast<overlay_state*>(user_data);
    if (!state || !event || state->click_through || state->quitting || event->button != 1) {
        return 0;
    }
    if (event->type == gdk_double_button_press) {
        set_fullscreen(*state, !state->fullscreen);
        return 1;
    }
    if (event->type == gdk_button_press) {
        begin_window_move(*state, event);
        return 1;
    }
    return 0;
}

int on_grip_motion(void*, GdkEventMotion* event, void* user_data) {
    auto* state = static_cast<overlay_state*>(user_data);
    if (!state || !event || !state->layer_drag.active || !state->layer_drag.moving ||
        state->backend != active_backend::wayland_layer_shell) {
        return 0;
    }
    const geometry_spec next = apply_layer_drag(state->floating_rect, state->layer_drag, event->x, event->y,
                                                state->monitor_rect.width, state->monitor_rect.height);
    if (next != state->floating_rect) {
        state->floating_rect = next;
        wayland_layer_apply_geometry(state->libs, state->window, false, state->floating_rect);
    }
    return 1;
}

void on_mode_button_clicked(void*, void* user_data) {
    if (auto* state = static_cast<overlay_state*>(user_data)) {
        set_fullscreen(*state, !state->fullscreen);
    }
}

void on_passthrough_button_clicked(void*, void* user_data) {
    if (auto* state = static_cast<overlay_state*>(user_data)) {
        set_click_through(*state, true, true);
    }
}

void on_close_button_clicked(void*, void* user_data) {
    if (auto* state = static_cast<overlay_state*>(user_data)) {
        request_shutdown(*state);
    }
}

int on_sigint(void* user_data) {
    if (auto* state = static_cast<overlay_state*>(user_data)) {
        state->sigint_source_id = 0;
        request_shutdown(*state);
    }
    return 0;
}

int on_sigterm(void* user_data) {
    if (auto* state = static_cast<overlay_state*>(user_data)) {
        state->sigterm_source_id = 0;
        request_shutdown(*state);
    }
    return 0;
}

int on_sigusr1(void* user_data) {
    if (auto* state = static_cast<overlay_state*>(user_data)) {
        handle_remote_command(*state, remote_command::toggle_click_through);
    }
    return 1;  // Keep receiving SIGUSR1.
}

int on_sigusr2(void* user_data) {
    if (auto* state = static_cast<overlay_state*>(user_data)) {
        handle_remote_command(*state, remote_command::toggle_controls);
    }
    return 1;  // Keep receiving SIGUSR2.
}

int on_control_socket_ready(int, int, void* user_data) {
    auto* state = static_cast<overlay_state*>(user_data);
    if (!state || state->quitting) {
        if (state) {
            state->ipc_source_id = 0;
        }
        return 0;
    }
    remote_command cmd = remote_command::none;
    for (int handled = 0; handled < 16 && state->ipc.accept_one(cmd); ++handled) {
        if (cmd != remote_command::none) {
            handle_remote_command(*state, cmd);
        }
        if (state->quitting) {
            state->ipc_source_id = 0;
            return 0;
        }
    }
    return 1;
}

int on_hotkey_toggle_idle(void* user_data) {
    if (auto* state = static_cast<overlay_state*>(user_data)) {
        handle_remote_command(*state, remote_command::toggle_click_through);
    }
    return 0;
}

int on_retry_load(void* user_data) {
    auto* state = static_cast<overlay_state*>(user_data);
    if (!state) {
        return 0;
    }
    state->retry_source_id = 0;
    if (state->quitting || !state->view) {
        return 0;
    }
    state->libs.webkit_web_view_load_uri(state->view, state->options.url.c_str());
    return 0;
}

void schedule_retry(overlay_state& state, unsigned int delay_ms) {
    if (state.quitting || state.retry_source_id != 0) {
        return;
    }
    state.retry_source_id = state.libs.g_timeout_add(delay_ms, &on_retry_load, &state);
}

int on_load_failed(void* web_view, int, const char* failing_uri, const GError* error, void* user_data) {
    auto* state = static_cast<overlay_state*>(user_data);
    if (!state || state->quitting || !state->view) {
        return 1;
    }
    if (error && error->domain == state->libs.webkit_network_error_quark() &&
        error->code == webkit_network_error_cancelled) {
        return 1;
    }
    if (failing_uri && std::string_view{failing_uri}.starts_with("about:")) {
        return 1;
    }

    const std::string detail = (error && error->message && error->message[0] != '\0')
                                   ? std::string{error->message}
                                   : std::string{"connection failed"};
    if (!state->showing_waiting_page || detail != state->last_load_error) {
        std::fprintf(stderr, "Sladar overlay: could not load %s (%s); retrying every %u s\n",
                     state->options.url.c_str(), detail.c_str(), retry_delay_ms / 1000U);
        state->showing_waiting_page = true;
        state->last_load_error = detail;
        const std::string html = build_waiting_html(state->options.url, detail);
        state->libs.webkit_web_view_load_html(web_view, html.c_str(), "about:blank");
    }
    schedule_retry(*state, retry_delay_ms);
    return 1;
}

void on_load_changed(void* web_view, int load_event, void* user_data) {
    auto* state = static_cast<overlay_state*>(user_data);
    if (!state || state->quitting || load_event != webkit_load_finished) {
        return;
    }
    const char* uri = state->libs.webkit_web_view_get_uri(web_view);
    if (!uri || std::string_view{uri}.starts_with("about:")) {
        return;
    }
    const bool recovered = state->showing_waiting_page;
    state->showing_waiting_page = false;
    state->last_load_error.clear();
    cancel_source(*state, state->retry_source_id);
    if (recovered) {
        std::fprintf(stderr, "Sladar overlay: connected to %s\n", uri);
    }
    sync_page_mode(*state, false);
}

void on_web_process_terminated(void*, int reason, void* user_data) {
    auto* state = static_cast<overlay_state*>(user_data);
    if (!state || state->quitting) {
        return;
    }
    const char* label = "terminated";
    if (reason == webkit_process_crashed) {
        label = "crashed";
    } else if (reason == webkit_process_oom) {
        label = "exceeded memory limit";
    }
    std::fprintf(stderr, "Sladar overlay: WebKit web process %s; reloading\n", label);
    state->showing_waiting_page = false;
    schedule_retry(*state, crash_reload_delay_ms);
}

int on_context_menu(void*, void*, void*, void*, void*) {
    return 1;
}

void* on_create_view(void*, void*, void*) {
    return nullptr;
}

bool resolve_monitor(overlay_state& state, std::string& error) {
    const runtime_libs& libs = state.libs;
    const int monitor_count = state.gdk_display ? libs.gdk_display_get_n_monitors(state.gdk_display) : 0;
    state.monitor = nullptr;
    state.monitor_index = -1;

    if (state.options.monitor) {
        if (monitor_count <= 0 || *state.options.monitor >= monitor_count) {
            error = "--monitor " + std::to_string(*state.options.monitor) + " is out of range (detected monitors: " +
                    std::to_string(monitor_count) + ")";
            return false;
        }
        state.monitor_index = *state.options.monitor;
        state.monitor = libs.gdk_display_get_monitor(state.gdk_display, state.monitor_index);
    } else if (state.gdk_display && monitor_count > 0) {
        state.monitor = libs.gdk_display_get_primary_monitor(state.gdk_display);
        if (state.monitor) {
            for (int i = 0; i < monitor_count; ++i) {
                if (libs.gdk_display_get_monitor(state.gdk_display, i) == state.monitor) {
                    state.monitor_index = i;
                    break;
                }
            }
        }
        if (!state.monitor) {
            state.monitor_index = 0;
            state.monitor = libs.gdk_display_get_monitor(state.gdk_display, 0);
        }
    }

    if (state.monitor) {
        libs.gdk_monitor_get_geometry(state.monitor, &state.monitor_rect);
    } else if (state.screen) {
        state.monitor_rect = GdkRectangle{0, 0, libs.gdk_screen_get_width(state.screen),
                                          libs.gdk_screen_get_height(state.screen)};
    }

    if (state.options.geometry) {
        state.floating_rect = *state.options.geometry;
    } else {
        const int base_x = state.backend == active_backend::wayland_layer_shell ? 0 : state.monitor_rect.x;
        const int base_y = state.backend == active_backend::wayland_layer_shell ? 0 : state.monitor_rect.y;
        state.floating_rect = default_windowed_geometry(base_x, base_y, state.monitor_rect.width,
                                                        state.monitor_rect.height);
    }
    return true;
}

void build_interactive_hud(overlay_state& state, void* overlay_container) {
    const runtime_libs& libs = state.libs;

    if (state.screen) {
        void* provider = libs.gtk_css_provider_new();
        libs.gtk_css_provider_load_from_data(provider, gtk_hud_css, -1, nullptr);
        libs.gtk_style_context_add_provider_for_screen(state.screen, provider,
                                                       gtk_style_provider_priority_application);
        libs.g_object_unref(provider);
    }

    void* bar = libs.gtk_box_new(gtk_orientation_horizontal, 6);
    libs.gtk_widget_set_halign(bar, gtk_align_center);
    libs.gtk_widget_set_valign(bar, gtk_align_end);
    libs.gtk_widget_set_margin_bottom(bar, 14);
    libs.gtk_style_context_add_class(libs.gtk_widget_get_style_context(bar), "sladar-hud");

    void* grip = libs.gtk_event_box_new();
    void* grip_label = libs.gtk_label_new("Move");
    libs.gtk_style_context_add_class(libs.gtk_widget_get_style_context(grip_label), "sladar-hud-grip");
    libs.gtk_container_add(grip, grip_label);
    libs.gtk_widget_set_tooltip_text(grip, "Drag to move window (double-click to toggle fullscreen)");
    libs.gtk_widget_add_events(grip, gdk_event_mask_interactive);
    connect_signal(libs, grip, "button-press-event", &on_grip_button_press, &state);
    connect_signal(libs, grip, "motion-notify-event", &on_grip_motion, &state);
    connect_signal(libs, grip, "button-release-event", &on_pointer_button_release, &state);

    void* mode_btn = libs.gtk_button_new_with_label(state.fullscreen ? "Window" : "Full");
    libs.gtk_style_context_add_class(libs.gtk_widget_get_style_context(mode_btn), "sladar-hud-btn");
    libs.gtk_widget_set_tooltip_text(mode_btn, "Toggle fullscreen or resizable window (F11)");
    connect_signal(libs, mode_btn, "clicked", &on_mode_button_clicked, &state);

    void* pass_btn = libs.gtk_button_new_with_label("Click-through");
    libs.gtk_style_context_add_class(libs.gtk_widget_get_style_context(pass_btn), "sladar-hud-btn");
    libs.gtk_style_context_add_class(libs.gtk_widget_get_style_context(pass_btn), "sladar-hud-accent");
    libs.gtk_widget_set_tooltip_text(pass_btn, "Return to click-through mode");
    connect_signal(libs, pass_btn, "clicked", &on_passthrough_button_clicked, &state);

    void* close_btn = libs.gtk_button_new_with_label("×");
    libs.gtk_style_context_add_class(libs.gtk_widget_get_style_context(close_btn), "sladar-hud-btn");
    libs.gtk_widget_set_tooltip_text(close_btn, "Close overlay");
    connect_signal(libs, close_btn, "clicked", &on_close_button_clicked, &state);

    libs.gtk_box_pack_start(bar, grip, 0, 0, 0);
    libs.gtk_box_pack_start(bar, mode_btn, 0, 0, 0);
    libs.gtk_box_pack_start(bar, pass_btn, 0, 0, 0);
    libs.gtk_box_pack_start(bar, close_btn, 0, 0, 0);
    libs.gtk_overlay_add_overlay(overlay_container, bar);

    state.hud_bar = bar;
    state.mode_button = mode_btn;
}

}  // namespace
}  // namespace sladar::overlay

int main(int argc, char** argv) {
    using namespace sladar::overlay;

    std::signal(SIGPIPE, SIG_IGN);

    overlay_state state;
    std::string error;
    bool help = false;
    if (!parse_arguments(argc, argv, state.options, error, help)) {
        std::fprintf(stderr, "%s\nUse --help for usage.\n", error.c_str());
        return 2;
    }
    if (help) {
        const std::string_view text = usage_text();
        std::fwrite(text.data(), 1, text.size(), stdout);
        return 0;
    }

    // Fast path for Wayland compositor keybinds and scripts: no GTK/WebKit load required.
    if (state.options.command != remote_command::none) {
        if (!send_remote_command(state.options.socket_path, state.options.command, error)) {
            std::fprintf(stderr, "Sladar overlay: %s\n", error.c_str());
            return 1;
        }
        return 0;
    }

    state.click_through = state.options.click_through;
    state.hide_controls = state.options.hide_controls;
    state.fullscreen = !state.options.windowed;

    // Preload optional Wayland layer-shell BEFORE GTK/GDK/libwayland-client so its proxy shim attaches.
    state.libs.preload_optional_backends(state.options.backend);
    if (state.libs.XInitThreads) {
        state.libs.XInitThreads();
    }
    if (!state.libs.load_core(error)) {
        std::fprintf(stderr, "Sladar overlay: %s\n", error.c_str());
        return 1;
    }

    const runtime_libs& libs = state.libs;
    if (state.options.backend == backend_preference::wayland) {
        libs.gdk_set_allowed_backends("wayland");
    } else if (state.options.backend == backend_preference::x11) {
        libs.gdk_set_allowed_backends("x11");
    }

    int gtk_argc = 1;
    char* gtk_argv_storage[]{argv[0], nullptr};
    char** gtk_argv = gtk_argv_storage;
    if (!libs.gtk_init_check(&gtk_argc, &gtk_argv)) {
        std::fprintf(stderr, "Sladar overlay: could not open a Wayland or X11 display\n");
        return 1;
    }

    state.gdk_display = libs.gdk_display_get_default();
    const bool is_wayland = state.gdk_display && libs.gdk_wayland_display_get_type &&
                            libs.g_type_check_instance_is_a(state.gdk_display, libs.gdk_wayland_display_get_type());
    const bool is_x11 = !is_wayland && state.gdk_display && libs.gdk_x11_display_get_type &&
                        libs.g_type_check_instance_is_a(state.gdk_display, libs.gdk_x11_display_get_type());

    if (is_wayland) {
        if (state.libs.resolve_layer_shell() && state.libs.gtk_layer_is_supported()) {
            state.backend = active_backend::wayland_layer_shell;
        } else {
            state.backend = active_backend::wayland_toplevel;
            if (!state.libs.layer_shell_handle) {
                std::fprintf(stderr,
                             "Sladar overlay: libgtk-layer-shell.so.0 not found; using Wayland toplevel mode\n"
                             "  For Sway/Hyprland/KDE overlay-layer stacking, install gtk-layer-shell:\n"
                             "  Debian/Ubuntu/Mint: sudo apt install libgtk-layer-shell0\n"
                             "  Arch Linux:         sudo pacman -S gtk-layer-shell\n"
                             "  Fedora:             sudo dnf install gtk-layer-shell\n");
            }
        }
    } else if (is_x11) {
        state.backend = active_backend::x11;
        // WebKit2GTK's DMA-BUF path frequently breaks ARGB transparency on X11; leave Wayland GPU path intact.
        setenv("WEBKIT_DISABLE_DMABUF_RENDERER", "1", 0);
        state.libs.resolve_x11();
    } else {
        std::fprintf(stderr, "Sladar overlay: unsupported GDK display backend (Wayland or X11 required)\n");
        return 1;
    }

    state.toggle_hint = state.backend == active_backend::x11 ? state.options.hotkey.label + " to interact"
                                                             : "sladar-overlay --toggle to interact";

    void* window = libs.gtk_window_new(gtk_window_toplevel);
    state.window = window;
    libs.gtk_window_set_title(window, "Sladar overlay");
    libs.gtk_window_set_resizable(window, 1);
    libs.gtk_window_set_decorated(window, (!state.fullscreen && state.options.decorated) ? 1 : 0);
    libs.gtk_widget_set_app_paintable(window, 1);
    libs.gtk_widget_add_events(window, gdk_event_mask_interactive);

    state.screen = libs.gtk_widget_get_screen(window);
    apply_rgba_visual(libs, window);
    if (state.screen && !libs.gdk_screen_is_composited(state.screen)) {
        std::fprintf(stderr,
                     "Sladar overlay: no compositor detected; transparent regions will render opaque\n");
    }

    if (!resolve_monitor(state, error)) {
        std::fprintf(stderr, "Sladar overlay: %s\n", error.c_str());
        libs.gtk_widget_destroy(window);
        return 1;
    }

    if (state.backend == active_backend::wayland_layer_shell) {
        wayland_layer_init_window(libs, window, state.monitor, state.fullscreen, state.floating_rect,
                                  state.click_through);
    } else {
        libs.gtk_window_set_type_hint(window, gdk_window_type_hint_utility);
        libs.gtk_window_set_keep_above(window, 1);
        libs.gtk_window_stick(window);
        libs.gtk_window_set_skip_taskbar_hint(window, 1);
        libs.gtk_window_set_skip_pager_hint(window, 1);
        libs.gtk_window_set_accept_focus(window, state.click_through ? 0 : 1);
        libs.gtk_window_set_focus_on_map(window, state.click_through ? 0 : 1);

        const int init_w = state.fullscreen ? state.monitor_rect.width : state.floating_rect.width;
        const int init_h = state.fullscreen ? state.monitor_rect.height : state.floating_rect.height;
        libs.gtk_window_set_default_size(window, init_w, init_h);
        libs.gtk_window_resize(window, init_w, init_h);
        if (state.backend == active_backend::x11) {
            libs.gtk_window_move(window, state.fullscreen ? state.monitor_rect.x : state.floating_rect.x,
                                 state.fullscreen ? state.monitor_rect.y : state.floating_rect.y);
        }
        if (state.fullscreen) {
            if (state.screen && state.monitor_index >= 0) {
                libs.gtk_window_fullscreen_on_monitor(window, state.screen, state.monitor_index);
            } else {
                libs.gtk_window_fullscreen(window);
            }
        }
    }

    connect_signal(libs, window, "screen-changed", &on_screen_changed, &state);
    connect_signal(libs, window, "draw", &on_window_draw, &state);
    connect_signal(libs, window, "size-allocate", &on_size_allocate, &state);
    connect_signal(libs, window, "key-press-event", &on_window_key_press, &state);
    connect_signal(libs, window, "destroy", &on_window_destroy, &state);

    // Apply low-resource WebKit context settings before constructing the WebView.
    configure_low_resource_webkit(libs, nullptr, state.options.memory_limit_mb);
    void* view = libs.webkit_web_view_new();
    state.view = view;
    configure_low_resource_webkit(libs, view, 0);

    const GdkRGBA transparent{0.0, 0.0, 0.0, 0.0};
    libs.webkit_web_view_set_background_color(view, &transparent);

    void* manager = libs.webkit_web_view_get_user_content_manager(view);
    void* style_sheet =
        libs.webkit_user_style_sheet_new(web_overlay_stylesheet, webkit_inject_top_frame, webkit_style_level_user,
                                         nullptr, nullptr);
    libs.webkit_user_content_manager_add_style_sheet(manager, style_sheet);
    libs.webkit_user_style_sheet_unref(style_sheet);

    const std::string init_script = build_init_script(state.click_through, state.toggle_hint, state.hide_controls);
    void* script =
        libs.webkit_user_script_new(init_script.c_str(), webkit_inject_top_frame, webkit_script_at_document_start,
                                    nullptr, nullptr);
    libs.webkit_user_content_manager_add_script(manager, script);
    libs.webkit_user_script_unref(script);

    libs.gtk_widget_add_events(view, gdk_event_mask_interactive);
    connect_signal(libs, view, "motion-notify-event", &on_view_motion, &state);
    connect_signal(libs, view, "leave-notify-event", &on_view_leave, &state);
    connect_signal(libs, view, "button-press-event", &on_view_button_press, &state);
    connect_signal(libs, view, "button-release-event", &on_pointer_button_release, &state);
    connect_signal(libs, view, "load-failed", &on_load_failed, &state);
    connect_signal(libs, view, "load-changed", &on_load_changed, &state);
    connect_signal(libs, view, "web-process-terminated", &on_web_process_terminated, &state);
    connect_signal(libs, view, "context-menu", &on_context_menu, &state);
    connect_signal(libs, view, "create", &on_create_view, &state);

    void* overlay_container = libs.gtk_overlay_new();
    libs.gtk_container_add(overlay_container, view);
    build_interactive_hud(state, overlay_container);
    libs.gtk_container_add(window, overlay_container);

    libs.gtk_widget_realize(window);

    if (state.backend == active_backend::x11) {
        void* gdk_window = libs.gtk_widget_get_window(window);
        if (gdk_window && libs.gdk_x11_window_get_type && libs.gdk_x11_window_get_xid &&
            libs.g_type_check_instance_is_a(gdk_window, libs.gdk_x11_window_get_type())) {
            state.xid = libs.gdk_x11_window_get_xid(gdk_window);
        }
        if (libs.gdk_x11_display_get_xdisplay) {
            state.xdisplay = libs.gdk_x11_display_get_xdisplay(state.gdk_display);
        }
        if (state.xdisplay && libs.XShapeQueryExtension) {
            int shape_event = 0;
            int shape_error = 0;
            state.xshape_available = libs.XShapeQueryExtension(state.xdisplay, &shape_event, &shape_error) != 0;
            if (!state.xshape_available) {
                std::fprintf(stderr, "Sladar overlay: XShape extension unavailable; click-through may not work\n");
            }
        }
        x11_set_premap_wm_state(libs, state.xdisplay, state.xid, state.fullscreen);
    }

    apply_input_shape(state);
    libs.gtk_widget_show_all(window);
    if (state.click_through && state.hud_bar) {
        libs.gtk_widget_hide(state.hud_bar);
    }

    apply_input_shape(state);
    if (state.backend == active_backend::x11) {
        x11_assert_above_stacking(libs, state.xdisplay, state.xid);
    }

    libs.webkit_web_view_load_uri(view, state.options.url.c_str());

    // Start local Unix control socket (0 threads, 0 polling — handled directly by GLib main loop).
    std::string ipc_error;
    if (state.ipc.start(state.options.socket_path, ipc_error)) {
        state.ipc_source_id = libs.g_unix_fd_add(state.ipc.fd(), glib_io_in, &on_control_socket_ready, &state);
    } else {
        std::fprintf(stderr, "Sladar overlay: %s\n", ipc_error.c_str());
    }

    x11_hotkey_listener x11_hotkeys;
    bool hotkey_active = false;
    if (state.backend == active_backend::x11) {
        std::string hotkey_error;
        hotkey_active = x11_hotkeys.start(libs, state.options.hotkey, &on_hotkey_toggle_idle, &state, hotkey_error);
        if (!hotkey_active) {
            std::fprintf(stderr, "Sladar overlay: %s\n", hotkey_error.c_str());
        }
    }

    state.sigint_source_id = libs.g_unix_signal_add(SIGINT, &on_sigint, &state);
    state.sigterm_source_id = libs.g_unix_signal_add(SIGTERM, &on_sigterm, &state);
    state.sigusr1_source_id = libs.g_unix_signal_add(SIGUSR1, &on_sigusr1, &state);
    state.sigusr2_source_id = libs.g_unix_signal_add(SIGUSR2, &on_sigusr2, &state);

    std::fprintf(stderr, "Sladar overlay [%s, WebKit2GTK %s] loading %s (%s, click-through %s)\n",
                 backend_label(state.backend), libs.webkit_abi.c_str(), state.options.url.c_str(),
                 state.fullscreen ? "fullscreen" : "windowed", state.click_through ? "on" : "off");
    if (state.backend == active_backend::x11 && hotkey_active) {
        std::fprintf(stderr, "Sladar overlay: %s or 'sladar-overlay --toggle' switches click-through\n",
                     state.options.hotkey.label.c_str());
    } else {
        std::fprintf(stderr,
                     "Sladar overlay: bind 'sladar-overlay --toggle' (or SIGUSR1) in your compositor to toggle "
                     "click-through\n");
    }

    state.main_loop_running = true;
    libs.gtk_main();
    state.main_loop_running = false;

    state.quitting = true;
    cancel_source(state, state.retry_source_id);
    cancel_source(state, state.ipc_source_id);
    cancel_source(state, state.sigint_source_id);
    cancel_source(state, state.sigterm_source_id);
    cancel_source(state, state.sigusr1_source_id);
    cancel_source(state, state.sigusr2_source_id);
    state.ipc.stop();
    x11_hotkeys.stop();
    return 0;
}
