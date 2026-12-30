// Sladar native overlay shell: Wayland & X11 full-monitor transparent click-through
// GTK3/WebKit2GTK host for the exact Sladar web UI. Alt+Shift+S toggles the Sladar UI
// menus and input pass-through while leaving the enemy boxes canvas (#radar) visible.
#include "control_ipc.h"
#include "options.h"
#include "runtime_libs.h"
#include "wayland_backend.h"
#include "x11_backend.h"

#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>

namespace sladar::overlay {
namespace {

constexpr int gtk_window_toplevel = 0;
constexpr int gdk_key_press_mask = 1 << 10;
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

// Keep the exact Sladar browser UI untouched when visible; hide only the UI chrome
// (topbar, side panels, zoom controls, empty state, diagnostics) when click-through
// is active so #radar (the enemy boxes canvas) stays visible at all times.
constexpr const char* web_overlay_stylesheet = R"css(
html {
  background: transparent !important;
}
html.sladar-overlay-ui-hidden .topbar,
html.sladar-overlay-ui-hidden #side-panel,
html.sladar-overlay-ui-hidden #map-controls,
html.sladar-overlay-ui-hidden #empty-state,
html.sladar-overlay-ui-hidden #diagnostic {
  opacity: 0 !important;
  visibility: hidden !important;
  pointer-events: none !important;
}
)css";

std::string build_init_script(bool ui_visible) {
    const std::string hidden = ui_visible ? "false" : "true";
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

  window.__sladarOverlaySetUiVisible = (visible) => {
    const root = document.documentElement;
    if (root) {
      root.classList.toggle('sladar-overlay-ui-hidden', !visible);
    }
  };

  if (document.documentElement) {
    document.documentElement.classList.toggle('sladar-overlay-ui-hidden', )js" +
           hidden + R"js();
  }
  if (document.readyState === 'loading') {
    document.addEventListener('DOMContentLoaded', () => {
      window.__sladarOverlaySetUiVisible()js" +
           std::string{ui_visible ? "true" : "false"} + R"js();
    }, { once: true });
  }
})();
)js";
}

std::string build_ui_sync_script(bool ui_visible) {
    return "if (typeof window.__sladarOverlaySetUiVisible === 'function') { window.__sladarOverlaySetUiVisible(" +
           std::string{ui_visible ? "true" : "false"} +
           "); } else if (document.documentElement) { document.documentElement.classList.toggle("
           "'sladar-overlay-ui-hidden', " +
           std::string{ui_visible ? "false" : "true"} + "); }";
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
    bool ui_visible{false};  // false = UI hidden & click-through ON; true = Sladar UI shown & interactive
    bool x11_hotkey_active{false};
    bool main_loop_running{false};
    bool quitting{false};
    bool xshape_available{false};
    bool showing_waiting_page{false};

    unsigned int local_hotkey_keyval{0};

    void* gdk_display{nullptr};
    void* screen{nullptr};
    void* monitor{nullptr};
    int monitor_index{-1};
    GdkRectangle monitor_rect{0, 0, 1920, 1080};
    geometry_spec target_rect{1920, 1080, 0, 0};

    void* window{nullptr};
    void* view{nullptr};
    Display* xdisplay{nullptr};
    Window xid{0};

    control_server ipc;
    unsigned int ipc_source_id{0};
    unsigned int retry_source_id{0};
    unsigned int sigint_source_id{0};
    unsigned int sigterm_source_id{0};
    unsigned int sigusr1_source_id{0};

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
    if (libs.webkit_settings_set_enable_html5_local_storage) {
        libs.webkit_settings_set_enable_html5_local_storage(settings, 1);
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
    disable(libs.webkit_settings_set_enable_java);
    disable(libs.webkit_settings_set_enable_plugins);
}

void apply_input_shape(const overlay_state& state) {
    if (!state.window) {
        return;
    }
    const runtime_libs& libs = state.libs;
    const bool click_through = !state.ui_visible;
    void* win_gdk = libs.gtk_widget_get_window(state.window);
    void* view_gdk = state.view ? libs.gtk_widget_get_window(state.view) : nullptr;

    if (click_through) {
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

    // Force an immediate redraw so Wayland commits the updated wl_surface input region.
    libs.gtk_widget_queue_draw(state.window);

    if (state.backend == active_backend::x11) {
        x11_apply_xshape_input(libs, state.xdisplay, state.xid, state.xshape_available, click_through);
    }
}

void sync_page_ui_visibility(const overlay_state& state) {
    if (!state.view || state.quitting) {
        return;
    }
    const std::string js = build_ui_sync_script(state.ui_visible);
    state.libs.webkit_web_view_run_javascript(state.view, js.c_str(), nullptr, nullptr, nullptr);
}

void apply_ui_mode(overlay_state& state) {
    if (!state.window || state.quitting) {
        return;
    }
    const runtime_libs& libs = state.libs;
    const int interactive = state.ui_visible ? 1 : 0;

    if (state.backend == active_backend::wayland_layer_shell) {
        wayland_layer_set_interactive(libs, state.window, state.ui_visible);
    } else {
        libs.gtk_window_set_accept_focus(state.window, interactive);
        libs.gtk_window_set_focus_on_map(state.window, interactive);
    }

    apply_input_shape(state);

    if (state.ui_visible) {
        if (state.backend != active_backend::wayland_layer_shell) {
            libs.gtk_window_present(state.window);
        }
    } else if (state.backend == active_backend::x11) {
        libs.gtk_window_set_keep_above(state.window, 1);
        x11_assert_above_stacking(libs, state.xdisplay, state.xid);
    }

    sync_page_ui_visibility(state);
}

void set_ui_visible(overlay_state& state, bool visible) {
    if (state.quitting || !state.window) {
        return;
    }
    state.ui_visible = visible;
    apply_ui_mode(state);
    std::fprintf(stderr, "Sladar overlay: UI %s (click-through %s; boxes stay visible)\n",
                 state.ui_visible ? "shown" : "hidden", state.ui_visible ? "off" : "on");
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
        state.target_rect = *state.options.geometry;
    } else {
        state.target_rect =
            geometry_spec{state.monitor_rect.width, state.monitor_rect.height, state.monitor_rect.x,
                          state.monitor_rect.y};
    }
    return true;
}

void apply_monitor_resolution(overlay_state& state) {
    if (!state.window || state.quitting) {
        return;
    }
    const runtime_libs& libs = state.libs;
    if (state.backend == active_backend::wayland_layer_shell) {
        wayland_layer_apply_geometry(libs, state.window, state.monitor, state.fullscreen, state.target_rect);
        return;
    }

    libs.gtk_window_set_default_size(state.window, state.target_rect.width, state.target_rect.height);
    libs.gtk_window_resize(state.window, state.target_rect.width, state.target_rect.height);
    if (state.backend == active_backend::x11) {
        libs.gtk_window_move(state.window, state.target_rect.x, state.target_rect.y);
    }
    if (state.fullscreen) {
        if (state.screen && state.monitor_index >= 0) {
            libs.gtk_window_fullscreen_on_monitor(state.window, state.screen, state.monitor_index);
        } else {
            libs.gtk_window_fullscreen(state.window);
        }
    }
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
        case remote_command::toggle_ui:
            set_ui_visible(state, !state.ui_visible);
            break;
        case remote_command::hide_ui:
            set_ui_visible(state, false);
            break;
        case remote_command::show_ui:
            set_ui_visible(state, true);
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

void on_monitors_or_size_changed(void*, void* user_data) {
    auto* state = static_cast<overlay_state*>(user_data);
    if (!state || state->quitting || !state->fullscreen) {
        return;
    }
    std::string ignored_error;
    if (resolve_monitor(*state, ignored_error)) {
        apply_monitor_resolution(*state);
        if (!state->ui_visible) {
            apply_input_shape(*state);
        }
    }
}

void on_size_allocate(void*, void*, void* user_data) {
    const auto* state = static_cast<const overlay_state*>(user_data);
    if (state && !state->quitting && !state->ui_visible) {
        apply_input_shape(*state);
    }
}

int on_window_state_or_map(void*, void*, void* user_data) {
    const auto* state = static_cast<const overlay_state*>(user_data);
    if (state && !state->quitting) {
        if (!state->ui_visible) {
            apply_input_shape(*state);
        }
        if (state->backend == active_backend::x11) {
            x11_assert_above_stacking(state->libs, state->xdisplay, state->xid);
        }
    }
    return 0;
}

int on_window_key_press(void*, GdkEventKey* event, void* user_data) {
    auto* state = static_cast<overlay_state*>(user_data);
    if (!state || !event || state->quitting || state->x11_hotkey_active || state->local_hotkey_keyval == 0) {
        return 0;
    }
    constexpr unsigned int tracked_modifiers = shift_mask | control_mask | mod1_mask | mod4_mask;
    const unsigned int mods = event->state & tracked_modifiers;
    const unsigned int lower_keyval = state->libs.gdk_keyval_to_lower(event->keyval);
    if (mods == state->options.hotkey.modifiers && lower_keyval == state->local_hotkey_keyval) {
        set_ui_visible(*state, !state->ui_visible);
        return 1;
    }
    return 0;
}

void on_window_destroy(void*, void* user_data) {
    auto* state = static_cast<overlay_state*>(user_data);
    if (state) {
        state->quitting = true;
        cancel_source(*state, state->retry_source_id);
        state->window = nullptr;
        state->view = nullptr;
        if (state->main_loop_running) {
            state->main_loop_running = false;
            state->libs.gtk_main_quit();
        }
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
        handle_remote_command(*state, remote_command::toggle_ui);
    }
    return 1;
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
        handle_remote_command(*state, remote_command::toggle_ui);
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
    sync_page_ui_visibility(*state);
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

    state.ui_visible = state.options.ui_visible;
    state.fullscreen = !state.options.geometry.has_value();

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

    state.local_hotkey_keyval = libs.gdk_keyval_to_lower(libs.gdk_keyval_from_name(state.options.hotkey.key.c_str()));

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

    void* window = libs.gtk_window_new(gtk_window_toplevel);
    state.window = window;
    libs.gtk_window_set_title(window, "Sladar overlay");
    libs.gtk_window_set_decorated(window, 0);
    libs.gtk_window_set_resizable(window, 1);
    libs.gtk_widget_set_app_paintable(window, 1);
    libs.gtk_widget_add_events(window, gdk_key_press_mask);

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
        wayland_layer_init_window(libs, window, state.monitor, state.fullscreen, state.target_rect, state.ui_visible);
    } else {
        libs.gtk_window_set_keep_above(window, 1);
        libs.gtk_window_stick(window);
        libs.gtk_window_set_skip_taskbar_hint(window, 1);
        libs.gtk_window_set_skip_pager_hint(window, 1);
        libs.gtk_window_set_accept_focus(window, state.ui_visible ? 1 : 0);
        libs.gtk_window_set_focus_on_map(window, state.ui_visible ? 1 : 0);
        apply_monitor_resolution(state);
    }

    connect_signal(libs, window, "screen-changed", &on_screen_changed, &state);
    connect_signal(libs, window, "draw", &on_window_draw, &state);
    connect_signal(libs, window, "size-allocate", &on_size_allocate, &state);
    connect_signal(libs, window, "map-event", &on_window_state_or_map, &state);
    connect_signal(libs, window, "configure-event", &on_window_state_or_map, &state);
    connect_signal(libs, window, "window-state-event", &on_window_state_or_map, &state);
    connect_signal(libs, window, "key-press-event", &on_window_key_press, &state);
    connect_signal(libs, window, "destroy", &on_window_destroy, &state);
    if (state.screen) {
        connect_signal(libs, state.screen, "monitors-changed", &on_monitors_or_size_changed, &state);
        connect_signal(libs, state.screen, "size-changed", &on_monitors_or_size_changed, &state);
    }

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

    const std::string init_script = build_init_script(state.ui_visible);
    void* script =
        libs.webkit_user_script_new(init_script.c_str(), webkit_inject_top_frame, webkit_script_at_document_start,
                                    nullptr, nullptr);
    libs.webkit_user_content_manager_add_script(manager, script);
    libs.webkit_user_script_unref(script);

    connect_signal(libs, view, "load-failed", &on_load_failed, &state);
    connect_signal(libs, view, "load-changed", &on_load_changed, &state);
    connect_signal(libs, view, "web-process-terminated", &on_web_process_terminated, &state);
    connect_signal(libs, view, "context-menu", &on_context_menu, &state);
    connect_signal(libs, view, "create", &on_create_view, &state);

    // Host the Sladar WebView directly with no custom native chrome so it matches the browser GUI 1:1.
    libs.gtk_container_add(window, view);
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
    apply_input_shape(state);
    if (state.backend == active_backend::x11) {
        x11_assert_above_stacking(libs, state.xdisplay, state.xid);
    }

    libs.webkit_web_view_load_uri(view, state.options.url.c_str());

    std::string ipc_error;
    if (state.ipc.start(state.options.socket_path, ipc_error)) {
        state.ipc_source_id = libs.g_unix_fd_add(state.ipc.fd(), glib_io_in, &on_control_socket_ready, &state);
    } else {
        std::fprintf(stderr, "Sladar overlay: %s\n", ipc_error.c_str());
    }

    x11_hotkey_listener x11_hotkeys;
    if (state.backend == active_backend::x11) {
        std::string hotkey_error;
        state.x11_hotkey_active =
            x11_hotkeys.start(libs, state.options.hotkey, &on_hotkey_toggle_idle, &state, hotkey_error);
        if (!state.x11_hotkey_active) {
            std::fprintf(stderr, "Sladar overlay: %s\n", hotkey_error.c_str());
        }
    }

    state.sigint_source_id = libs.g_unix_signal_add(SIGINT, &on_sigint, &state);
    state.sigterm_source_id = libs.g_unix_signal_add(SIGTERM, &on_sigterm, &state);
    state.sigusr1_source_id = libs.g_unix_signal_add(SIGUSR1, &on_sigusr1, &state);

    std::fprintf(stderr, "Sladar overlay [%s, WebKit2GTK %s] %dx%d loading %s (UI %s, click-through %s)\n",
                 backend_label(state.backend), libs.webkit_abi.c_str(), state.target_rect.width,
                 state.target_rect.height, state.options.url.c_str(), state.ui_visible ? "shown" : "hidden",
                 state.ui_visible ? "off" : "on");
    if (state.backend == active_backend::x11 && state.x11_hotkey_active) {
        std::fprintf(stderr, "Sladar overlay: press %s to toggle UI menus (boxes stay visible)\n",
                     state.options.hotkey.label.c_str());
    } else {
        std::fprintf(stderr,
                     "Sladar overlay: bind %s to 'sladar-overlay --toggle' (or SIGUSR1) in your Wayland compositor "
                     "to toggle UI menus (boxes stay visible)\n",
                     state.options.hotkey.label.c_str());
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
    state.ipc.stop();
    x11_hotkeys.stop();
    return 0;
}
