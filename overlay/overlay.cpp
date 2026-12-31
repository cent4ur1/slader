// Sladar native overlay shell: Wayland & X11 full-monitor transparent click-through
// overlay paired with a standalone Dear ImGui-styled settings window.
// Supports both Sladar's HTTP/SSE web feed and direct read-only CS2 memory capture
// using the production collector/schema resolver from ../src/.
// All settings configured in the ImGui menu apply strictly to the overlay and are
// persisted separately from any browser menu.
#include "cairo_box_renderer.h"
#include "control_ipc.h"
#include "direct_source.h"
#include "json.h"
#include "options.h"
#include "overlay_web.h"
#include "render_config.h"
#include "runtime_libs.h"
#include "settings_store.h"
#include "wayland_backend.h"
#include "web_source.h"
#include "x11_backend.h"

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#if defined(__linux__)
#include <dirent.h>
#endif

namespace sladar::overlay {
namespace {

constexpr int gtk_window_toplevel = 0;
constexpr int cairo_operator_clear = 0;
constexpr int glib_io_in = 1;

constexpr int webkit_cache_model_document_viewer = 0;
constexpr int webkit_inject_top_frame = 1;
constexpr int webkit_script_at_document_start = 0;
constexpr int webkit_style_level_user = 0;
constexpr int webkit_load_finished = 3;
constexpr int webkit_network_error_cancelled = 302;
constexpr int webkit_process_crashed = 0;
constexpr int webkit_process_oom = 1;

constexpr unsigned int retry_delay_ms = 2000;
constexpr unsigned int crash_reload_delay_ms = 1000;
constexpr unsigned int save_debounce_ms = 250;
constexpr std::size_t max_queued_control_js = 8;
constexpr auto js_in_flight_watchdog = std::chrono::seconds{5};
constexpr auto x11_raise_min_interval = std::chrono::milliseconds{500};

std::uint64_t steady_ms_now() noexcept {
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
            .count());
}

unsigned long read_pid_rss_mb(long pid) {
#if defined(__linux__)
    std::ifstream statm{"/proc/" + std::to_string(pid) + "/statm"};
    unsigned long pages_total = 0;
    unsigned long pages_rss = 0;
    if (statm >> pages_total >> pages_rss) {
        const long page_size = sysconf(_SC_PAGESIZE);
        if (page_size > 0) {
            return (pages_rss * static_cast<unsigned long>(page_size)) / (1024UL * 1024UL);
        }
    }
#else
    (void)pid;
#endif
    return 0;
}

unsigned long read_self_rss_mb() {
#if defined(__linux__)
    return read_pid_rss_mb(static_cast<long>(getpid()));
#else
    return 0;
#endif
}

unsigned long read_child_webkit_rss_mb() {
#if defined(__linux__)
    const long self_pid = static_cast<long>(getpid());
    DIR* dir = opendir("/proc");
    if (!dir) {
        return 0;
    }
    unsigned long total_mb = 0;
    while (const dirent* ent = readdir(dir)) {
        if (ent->d_name[0] < '0' || ent->d_name[0] > '9') {
            continue;
        }
        char* end = nullptr;
        const long pid = std::strtol(ent->d_name, &end, 10);
        if (!end || *end != '\0' || pid <= 0 || pid == self_pid) {
            continue;
        }
        std::ifstream stat_file{"/proc/" + std::string{ent->d_name} + "/stat"};
        std::string line;
        if (!std::getline(stat_file, line)) {
            continue;
        }
        const std::size_t rparen = line.rfind(')');
        if (rparen == std::string::npos || rparen + 4 >= line.size()) {
            continue;
        }
        char proc_state = 0;
        long ppid = 0;
        if (std::sscanf(line.c_str() + rparen + 2, "%c %ld", &proc_state, &ppid) == 2 && ppid == self_pid) {
            total_mb += read_pid_rss_mb(pid);
        }
    }
    closedir(dir);
    return total_mb;
#else
    return 0;
#endif
}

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

template <typename F>
void connect_signal(const runtime_libs& libs, void* instance, const char* signal, F handler, void* data = nullptr) {
    libs.g_signal_connect_data(instance, signal, reinterpret_cast<GCallback>(handler), data, nullptr, 0);
}

struct js_call_job {
    const char* fn_name{nullptr};
    std::string payload;

    [[nodiscard]] bool empty() const noexcept {
        return fn_name == nullptr || payload.empty();
    }
    void clear() {
        fn_name = nullptr;
        payload.clear();
    }
};

// Bounded 1-in-flight WebKit JS call channel with coalesced state delivery.
// Prefers webkit_web_view_call_async_javascript_function with a constant JS body and
// GVariant payload so JSC never recompiles unique multi-KB scripts on every update.
struct web_js_channel {
    void* view{nullptr};
    int in_flight{0};
    std::chrono::steady_clock::time_point last_dispatch{};
    js_call_job pending_state;
    std::deque<js_call_job> pending_control;

    void clear_pending() {
        pending_state.clear();
        pending_control.clear();
    }
};

struct overlay_state {
    runtime_libs libs;
    overlay_options options;
    active_backend backend{active_backend::x11};
    bool fullscreen{true};
    bool main_loop_running{false};
    std::atomic<bool> quitting{false};
    bool xshape_available{false};
    bool showing_waiting_page{false};
    bool overlay_load_started{false};
    bool overlay_loaded_once{false};
    bool overlay_view_hidden{false};
    bool config_dirty{false};

    void* gdk_display{nullptr};
    void* screen{nullptr};
    void* monitor{nullptr};
    int monitor_index{-1};
    GdkRectangle monitor_rect{0, 0, 1920, 1080};
    geometry_spec target_rect{1920, 1080, 0, 0};

    // Window 1: full-monitor transparent click-through overlay
    //   overlay_window -> overlay_stack (GtkOverlay)
    //     main child:    boxes_area (GtkDrawingArea — native Cairo boxes, 1920x1080 dirty-rect)
    //     overlay child: overlay_view (WebKitWebView — compact 280x280 corner minimap or fullscreen radar)
    void* overlay_window{nullptr};
    void* overlay_stack{nullptr};
    void* boxes_area{nullptr};
    void* overlay_view{nullptr};
    void* cached_font_face{nullptr};
    bool http_url_supported{false};
    Display* xdisplay{nullptr};
    Window xid{0};
    x11_atoms atoms;
    std::chrono::steady_clock::time_point last_x11_raise{};
    int last_shape_width{0};
    int last_shape_height{0};
    bool last_shape_applied{false};
    bool last_shape_view_hidden{false};

    // Window 2: standalone Dear ImGui-styled settings & control window
    void* menu_window{nullptr};
    void* menu_view{nullptr};
    web_js_channel overlay_js;
    web_js_channel menu_js;
    std::string last_menu_payload;
    bool menu_active_known{false};
    bool last_menu_active{false};

    // Overlay-only configuration state (isolated from browser localStorage)
    std::string settings_path;
    std::string config_json;
    overlay_render_config render_cfg;
    std::optional<std::uint32_t> selected_player_id;

    // Direct CS2 memory capture state (active only when render_cfg.source_mode == memory)
    direct_memory_runner direct_runner;
    radar_snapshot direct_snapshot;
    std::string direct_status;
    unsigned int direct_hz{0};
    std::uint64_t last_direct_version{0};
    std::chrono::steady_clock::time_point last_direct_menu_push{};
    std::chrono::steady_clock::time_point last_direct_web_push{};
    source_mode last_direct_source_mode{source_mode::waiting};
    std::string last_direct_diagnostic;

    // Native C++ HTTP/SSE web source state (active when render_cfg.source_mode == web && http_url_supported)
    web_sse_runner web_runner;
    radar_snapshot web_snapshot;
    std::string web_status;
    std::string web_map_report;
    unsigned int web_hz{0};
    bool web_connected{false};
    bool web_attempted{false};
    std::uint64_t last_web_version{0};
    std::chrono::steady_clock::time_point last_web_menu_push{};
    source_mode last_web_source_mode{source_mode::waiting};
    std::string last_web_diagnostic;

    // Shared native Cairo dirty-rect tracking & frame-clock pump
    radar_snapshot last_drawn_snapshot;
    std::optional<std::uint32_t> last_drawn_selected_id;
    bool need_full_cairo_redraw{true};
    std::chrono::steady_clock::time_point last_tick_at{};
    unsigned int native_tick_id{0};
    unsigned int native_timeout_id{0};

    // Lock-free diagnostic / stall-watchdog counters
    std::atomic<std::uint64_t> last_ui_heartbeat_ms{0};
    std::atomic<std::uint64_t> ui_tick_count{0};
    std::atomic<std::uint64_t> draw_count{0};
    std::atomic<std::uint64_t> menu_js_count{0};
    std::atomic<std::uint64_t> overlay_js_count{0};
    std::atomic<int> menu_js_in_flight_metric{0};
    std::atomic<int> overlay_js_in_flight_metric{0};
    std::atomic<bool> stall_reported{false};
    std::uint64_t last_debug_log_ms{0};

    control_server ipc;
    x11_hotkey_listener* x11_hotkeys{nullptr};
    unsigned int ipc_source_id{0};
    unsigned int retry_source_id{0};
    unsigned int menu_reload_source_id{0};
    unsigned int save_source_id{0};
    unsigned int debug_source_id{0};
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

bool is_direct_memory_mode(const overlay_state& state) noexcept {
    return state.render_cfg.source_mode == data_source_mode::memory;
}

bool use_native_web_sse(const overlay_state& state) noexcept {
    return !is_direct_memory_mode(state) && state.http_url_supported;
}

bool use_native_cairo_boxes(const overlay_state& state) noexcept {
    return state.render_cfg.boxes && (is_direct_memory_mode(state) || state.http_url_supported);
}

bool need_overlay_view(const overlay_state& state) noexcept {
    return state.render_cfg.show_radar || (state.render_cfg.boxes && !use_native_cairo_boxes(state));
}

bool need_native_ui_pump(const overlay_state& state) noexcept {
    return is_direct_memory_mode(state) || use_native_web_sse(state);
}

const radar_snapshot& active_cairo_snapshot(const overlay_state& state) noexcept {
    return is_direct_memory_mode(state) ? state.direct_snapshot : state.web_snapshot;
}

double overlay_draw_width(const overlay_state& state) {
    if (state.overlay_window && state.libs.gtk_widget_get_allocated_width) {
        const int w = state.libs.gtk_widget_get_allocated_width(state.overlay_window);
        if (w > 1) {
            return static_cast<double>(w);
        }
    }
    return static_cast<double>(std::max(1, state.target_rect.width));
}

double overlay_draw_height(const overlay_state& state) {
    if (state.overlay_window && state.libs.gtk_widget_get_allocated_height) {
        const int h = state.libs.gtk_widget_get_allocated_height(state.overlay_window);
        if (h > 1) {
            return static_cast<double>(h);
        }
    }
    return static_cast<double>(std::max(1, state.target_rect.height));
}

const char* constant_js_bridge_body(const char* fn_name) noexcept {
    if (!fn_name) {
        return nullptr;
    }
    const std::string_view name{fn_name};
    if (name == "__sladarMenuState") {
        return "if (typeof window.__sladarMenuState === 'function') { try { window.__sladarMenuState(JSON.parse(payload)); } catch (_) {} }";
    }
    if (name == "__sladarMenuHostingRes") {
        return "if (typeof window.__sladarMenuHostingRes === 'function') { try { window.__sladarMenuHostingRes(JSON.parse(payload)); } catch (_) {} }";
    }
    if (name == "__sladarOverlayApply") {
        return "if (typeof window.__sladarOverlayApply === 'function') { try { window.__sladarOverlayApply(JSON.parse(payload)); } catch (_) {} }";
    }
    if (name == "__sladarOverlayDirectSnapshot") {
        return "if (typeof window.__sladarOverlayDirectSnapshot === 'function') { try { window.__sladarOverlayDirectSnapshot(JSON.parse(payload)); } catch (_) {} }";
    }
    return nullptr;
}

bool can_use_call_async_js(const runtime_libs& libs) noexcept {
    return libs.webkit_web_view_call_async_javascript_function != nullptr &&
           libs.webkit_web_view_call_async_javascript_function_finish != nullptr &&
           libs.g_variant_new_string != nullptr && libs.g_variant_new_variant != nullptr &&
           libs.g_variant_new_dict_entry != nullptr && libs.g_variant_new_array != nullptr &&
           libs.g_variant_ref_sink != nullptr && libs.g_variant_unref != nullptr && libs.g_utf8_validate != nullptr;
}

void pump_js_channel(overlay_state& state, web_js_channel& ch);

void finish_js_channel(overlay_state& state, web_js_channel& ch, void* source_obj, void* async_result,
                       bool used_call_async) {
    GError* err = nullptr;
    if (used_call_async && state.libs.webkit_web_view_call_async_javascript_function_finish) {
        if (void* val =
                state.libs.webkit_web_view_call_async_javascript_function_finish(source_obj, async_result, &err)) {
            state.libs.g_object_unref(val);
        }
    } else if (state.libs.webkit_web_view_evaluate_javascript && state.libs.webkit_web_view_evaluate_javascript_finish) {
        if (void* val = state.libs.webkit_web_view_evaluate_javascript_finish(source_obj, async_result, &err)) {
            state.libs.g_object_unref(val);
        }
    } else if (state.libs.webkit_web_view_run_javascript_finish) {
        if (void* res = state.libs.webkit_web_view_run_javascript_finish(source_obj, async_result, &err)) {
            if (state.libs.webkit_javascript_result_unref) {
                state.libs.webkit_javascript_result_unref(res);
            }
        }
    }
    if (err) {
        state.libs.g_error_free(err);
    }

    if (state.quitting.load() || !ch.view || source_obj != ch.view) {
        return;
    }
    if (ch.in_flight > 0) {
        --ch.in_flight;
    }
    if (&ch == &state.menu_js) {
        state.menu_js_in_flight_metric.store(ch.in_flight, std::memory_order_relaxed);
    } else {
        state.overlay_js_in_flight_metric.store(ch.in_flight, std::memory_order_relaxed);
    }
    pump_js_channel(state, ch);
}

void on_menu_js_eval_done(void* source_obj, void* async_result, void* user_data) {
    if (auto* state = static_cast<overlay_state*>(user_data)) {
        finish_js_channel(*state, state->menu_js, source_obj, async_result, false);
    }
}

void on_menu_js_call_done(void* source_obj, void* async_result, void* user_data) {
    if (auto* state = static_cast<overlay_state*>(user_data)) {
        finish_js_channel(*state, state->menu_js, source_obj, async_result, true);
    }
}

void on_overlay_js_eval_done(void* source_obj, void* async_result, void* user_data) {
    if (auto* state = static_cast<overlay_state*>(user_data)) {
        finish_js_channel(*state, state->overlay_js, source_obj, async_result, false);
    }
}

void on_overlay_js_call_done(void* source_obj, void* async_result, void* user_data) {
    if (auto* state = static_cast<overlay_state*>(user_data)) {
        finish_js_channel(*state, state->overlay_js, source_obj, async_result, true);
    }
}

void pump_js_channel(overlay_state& state, web_js_channel& ch) {
    if (state.quitting.load() || !ch.view) {
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    if (ch.in_flight > 0) {
        if (now - ch.last_dispatch < js_in_flight_watchdog) {
            return;
        }
        std::fprintf(stderr, "Sladar overlay: %s WebKit JS evaluation timed out after 5 s; resetting queue\n",
                     (&ch == &state.menu_js) ? "menu" : "overlay");
        ch.in_flight = 0;
    }

    js_call_job job;
    if (!ch.pending_control.empty()) {
        job = std::move(ch.pending_control.front());
        ch.pending_control.pop_front();
    } else if (!ch.pending_state.empty()) {
        job = std::move(ch.pending_state);
        ch.pending_state.clear();
    } else {
        return;
    }

    const bool is_menu = (&ch == &state.menu_js);
    ++ch.in_flight;
    ch.last_dispatch = now;
    if (is_menu) {
        state.menu_js_count.fetch_add(1, std::memory_order_relaxed);
        state.menu_js_in_flight_metric.store(ch.in_flight, std::memory_order_relaxed);
    } else {
        state.overlay_js_count.fetch_add(1, std::memory_order_relaxed);
        state.overlay_js_in_flight_metric.store(ch.in_flight, std::memory_order_relaxed);
    }

    const runtime_libs& libs = state.libs;
    const char* const_body = constant_js_bridge_body(job.fn_name);
    if (const_body && can_use_call_async_js(libs) &&
        libs.g_utf8_validate(job.payload.c_str(), static_cast<std::ptrdiff_t>(job.payload.size()), nullptr) != 0) {
        void* key = libs.g_variant_new_string("payload");
        void* val = libs.g_variant_new_string(job.payload.c_str());
        void* boxed = libs.g_variant_new_variant(val);
        void* entry = libs.g_variant_new_dict_entry(key, boxed);
        void* entries[1]{entry};
        void* dict = libs.g_variant_new_array(nullptr, entries, 1);
        libs.g_variant_ref_sink(dict);
        libs.webkit_web_view_call_async_javascript_function(
            ch.view, const_body, -1, dict, nullptr, nullptr, nullptr,
            is_menu ? &on_menu_js_call_done : &on_overlay_js_call_done, &state);
        libs.g_variant_unref(dict);
        return;
    }

    const std::string script = build_js_json_call(job.fn_name, job.payload);
    GAsyncReadyCallback done_cb = is_menu ? &on_menu_js_eval_done : &on_overlay_js_eval_done;
    if (libs.webkit_web_view_evaluate_javascript && libs.webkit_web_view_evaluate_javascript_finish) {
        libs.webkit_web_view_evaluate_javascript(ch.view, script.c_str(), static_cast<std::ptrdiff_t>(script.size()),
                                                 nullptr, nullptr, nullptr, done_cb, &state);
    } else {
        libs.webkit_web_view_run_javascript(ch.view, script.c_str(), nullptr, done_cb, &state);
    }
}

void enqueue_js_state(overlay_state& state, web_js_channel& ch, const char* fn_name, std::string payload) {
    if (state.quitting.load() || !ch.view || !fn_name) {
        return;
    }
    ch.pending_state = js_call_job{fn_name, std::move(payload)};
    pump_js_channel(state, ch);
}

void enqueue_js_control(overlay_state& state, web_js_channel& ch, const char* fn_name, std::string payload) {
    if (state.quitting.load() || !ch.view || !fn_name) {
        return;
    }
    if (ch.pending_control.size() >= max_queued_control_js) {
        ch.pending_control.pop_front();
    }
    ch.pending_control.push_back(js_call_job{fn_name, std::move(payload)});
    pump_js_channel(state, ch);
}

bool is_menu_visible(const overlay_state& state) {
    return state.menu_window != nullptr && state.libs.gtk_widget_get_visible(state.menu_window) != 0;
}

bool is_menu_focused(const overlay_state& state) {
    if (!is_menu_visible(state)) {
        return false;
    }
    if (state.libs.gtk_window_is_active) {
        return state.libs.gtk_window_is_active(state.menu_window) != 0;
    }
    return true;
}

void push_action_to_overlay(overlay_state& state, std::string_view action_json);

void sync_menu_active_to_overlay(overlay_state& state, bool active, bool force = false) {
    if (!state.overlay_view || state.quitting.load()) {
        return;
    }
    if (!force && state.menu_active_known && state.last_menu_active == active) {
        return;
    }
    state.menu_active_known = true;
    state.last_menu_active = active;
    push_action_to_overlay(state, active ? "{\"type\":\"menu-active\",\"active\":true}"
                                         : "{\"type\":\"menu-active\",\"active\":false}");
}

void push_direct_state_to_menu(overlay_state& state, bool force = false) {
    if (!state.menu_view || state.quitting.load() || !is_direct_memory_mode(state) || !is_menu_visible(state)) {
        return;
    }
    const bool focused = is_menu_focused(state);
    // Avoid jittering fpsHz into menu DOM when the menu window is unfocused behind CS2.
    const unsigned int reported_hz = focused ? state.direct_hz : 0U;
    const std::string payload = build_direct_menu_state_json(
        state.direct_snapshot, state.render_cfg, state.selected_player_id, reported_hz, state.direct_status,
        overlay_draw_width(state));
    state.last_direct_menu_push = std::chrono::steady_clock::now();
    state.last_direct_source_mode = state.direct_snapshot.source;
    state.last_direct_diagnostic =
        state.direct_snapshot.diagnostic.empty() ? state.direct_status : state.direct_snapshot.diagnostic;
    if (!force && payload == state.last_menu_payload) {
        return;
    }
    state.last_menu_payload = payload;
    enqueue_js_state(state, state.menu_js, "__sladarMenuState", payload);
}

void push_web_state_to_menu(overlay_state& state, bool force = false) {
    if (!state.menu_view || state.quitting.load() || !use_native_web_sse(state) || !is_menu_visible(state) ||
        state.overlay_view != nullptr) {
        return;
    }
    const bool focused = is_menu_focused(state);
    const unsigned int reported_hz = focused ? state.web_hz : 0U;
    const std::string payload = build_menu_state_json(
        state.web_snapshot, state.render_cfg, state.selected_player_id, reported_hz, state.web_status,
        overlay_draw_width(state), false, state.web_connected, state.web_attempted, state.web_map_report);
    state.last_web_menu_push = std::chrono::steady_clock::now();
    state.last_web_source_mode = state.web_snapshot.source;
    state.last_web_diagnostic =
        state.web_snapshot.diagnostic.empty() ? state.web_status : state.web_snapshot.diagnostic;
    if (!force && payload == state.last_menu_payload) {
        return;
    }
    state.last_menu_payload = payload;
    enqueue_js_state(state, state.menu_js, "__sladarMenuState", payload);
}

void push_direct_snapshot_to_overlay_view(overlay_state& state) {
    if (!state.overlay_view || state.quitting.load() || !is_direct_memory_mode(state) ||
        !state.render_cfg.show_radar || state.showing_waiting_page) {
        return;
    }
    std::string json = snapshot_json(state.direct_snapshot);
    enqueue_js_state(state, state.overlay_js, "__sladarOverlayDirectSnapshot", std::move(json));
    state.last_direct_web_push = std::chrono::steady_clock::now();
}

void queue_cairo_boxes_update(overlay_state& state, const radar_snapshot& next_snapshot) {
    void* target = state.boxes_area ? state.boxes_area : state.overlay_window;
    if (!target || !use_native_cairo_boxes(state)) {
        return;
    }
    const bool force_full = state.need_full_cairo_redraw || next_snapshot.source != state.last_drawn_snapshot.source;
    const double w = overlay_draw_width(state);
    const double h = overlay_draw_height(state);
    std::array<projected_enemy_box, 64> prev_boxes{};
    std::array<projected_enemy_box, 64> curr_boxes{};
    std::size_t prev_n = 0;
    std::size_t curr_n = 0;
    bool visual_changed = force_full;
    if (!force_full) {
        prev_n = compute_enemy_boxes_into(state.last_drawn_snapshot, state.render_cfg, w, h, prev_boxes.data(),
                                          prev_boxes.size());
        curr_n = compute_enemy_boxes_into(next_snapshot, state.render_cfg, w, h, curr_boxes.data(), curr_boxes.size());
        visual_changed = !enemy_boxes_visually_equal(prev_boxes.data(), prev_n, curr_boxes.data(), curr_n,
                                                     state.last_drawn_selected_id, state.selected_player_id);
    }
    if (visual_changed) {
        state.need_full_cairo_redraw = false;
        state.last_drawn_snapshot = next_snapshot;
        state.last_drawn_selected_id = state.selected_player_id;
        if (!force_full && state.libs.gtk_widget_queue_draw_area) {
            const dirty_rect dirty =
                compute_boxes_dirty_rect(prev_boxes.data(), prev_n, curr_boxes.data(), curr_n, w, h);
            if (!dirty.empty()) {
                state.libs.gtk_widget_queue_draw_area(target, dirty.x, dirty.y, dirty.width, dirty.height);
            }
        } else {
            state.libs.gtk_widget_queue_draw(target);
        }
    }
}

void poll_native_snapshot_on_ui_thread(overlay_state& state) {
    state.last_ui_heartbeat_ms.store(steady_ms_now(), std::memory_order_relaxed);
    state.stall_reported.store(false, std::memory_order_relaxed);
    state.ui_tick_count.fetch_add(1, std::memory_order_relaxed);

    if (state.quitting.load()) {
        return;
    }
    const auto now = std::chrono::steady_clock::now();

    if (is_direct_memory_mode(state)) {
        const std::uint64_t version = state.direct_runner.version();
        if (version == state.last_direct_version) {
            return;
        }
        state.last_direct_version = version;
        state.direct_runner.latest(state.direct_snapshot, state.direct_status, state.direct_hz);

        if (use_native_cairo_boxes(state)) {
            queue_cairo_boxes_update(state, state.direct_snapshot);
        }
        if (state.render_cfg.show_radar && state.overlay_view) {
            const bool mode_changed = state.direct_snapshot.source != state.last_direct_source_mode;
            if (mode_changed || (now - state.last_direct_web_push) >= std::chrono::milliseconds{40}) {
                push_direct_snapshot_to_overlay_view(state);
            }
        }

        if (is_menu_visible(state)) {
            const bool focused = is_menu_focused(state);
            const std::string& diag =
                state.direct_snapshot.diagnostic.empty() ? state.direct_status : state.direct_snapshot.diagnostic;
            const bool status_changed =
                state.direct_snapshot.source != state.last_direct_source_mode || diag != state.last_direct_diagnostic;
            if (status_changed || (focused && (now - state.last_direct_menu_push) >= std::chrono::milliseconds{500})) {
                push_direct_state_to_menu(state, status_changed);
            }
        }
        return;
    }

    if (use_native_web_sse(state)) {
        const std::uint64_t version = state.web_runner.version();
        if (version == state.last_web_version) {
            return;
        }
        state.last_web_version = version;
        state.web_runner.latest(state.web_snapshot, state.web_status, state.web_hz, state.web_connected,
                                state.web_attempted, state.web_map_report);

        if (use_native_cairo_boxes(state)) {
            queue_cairo_boxes_update(state, state.web_snapshot);
        }

        if (is_menu_visible(state) && !state.overlay_view) {
            const bool focused = is_menu_focused(state);
            const std::string& diag =
                state.web_snapshot.diagnostic.empty() ? state.web_status : state.web_snapshot.diagnostic;
            const bool status_changed =
                state.web_snapshot.source != state.last_web_source_mode || diag != state.last_web_diagnostic;
            if (status_changed || (focused && (now - state.last_web_menu_push) >= std::chrono::milliseconds{500})) {
                push_web_state_to_menu(state, status_changed);
            }
        }
    }
}

int on_overlay_tick(void*, void*, void* user_data) {
    auto* state = static_cast<overlay_state*>(user_data);
    if (!state || state->quitting.load() || !need_native_ui_pump(*state)) {
        if (state) {
            state->native_tick_id = 0;
        }
        return 0;
    }
    state->last_tick_at = std::chrono::steady_clock::now();
    poll_native_snapshot_on_ui_thread(*state);
    return 1;
}

int on_native_poll_timeout(void* user_data) {
    auto* state = static_cast<overlay_state*>(user_data);
    if (!state || state->quitting.load() || !need_native_ui_pump(*state)) {
        if (state) {
            state->native_timeout_id = 0;
        }
        return 0;
    }
    // Only poll from the fallback timer if GdkFrameClock ticks have paused (>= 150 ms).
    if (state->native_tick_id == 0 ||
        (std::chrono::steady_clock::now() - state->last_tick_at) >= std::chrono::milliseconds{150}) {
        poll_native_snapshot_on_ui_thread(*state);
    }
    return 1;
}

void stop_native_ui_pump(overlay_state& state) {
    if (state.native_tick_id != 0 && state.overlay_window && state.libs.gtk_widget_remove_tick_callback) {
        state.libs.gtk_widget_remove_tick_callback(state.overlay_window, state.native_tick_id);
        state.native_tick_id = 0;
    }
    cancel_source(state, state.native_timeout_id);
}

void start_native_ui_pump(overlay_state& state) {
    if (state.quitting.load()) {
        return;
    }
    if (state.overlay_window && state.libs.gtk_widget_add_tick_callback) {
        if (state.native_tick_id == 0) {
            state.native_tick_id =
                state.libs.gtk_widget_add_tick_callback(state.overlay_window, &on_overlay_tick, &state, nullptr);
        }
        if (state.native_timeout_id == 0) {
            state.native_timeout_id = state.libs.g_timeout_add(100, &on_native_poll_timeout, &state);
        }
    } else if (state.native_timeout_id == 0) {
        state.native_timeout_id = state.libs.g_timeout_add(8, &on_native_poll_timeout, &state);
    }
}

void flush_saved_config(overlay_state& state) {
    if (!state.config_dirty || state.settings_path.empty() || state.config_json.empty()) {
        return;
    }
    if (save_overlay_settings(state.settings_path, state.config_json)) {
        state.config_dirty = false;
    }
}

int on_save_config_timeout(void* user_data) {
    auto* state = static_cast<overlay_state*>(user_data);
    if (!state) {
        return 0;
    }
    state->save_source_id = 0;
    flush_saved_config(*state);
    return 0;
}

void schedule_config_save(overlay_state& state) {
    state.config_dirty = true;
    if (state.quitting.load() || state.save_source_id != 0) {
        return;
    }
    state.save_source_id = state.libs.g_timeout_add(save_debounce_ms, &on_save_config_timeout, &state);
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

void configure_webkit_context(const runtime_libs& libs, unsigned int memory_limit_mb) {
    if (libs.webkit_website_data_manager_set_memory_pressure_settings && libs.webkit_memory_pressure_settings_new &&
        libs.webkit_memory_pressure_settings_set_memory_limit && libs.webkit_memory_pressure_settings_free) {
        if (void* pressure = libs.webkit_memory_pressure_settings_new()) {
            // When --memory-limit-mb is 0 (default), run proactive GC / cache eviction around a
            // 384 MB soft target with kill_threshold = 0 (never kill the process). When the caller
            // specifies an explicit limit, enforce it normally.
            // Must be called BEFORE webkit_web_context_get_default() creates the network process,
            // and takes a single WebKitMemoryPressureSettings* argument (static API in WebKit2GTK).
            const unsigned int soft_limit = memory_limit_mb > 0 ? memory_limit_mb : 384U;
            libs.webkit_memory_pressure_settings_set_memory_limit(pressure, soft_limit);
            if (libs.webkit_memory_pressure_settings_set_conservative_threshold) {
                libs.webkit_memory_pressure_settings_set_conservative_threshold(pressure,
                                                                               memory_limit_mb > 0 ? 0.5 : 0.4);
            }
            if (libs.webkit_memory_pressure_settings_set_strict_threshold) {
                libs.webkit_memory_pressure_settings_set_strict_threshold(pressure, memory_limit_mb > 0 ? 0.8 : 0.7);
            }
            if (libs.webkit_memory_pressure_settings_set_kill_threshold) {
                libs.webkit_memory_pressure_settings_set_kill_threshold(pressure, memory_limit_mb > 0 ? 1.0 : 0.0);
            }
            if (libs.webkit_memory_pressure_settings_set_poll_interval) {
                libs.webkit_memory_pressure_settings_set_poll_interval(pressure, 5.0);
            }
            libs.webkit_website_data_manager_set_memory_pressure_settings(pressure);
            libs.webkit_memory_pressure_settings_free(pressure);
        }
    }
    if (!libs.webkit_web_context_get_default) {
        return;
    }
    void* context = libs.webkit_web_context_get_default();
    if (!context) {
        return;
    }
    if (libs.webkit_web_context_set_cache_model) {
        libs.webkit_web_context_set_cache_model(context, webkit_cache_model_document_viewer);
    }
}

void configure_low_resource_webkit_view(const runtime_libs& libs, void* view) {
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
    disable(libs.webkit_settings_set_enable_smooth_scrolling);
    disable(libs.webkit_settings_set_enable_developer_extras);
    disable(libs.webkit_settings_set_enable_write_console_messages_to_stdout);
    disable(libs.webkit_settings_set_enable_back_forward_navigation_gestures);
    disable(libs.webkit_settings_set_enable_java);
    disable(libs.webkit_settings_set_enable_plugins);
}

// Keep the overlay window 100% click-through at all times on both Wayland and X11.
void apply_overlay_click_through(overlay_state& state, bool force = false) {
    if (!state.overlay_window || state.quitting.load()) {
        return;
    }
    const runtime_libs& libs = state.libs;
    const int alloc_w =
        libs.gtk_widget_get_allocated_width ? libs.gtk_widget_get_allocated_width(state.overlay_window) : 0;
    const int alloc_h =
        libs.gtk_widget_get_allocated_height ? libs.gtk_widget_get_allocated_height(state.overlay_window) : 0;
    if (!force && state.last_shape_applied && alloc_w == state.last_shape_width &&
        alloc_h == state.last_shape_height && state.overlay_view_hidden == state.last_shape_view_hidden) {
        return;
    }
    state.last_shape_applied = true;
    state.last_shape_width = alloc_w;
    state.last_shape_height = alloc_h;
    state.last_shape_view_hidden = state.overlay_view_hidden;

    void* win_gdk = libs.gtk_widget_get_window(state.overlay_window);
    void* boxes_gdk = state.boxes_area ? libs.gtk_widget_get_window(state.boxes_area) : nullptr;
    void* view_gdk = state.overlay_view ? libs.gtk_widget_get_window(state.overlay_view) : nullptr;

    void* empty_region = libs.cairo_region_create();
    libs.gtk_widget_input_shape_combine_region(state.overlay_window, empty_region);
    if (state.overlay_stack) {
        libs.gtk_widget_input_shape_combine_region(state.overlay_stack, empty_region);
    }
    if (state.boxes_area) {
        libs.gtk_widget_input_shape_combine_region(state.boxes_area, empty_region);
    }
    if (state.overlay_view) {
        libs.gtk_widget_input_shape_combine_region(state.overlay_view, empty_region);
    }
    if (win_gdk) {
        libs.gdk_window_input_shape_combine_region(win_gdk, empty_region, 0, 0);
    }
    if (boxes_gdk && boxes_gdk != win_gdk) {
        libs.gdk_window_input_shape_combine_region(boxes_gdk, empty_region, 0, 0);
    }
    if (view_gdk && view_gdk != win_gdk && view_gdk != boxes_gdk) {
        libs.gdk_window_input_shape_combine_region(view_gdk, empty_region, 0, 0);
    }
    libs.cairo_region_destroy(empty_region);

    if (state.backend == active_backend::x11) {
        x11_apply_xshape_input(libs, state.gdk_display, state.xdisplay, state.xid, state.xshape_available, true);
    } else {
        // Trigger a frame commit so Wayland applies wl_surface_set_input_region immediately.
        libs.gtk_widget_queue_draw(state.overlay_window);
    }
}

void push_config_to_overlay(overlay_state& state) {
    if (!state.overlay_view || state.quitting.load() || state.config_json.empty()) {
        return;
    }
    std::string envelope = "{\"type\":\"config\",\"config\":" + state.config_json + "}";
    enqueue_js_control(state, state.overlay_js, "__sladarOverlayApply", std::move(envelope));
}

void push_action_to_overlay(overlay_state& state, std::string_view action_json) {
    if (!state.overlay_view || state.quitting.load()) {
        return;
    }
    enqueue_js_control(state, state.overlay_js, "__sladarOverlayApply", std::string{action_json});
}

void set_menu_visible(overlay_state& state, bool visible) {
    if (!state.menu_window || state.quitting.load()) {
        return;
    }
    if (visible) {
        state.libs.gtk_widget_show_all(state.menu_window);
        state.libs.gtk_window_present(state.menu_window);
        sync_menu_active_to_overlay(state, true);
        if (is_direct_memory_mode(state)) {
            push_direct_state_to_menu(state, true);
        } else if (state.overlay_view) {
            push_action_to_overlay(state, "{\"type\":\"ping\"}");
        } else if (use_native_web_sse(state)) {
            push_web_state_to_menu(state, true);
        }
    } else {
        state.menu_js.pending_state.clear();
        state.libs.gtk_widget_hide(state.menu_window);
        sync_menu_active_to_overlay(state, false);
    }
}

void request_shutdown(overlay_state& state, void* already_destroying_widget = nullptr) {
    if (state.quitting.exchange(true)) {
        return;
    }
    stop_native_ui_pump(state);
    state.direct_runner.stop();
    state.web_runner.stop();
    if (state.x11_hotkeys) {
        state.x11_hotkeys->stop();
    }
    cancel_source(state, state.retry_source_id);
    cancel_source(state, state.menu_reload_source_id);
    cancel_source(state, state.save_source_id);
    cancel_source(state, state.debug_source_id);
    flush_saved_config(state);

    state.overlay_js.clear_pending();
    state.menu_js.clear_pending();
    state.overlay_js.view = nullptr;
    state.menu_js.view = nullptr;

    void* menu_win = state.menu_window;
    void* overlay_win = state.overlay_window;
    state.menu_window = nullptr;
    state.menu_view = nullptr;
    state.overlay_window = nullptr;
    state.overlay_stack = nullptr;
    state.boxes_area = nullptr;
    state.overlay_view = nullptr;

    if (menu_win && menu_win != already_destroying_widget) {
        state.libs.gtk_widget_destroy(menu_win);
    }
    if (overlay_win && overlay_win != already_destroying_widget) {
        state.libs.gtk_widget_destroy(overlay_win);
    }
    if (state.main_loop_running) {
        state.main_loop_running = false;
        state.libs.gtk_main_quit();
    }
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
        state.target_rect = geometry_spec{state.monitor_rect.width, state.monitor_rect.height, state.monitor_rect.x,
                                          state.monitor_rect.y};
    }
    return true;
}

void apply_monitor_resolution(overlay_state& state) {
    if (!state.overlay_window || state.quitting.load()) {
        return;
    }
    const runtime_libs& libs = state.libs;
    if (state.backend == active_backend::wayland_layer_shell) {
        wayland_layer_apply_geometry(libs, state.overlay_window, state.monitor, state.fullscreen, state.target_rect);
        return;
    }

    libs.gtk_window_set_default_size(state.overlay_window, state.target_rect.width, state.target_rect.height);
    libs.gtk_window_resize(state.overlay_window, state.target_rect.width, state.target_rect.height);
    if (state.backend == active_backend::x11) {
        libs.gtk_window_move(state.overlay_window, state.target_rect.x, state.target_rect.y);
    }
    if (state.fullscreen) {
        if (state.screen && state.monitor_index >= 0) {
            libs.gtk_window_fullscreen_on_monitor(state.overlay_window, state.screen, state.monitor_index);
        } else {
            libs.gtk_window_fullscreen(state.overlay_window);
        }
    }
}

void on_overlay_title_notify(void* web_view, void*, void* user_data);
int on_overlay_load_failed(void* web_view, int, const char* failing_uri, const GError* error, void* user_data);
void on_overlay_load_changed(void* web_view, int load_event, void* user_data);
void on_overlay_web_process_terminated(void*, int reason, void* user_data);
int on_context_menu(void*, void*, void*, void*, void*);
void* on_create_view(void*, void*, void*);

// Positions overlay_view inside GtkOverlay: exact minimap_size x minimap_size corner widget in
// minimap mode (26x smaller than 1080p so WebKit never repaints the full monitor), or full-monitor
// in fullscreen radar / HTTPS fallback mode.
int on_overlay_child_position(void*, void* child, GdkRectangle* allocation, void* user_data) {
    const auto* state = static_cast<const overlay_state*>(user_data);
    if (!state || !allocation || child != state->overlay_view) {
        return 0;
    }
    const int win_w = static_cast<int>(std::lround(overlay_draw_width(*state)));
    const int win_h = static_cast<int>(std::lround(overlay_draw_height(*state)));
    const bool native_boxes_capable = is_direct_memory_mode(*state) || state->http_url_supported;
    if (native_boxes_capable && state->render_cfg.show_radar && state->render_cfg.radar_layout != "fullscreen") {
        constexpr int margin = 18;
        const int max_dim = std::max(160, std::min(win_w, win_h) - margin * 2);
        const int size = std::clamp(state->render_cfg.minimap_size, 160, std::min(560, max_dim));
        const bool is_right =
            state->render_cfg.minimap_position == "top-right" || state->render_cfg.minimap_position == "bottom-right";
        const bool is_bottom =
            state->render_cfg.minimap_position == "bottom-left" || state->render_cfg.minimap_position == "bottom-right";
        allocation->width = size;
        allocation->height = size;
        allocation->x = is_right ? std::max(0, win_w - size - margin) : margin;
        allocation->y = is_bottom ? std::max(0, win_h - size - margin) : margin;
        return 1;
    }
    allocation->x = 0;
    allocation->y = 0;
    allocation->width = std::max(1, win_w);
    allocation->height = std::max(1, win_h);
    return 1;
}

// Lazily creates overlay_view only when 2D Radar, HTTPS fallback, or Hosting actually needs a WebView.
// Enemy Boxes render natively via Cairo on boxes_area (zero full-screen WebKit backing store).
void ensure_overlay_view(overlay_state& state) {
    if (state.overlay_view || !state.overlay_stack || state.quitting.load()) {
        return;
    }
    const runtime_libs& libs = state.libs;
    void* overlay_mgr = libs.webkit_user_content_manager_new();
    void* overlay_css = libs.webkit_user_style_sheet_new(overlay_view_stylesheet, webkit_inject_top_frame,
                                                         webkit_style_level_user, nullptr, nullptr);
    libs.webkit_user_content_manager_add_style_sheet(overlay_mgr, overlay_css);
    libs.webkit_user_style_sheet_unref(overlay_css);

    const bool native_boxes_capable = is_direct_memory_mode(state) || state.http_url_supported;
    const std::string overlay_js = build_overlay_init_script(state.config_json, native_boxes_capable);
    void* overlay_script = libs.webkit_user_script_new(overlay_js.c_str(), webkit_inject_top_frame,
                                                       webkit_script_at_document_start, nullptr, nullptr);
    libs.webkit_user_content_manager_add_script(overlay_mgr, overlay_script);
    libs.webkit_user_script_unref(overlay_script);

    void* overlay_view = libs.webkit_web_view_new_with_user_content_manager(overlay_mgr);
    libs.g_object_unref(overlay_mgr);
    state.overlay_view = overlay_view;
    state.overlay_js.view = overlay_view;
    state.overlay_view_hidden = false;
    configure_low_resource_webkit_view(libs, overlay_view);

    const GdkRGBA transparent{0.0, 0.0, 0.0, 0.0};
    libs.webkit_web_view_set_background_color(overlay_view, &transparent);

    connect_signal(libs, overlay_view, "notify::title", &on_overlay_title_notify, &state);
    connect_signal(libs, overlay_view, "load-failed", &on_overlay_load_failed, &state);
    connect_signal(libs, overlay_view, "load-changed", &on_overlay_load_changed, &state);
    connect_signal(libs, overlay_view, "web-process-terminated", &on_overlay_web_process_terminated, &state);
    connect_signal(libs, overlay_view, "context-menu", &on_context_menu, &state);
    connect_signal(libs, overlay_view, "create", &on_create_view, &state);

    libs.gtk_overlay_add_overlay(state.overlay_stack, overlay_view);
    if (libs.gtk_overlay_set_overlay_pass_through) {
        libs.gtk_overlay_set_overlay_pass_through(state.overlay_stack, overlay_view, 1);
    }
    if (!need_overlay_view(state)) {
        libs.gtk_widget_hide(overlay_view);
        state.overlay_view_hidden = true;
    } else {
        libs.gtk_widget_show(overlay_view);
        state.overlay_view_hidden = false;
    }
    if (libs.gtk_widget_queue_resize) {
        libs.gtk_widget_queue_resize(state.overlay_stack);
    }
    apply_overlay_click_through(state, true);
}

void sync_data_source_and_render_mode(overlay_state& state, bool force_menu_refresh = false) {
    if (state.quitting.load()) {
        return;
    }
    const bool want_direct = is_direct_memory_mode(state);
    const bool want_web_sse = use_native_web_sse(state);
    const bool want_view = need_overlay_view(state);
    const bool was_direct_running = state.direct_runner.is_running();
    const bool was_web_running = state.web_runner.is_running();
    const bool was_view_hidden = state.overlay_view_hidden || !state.overlay_view;

    if (want_direct) {
        if (was_web_running) {
            state.web_runner.stop();
            state.web_snapshot = radar_snapshot{};
            state.web_status.clear();
            state.web_map_report.clear();
            state.web_hz = 0;
            state.web_connected = false;
            state.web_attempted = false;
            state.last_web_version = 0;
            state.last_web_diagnostic.clear();
            state.last_web_source_mode = source_mode::waiting;
        }
        state.direct_runner.start(nullptr, nullptr, state.render_cfg.poll_ms, !state.render_cfg.show_radar);
    } else if (was_direct_running) {
        state.direct_runner.stop();
        state.direct_snapshot = radar_snapshot{};
        state.direct_status.clear();
        state.direct_hz = 0;
        state.last_direct_version = 0;
        state.last_direct_diagnostic.clear();
        state.last_direct_source_mode = source_mode::waiting;
    }

    if (want_web_sse) {
        state.web_runner.start(state.options.url);
    } else if (was_web_running) {
        state.web_runner.stop();
        state.web_snapshot = radar_snapshot{};
        state.web_status.clear();
        state.web_map_report.clear();
        state.web_hz = 0;
        state.web_connected = false;
        state.web_attempted = false;
        state.last_web_version = 0;
        state.last_web_diagnostic.clear();
        state.last_web_source_mode = source_mode::waiting;
    }

    if (need_native_ui_pump(state)) {
        start_native_ui_pump(state);
    } else {
        stop_native_ui_pump(state);
    }

    if (!want_view) {
        cancel_source(state, state.retry_source_id);
        state.overlay_js.clear_pending();
        state.need_full_cairo_redraw = true;
        if (state.overlay_view) {
            // Destroy the overlay WebView completely when 2D Radar is off so its WebKitWebProcess,
            // SSE stream, and backing store free immediately (native Cairo boxes stay active).
            void* old_view = state.overlay_view;
            state.overlay_view = nullptr;
            state.overlay_js.view = nullptr;
            state.overlay_js.in_flight = 0;
            state.overlay_js_in_flight_metric.store(0, std::memory_order_relaxed);
            state.overlay_load_started = false;
            state.overlay_loaded_once = false;
            state.showing_waiting_page = false;
            state.overlay_view_hidden = true;
            state.menu_active_known = false;
            state.libs.gtk_widget_destroy(old_view);
            if (!state.fullscreen) {
                apply_monitor_resolution(state);
            }
            apply_overlay_click_through(state, true);
        }
    } else {
        ensure_overlay_view(state);
        if (state.overlay_view && state.overlay_view_hidden) {
            state.libs.gtk_widget_show(state.overlay_view);
            state.overlay_view_hidden = false;
            apply_overlay_click_through(state, true);
        }
        if (state.overlay_stack && state.libs.gtk_widget_queue_resize) {
            state.libs.gtk_widget_queue_resize(state.overlay_stack);
        }
        if (state.overlay_view && (!state.overlay_load_started || state.showing_waiting_page)) {
            state.overlay_load_started = true;
            state.showing_waiting_page = false;
            state.last_load_error.clear();
            state.libs.webkit_web_view_load_uri(state.overlay_view, state.options.url.c_str());
        }
    }

    state.need_full_cairo_redraw = true;
    if (state.boxes_area) {
        state.libs.gtk_widget_queue_draw(state.boxes_area);
    } else if (state.overlay_window) {
        state.libs.gtk_widget_queue_draw(state.overlay_window);
    }

    const bool mode_transitioned =
        (want_direct != was_direct_running) || (want_web_sse != was_web_running) || (want_view == was_view_hidden);
    if (want_direct) {
        if (!was_direct_running) {
            state.last_direct_version = state.direct_runner.version();
            state.direct_runner.latest(state.direct_snapshot, state.direct_status, state.direct_hz);
        }
        if (mode_transitioned || force_menu_refresh) {
            push_direct_state_to_menu(state, true);
        }
        if (state.render_cfg.show_radar && mode_transitioned) {
            push_direct_snapshot_to_overlay_view(state);
        }
    } else if (want_web_sse) {
        if (!was_web_running) {
            state.last_web_version = state.web_runner.version();
            state.web_runner.latest(state.web_snapshot, state.web_status, state.web_hz, state.web_connected,
                                    state.web_attempted, state.web_map_report);
        }
        if (!state.overlay_view && (mode_transitioned || force_menu_refresh)) {
            push_web_state_to_menu(state, true);
        } else if (state.overlay_view && (was_direct_running || mode_transitioned)) {
            push_action_to_overlay(state, "{\"type\":\"ping\"}");
        }
    } else if (was_direct_running) {
        push_action_to_overlay(state, "{\"type\":\"ping\"}");
    }
}

void handle_remote_command(overlay_state& state, remote_command cmd) {
    switch (cmd) {
        case remote_command::toggle_menu:
            if (state.menu_window) {
                set_menu_visible(state, state.libs.gtk_widget_get_visible(state.menu_window) == 0);
            }
            break;
        case remote_command::show_menu:
            set_menu_visible(state, true);
            break;
        case remote_command::hide_menu:
            set_menu_visible(state, false);
            break;
        case remote_command::reload:
            if (is_direct_memory_mode(state) && !state.quitting.load()) {
                state.direct_runner.stop();
                state.direct_snapshot = radar_snapshot{};
                state.direct_hz = 0;
                state.last_direct_version = 0;
                state.direct_runner.start(nullptr, nullptr, state.render_cfg.poll_ms, !state.render_cfg.show_radar);
                start_native_ui_pump(state);
                push_direct_state_to_menu(state, true);
            } else if (use_native_web_sse(state) && !state.quitting.load()) {
                state.web_runner.stop();
                state.web_snapshot = radar_snapshot{};
                state.web_hz = 0;
                state.last_web_version = 0;
                state.web_runner.start(state.options.url);
                start_native_ui_pump(state);
                push_web_state_to_menu(state, true);
            }
            if (state.overlay_view && !state.quitting.load() && need_overlay_view(state)) {
                state.overlay_load_started = true;
                state.showing_waiting_page = false;
                state.libs.webkit_web_view_load_uri(state.overlay_view, state.options.url.c_str());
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

int on_overlay_draw(void*, void* cr, void* user_data) {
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

int on_boxes_draw(void* widget, void* cr, void* user_data) {
    const auto* state = static_cast<const overlay_state*>(user_data);
    if (!state) {
        return 0;
    }
    state->libs.cairo_save(cr);
    state->libs.cairo_set_source_rgba(cr, 0.0, 0.0, 0.0, 0.0);
    state->libs.cairo_set_operator(cr, cairo_operator_clear);
    state->libs.cairo_paint(cr);
    state->libs.cairo_restore(cr);

    if (!use_native_cairo_boxes(*state)) {
        return 1;
    }
    const_cast<overlay_state*>(state)->draw_count.fetch_add(1, std::memory_order_relaxed);
    double width = overlay_draw_width(*state);
    double height = overlay_draw_height(*state);
    if (widget && state->libs.gtk_widget_get_allocated_width && state->libs.gtk_widget_get_allocated_height) {
        const int aw = state->libs.gtk_widget_get_allocated_width(widget);
        const int ah = state->libs.gtk_widget_get_allocated_height(widget);
        if (aw > 1 && ah > 1) {
            width = static_cast<double>(aw);
            height = static_cast<double>(ah);
        }
    }
    draw_cairo_boxes(state->libs, cr, state->cached_font_face, width, height, active_cairo_snapshot(*state),
                     state->render_cfg, state->selected_player_id);
    return 1;
}

void on_screen_changed(void* widget, void*, void* user_data) {
    const auto* state = static_cast<const overlay_state*>(user_data);
    if (state) {
        apply_rgba_visual(state->libs, widget);
    }
}

void on_monitors_or_size_changed(void*, void* user_data) {
    auto* state = static_cast<overlay_state*>(user_data);
    if (!state || state->quitting.load() || !state->fullscreen) {
        return;
    }
    std::string ignored_error;
    if (resolve_monitor(*state, ignored_error)) {
        state->need_full_cairo_redraw = true;
        apply_monitor_resolution(*state);
        apply_overlay_click_through(*state, true);
    }
}

void on_overlay_size_allocate(void*, void*, void* user_data) {
    auto* state = static_cast<overlay_state*>(user_data);
    if (state && !state->quitting.load()) {
        state->need_full_cairo_redraw = true;
        apply_overlay_click_through(*state);
    }
}

int on_overlay_map_or_state(void*, void*, void* user_data) {
    auto* state = static_cast<overlay_state*>(user_data);
    if (state && !state->quitting.load()) {
        apply_overlay_click_through(*state);
        if (state->backend == active_backend::x11) {
            const auto now = std::chrono::steady_clock::now();
            if (now - state->last_x11_raise >= x11_raise_min_interval) {
                state->last_x11_raise = now;
                x11_assert_above_stacking(state->libs, state->gdk_display, state->xdisplay, state->xid, state->atoms);
            }
        }
    }
    return 0;
}

void on_any_window_destroy(void* widget, void* user_data) {
    if (auto* state = static_cast<overlay_state*>(user_data)) {
        request_shutdown(*state, widget);
    }
}

int on_menu_focus_in(void*, void*, void* user_data) {
    if (auto* state = static_cast<overlay_state*>(user_data); state && !state->quitting.load()) {
        sync_menu_active_to_overlay(*state, true);
        if (is_direct_memory_mode(*state)) {
            push_direct_state_to_menu(*state, true);
        } else if (state->overlay_view) {
            push_action_to_overlay(*state, "{\"type\":\"ping\"}");
        } else if (use_native_web_sse(*state)) {
            push_web_state_to_menu(*state, true);
        }
    }
    return 0;
}

int on_menu_focus_out(void*, void*, void* user_data) {
    if (auto* state = static_cast<overlay_state*>(user_data); state && !state->quitting.load()) {
        sync_menu_active_to_overlay(*state, false);
    }
    return 0;
}

void on_menu_title_notify(void* web_view, void*, void* user_data) {
    auto* state = static_cast<overlay_state*>(user_data);
    if (!state || state->quitting.load()) {
        return;
    }
    const char* title = state->libs.webkit_web_view_get_title(web_view);
    if (!title) {
        return;
    }
    const auto message = parse_bridge_title(title);
    if (!message) {
        return;
    }
    if (message->kind == "CONFIG") {
        if (looks_like_json_object(message->payload)) {
            const bool changed = message->payload != state->config_json;
            state->config_json = message->payload;
            state->render_cfg = parse_overlay_render_config(state->config_json);
            if (changed) {
                schedule_config_save(*state);
            }
            push_config_to_overlay(*state);
            sync_data_source_and_render_mode(*state);
        }
    } else if (message->kind == "ACTION") {
        if (looks_like_json_object(message->payload)) {
            if (parse_select_player_action(message->payload, state->selected_player_id)) {
                if (use_native_cairo_boxes(*state)) {
                    state->need_full_cairo_redraw = true;
                    if (state->boxes_area) {
                        state->libs.gtk_widget_queue_draw(state->boxes_area);
                    } else if (state->overlay_window) {
                        state->libs.gtk_widget_queue_draw(state->overlay_window);
                    }
                }
                if (is_direct_memory_mode(*state)) {
                    push_direct_state_to_menu(*state, true);
                } else if (!state->overlay_view && use_native_web_sse(*state)) {
                    push_web_state_to_menu(*state, true);
                }
            } else if (message->payload.find("\"ping\"") != std::string::npos) {
                if (is_direct_memory_mode(*state)) {
                    push_direct_state_to_menu(*state, true);
                } else if (!state->overlay_view && use_native_web_sse(*state)) {
                    push_web_state_to_menu(*state, true);
                }
            } else if (message->payload.find("\"hosting-req\"") != std::string::npos) {
                ensure_overlay_view(*state);
                if (state->overlay_view && !state->overlay_load_started) {
                    state->overlay_load_started = true;
                    state->libs.webkit_web_view_load_uri(state->overlay_view, state->options.url.c_str());
                }
            }
            push_action_to_overlay(*state, message->payload);
        }
    } else if (message->kind == "HOST_CMD") {
        if (message->payload.find("\"hide-menu\"") != std::string::npos) {
            set_menu_visible(*state, false);
        } else if (message->payload.find("\"reload\"") != std::string::npos) {
            handle_remote_command(*state, remote_command::reload);
        } else if (message->payload.find("\"quit\"") != std::string::npos) {
            request_shutdown(*state);
        }
    }
}

void on_overlay_title_notify(void* web_view, void*, void* user_data) {
    auto* state = static_cast<overlay_state*>(user_data);
    if (!state || state->quitting.load() || !state->menu_view) {
        return;
    }
    const char* title = state->libs.webkit_web_view_get_title(web_view);
    if (!title) {
        return;
    }
    const auto message = parse_bridge_title(title);
    if (!message || !looks_like_json_object(message->payload)) {
        return;
    }
    if (message->kind == "STATE") {
        if (is_direct_memory_mode(*state) || !is_menu_visible(*state)) {
            return;
        }
        if (!is_menu_focused(*state) &&
            (std::chrono::steady_clock::now() - state->last_direct_menu_push) < std::chrono::milliseconds{2000}) {
            return;
        }
        if (message->payload == state->last_menu_payload) {
            return;
        }
        state->last_menu_payload = message->payload;
        state->last_direct_menu_push = std::chrono::steady_clock::now();
        enqueue_js_state(*state, state->menu_js, "__sladarMenuState", message->payload);
    } else if (message->kind == "HOSTING_RES") {
        enqueue_js_control(*state, state->menu_js, "__sladarMenuHostingRes", message->payload);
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
        handle_remote_command(*state, remote_command::toggle_menu);
    }
    return 1;
}

int on_control_socket_ready(int, int, void* user_data) {
    auto* state = static_cast<overlay_state*>(user_data);
    if (!state || state->quitting.load()) {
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
        if (state->quitting.load()) {
            state->ipc_source_id = 0;
            return 0;
        }
    }
    return 1;
}

int on_hotkey_toggle_idle(void* user_data) {
    if (auto* state = static_cast<overlay_state*>(user_data); state && !state->quitting.load()) {
        handle_remote_command(*state, remote_command::toggle_menu);
    }
    return 0;
}

int on_retry_load(void* user_data) {
    auto* state = static_cast<overlay_state*>(user_data);
    if (!state) {
        return 0;
    }
    state->retry_source_id = 0;
    if (state->quitting.load() || !state->overlay_view || !need_overlay_view(*state)) {
        return 0;
    }
    state->overlay_load_started = true;
    state->libs.webkit_web_view_load_uri(state->overlay_view, state->options.url.c_str());
    return 0;
}

void schedule_retry(overlay_state& state, unsigned int delay_ms) {
    if (state.quitting.load() || state.retry_source_id != 0) {
        return;
    }
    state.retry_source_id = state.libs.g_timeout_add(delay_ms, &on_retry_load, &state);
}

int on_web_debug_timeout(void* user_data) {
    auto* state = static_cast<overlay_state*>(user_data);
    if (!state || state->quitting.load()) {
        if (state) {
            state->debug_source_id = 0;
        }
        return 0;
    }
    if (!is_direct_memory_mode(*state)) {
        const unsigned long rss_mb = read_self_rss_mb();
        const unsigned long webkit_rss_mb = read_child_webkit_rss_mb();
        std::fprintf(stderr,
                     "Sladar overlay [debug/web]: sse_hz=%u draws=%llu menu_js=%llu(in_flight=%d) "
                     "overlay_js=%llu(in_flight=%d) rss=%luMB webkit_rss=%luMB\n",
                     state->web_hz, static_cast<unsigned long long>(state->draw_count.load(std::memory_order_relaxed)),
                     static_cast<unsigned long long>(state->menu_js_count.load(std::memory_order_relaxed)),
                     state->menu_js_in_flight_metric.load(std::memory_order_relaxed),
                     static_cast<unsigned long long>(state->overlay_js_count.load(std::memory_order_relaxed)),
                     state->overlay_js_in_flight_metric.load(std::memory_order_relaxed), rss_mb, webkit_rss_mb);
    }
    return 1;
}

int on_menu_reload_timeout(void* user_data) {
    auto* state = static_cast<overlay_state*>(user_data);
    if (!state) {
        return 0;
    }
    state->menu_reload_source_id = 0;
    if (state->quitting.load() || !state->menu_view) {
        return 0;
    }
    state->last_menu_payload.clear();
    const std::string menu_html = build_imgui_menu_html(state->config_json, state->options.url);
    state->libs.webkit_web_view_load_html(state->menu_view, menu_html.c_str(), state->options.url.c_str());
    return 0;
}

int on_overlay_load_failed(void* web_view, int, const char* failing_uri, const GError* error, void* user_data) {
    auto* state = static_cast<overlay_state*>(user_data);
    if (!state || state->quitting.load() || !state->overlay_view) {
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
    if (!need_overlay_view(*state)) {
        // Standalone native Cairo Enemy Box mode runs without requiring the overlay WebView.
        state->overlay_load_started = false;
        state->showing_waiting_page = true;
        state->last_load_error = detail;
        return 1;
    }
    state->overlay_load_started = false;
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

void on_overlay_load_changed(void* web_view, int load_event, void* user_data) {
    auto* state = static_cast<overlay_state*>(user_data);
    if (!state || state->quitting.load() || load_event != webkit_load_finished) {
        return;
    }
    const char* uri = state->libs.webkit_web_view_get_uri(web_view);
    if (!uri || std::string_view{uri}.starts_with("about:")) {
        return;
    }
    const bool recovered = state->showing_waiting_page;
    state->overlay_loaded_once = true;
    state->showing_waiting_page = false;
    state->last_load_error.clear();
    cancel_source(*state, state->retry_source_id);
    if (recovered) {
        std::fprintf(stderr, "Sladar overlay: connected to %s\n", uri);
    }
    push_config_to_overlay(*state);
    sync_menu_active_to_overlay(*state, is_menu_focused(*state), true);
    if (is_direct_memory_mode(*state) && state->render_cfg.show_radar) {
        push_direct_snapshot_to_overlay_view(*state);
    } else if (!is_direct_memory_mode(*state)) {
        push_action_to_overlay(*state, "{\"type\":\"ping\"}");
    }
}

void on_overlay_web_process_terminated(void*, int reason, void* user_data) {
    auto* state = static_cast<overlay_state*>(user_data);
    if (!state || state->quitting.load()) {
        return;
    }
    const char* label = "terminated";
    if (reason == webkit_process_crashed) {
        label = "crashed";
    } else if (reason == webkit_process_oom) {
        label = "exceeded memory limit";
    }
    std::fprintf(stderr, "Sladar overlay: overlay WebKit web process %s\n", label);
    state->overlay_js.clear_pending();
    state->overlay_js.in_flight = 0;
    state->overlay_js_in_flight_metric.store(0, std::memory_order_relaxed);
    state->overlay_load_started = false;
    state->overlay_loaded_once = false;
    state->showing_waiting_page = false;
    state->menu_active_known = false;
    if (need_overlay_view(*state)) {
        schedule_retry(*state, crash_reload_delay_ms);
    }
}

void on_menu_web_process_terminated(void*, int reason, void* user_data) {
    auto* state = static_cast<overlay_state*>(user_data);
    if (!state || state->quitting.load()) {
        return;
    }
    const char* label = "terminated";
    if (reason == webkit_process_crashed) {
        label = "crashed";
    } else if (reason == webkit_process_oom) {
        label = "exceeded memory limit";
    }
    std::fprintf(stderr, "Sladar overlay: ImGui menu WebKit web process %s; reloading\n", label);
    state->menu_js.clear_pending();
    state->menu_js.in_flight = 0;
    state->menu_js_in_flight_metric.store(0, std::memory_order_relaxed);
    state->last_menu_payload.clear();
    if (state->menu_reload_source_id == 0) {
        state->menu_reload_source_id =
            state->libs.g_timeout_add(crash_reload_delay_ms, &on_menu_reload_timeout, state);
    }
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

    if (state.options.command != remote_command::none) {
        if (!send_remote_command(state.options.socket_path, state.options.command, error)) {
            std::fprintf(stderr, "Sladar overlay: %s\n", error.c_str());
            return 1;
        }
        return 0;
    }

    state.fullscreen = !state.options.geometry.has_value();
    {
        http_endpoint ep;
        state.http_url_supported = parse_http_endpoint(state.options.url, ep);
    }
    state.settings_path = default_settings_path();
    if (const auto loaded = load_overlay_settings(state.settings_path)) {
        state.config_json = *loaded;
    } else {
        state.config_json = default_overlay_config_json;
    }
    state.config_json =
        apply_cli_source_overrides(state.config_json, state.options.source_override, state.options.poll_ms_override);
    state.render_cfg = parse_overlay_render_config(state.config_json);

    // Disable WebKit2GTK DMA-BUF & GPU compositing BEFORE dlopen/gtk_init on both Wayland and X11.
    // On GTK3 (webkit2gtk-4.1) with transparent layer-shell/X11 windows, the DMA-BUF/GL accelerated
    // backing store breaks per-pixel alpha transparency (rendering a solid grey box) and can trigger
    // NVIDIA/Mesa swapchain freezes. Callers can still override any variable explicitly (overwrite = 0).
    setenv("WEBKIT_DISABLE_DMABUF_RENDERER", "1", 0);
    setenv("WEBKIT_DISABLE_COMPOSITING_MODE", "1", 0);
    setenv("__NV_DISABLE_EXPLICIT_SYNC", "1", 0);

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
        state.libs.resolve_x11();
    } else {
        std::fprintf(stderr, "Sladar overlay: unsupported GDK display backend (Wayland or X11 required)\n");
        return 1;
    }

    // -------------------------------------------------------------------------
    // Window 1: Full-monitor transparent click-through overlay
    // -------------------------------------------------------------------------
    void* overlay_win = libs.gtk_window_new(gtk_window_toplevel);
    state.overlay_window = overlay_win;
    libs.gtk_window_set_title(overlay_win, "Sladar overlay");
    libs.gtk_window_set_decorated(overlay_win, 0);
    libs.gtk_window_set_resizable(overlay_win, 1);
    libs.gtk_widget_set_app_paintable(overlay_win, 1);

    state.screen = libs.gtk_widget_get_screen(overlay_win);
    apply_rgba_visual(libs, overlay_win);
    if (state.screen && !libs.gdk_screen_is_composited(state.screen)) {
        std::fprintf(stderr, "Sladar overlay: no compositor detected; transparent regions will render opaque\n");
    }

    if (!resolve_monitor(state, error)) {
        std::fprintf(stderr, "Sladar overlay: %s\n", error.c_str());
        libs.gtk_widget_destroy(overlay_win);
        return 1;
    }

    if (state.backend == active_backend::wayland_layer_shell) {
        wayland_layer_init_window(libs, overlay_win, state.monitor, state.fullscreen, state.target_rect, false);
    } else {
        libs.gtk_window_set_keep_above(overlay_win, 1);
        libs.gtk_window_stick(overlay_win);
        libs.gtk_window_set_skip_taskbar_hint(overlay_win, 1);
        libs.gtk_window_set_skip_pager_hint(overlay_win, 1);
        libs.gtk_window_set_accept_focus(overlay_win, 0);
        libs.gtk_window_set_focus_on_map(overlay_win, 0);
        apply_monitor_resolution(state);
    }

    if (libs.cairo_toy_font_face_create) {
        state.cached_font_face =
            libs.cairo_toy_font_face_create("sans-serif", cairo_font_slant_normal, cairo_font_weight_bold);
    }

    connect_signal(libs, overlay_win, "screen-changed", &on_screen_changed, &state);
    connect_signal(libs, overlay_win, "draw", &on_overlay_draw, &state);
    connect_signal(libs, overlay_win, "size-allocate", &on_overlay_size_allocate, &state);
    connect_signal(libs, overlay_win, "map-event", &on_overlay_map_or_state, &state);
    connect_signal(libs, overlay_win, "window-state-event", &on_overlay_map_or_state, &state);
    connect_signal(libs, overlay_win, "destroy", &on_any_window_destroy, &state);
    if (state.screen) {
        connect_signal(libs, state.screen, "monitors-changed", &on_monitors_or_size_changed, &state);
        connect_signal(libs, state.screen, "size-changed", &on_monitors_or_size_changed, &state);
    }

    configure_webkit_context(libs, state.options.memory_limit_mb);

    // GtkOverlay holds the full-monitor native Cairo Enemy Boxes drawing area as its main child
    // and the optional compact 280x280 corner minimap (or fullscreen radar) WebView as an overlay child.
    state.overlay_stack = libs.gtk_overlay_new();
    state.boxes_area = libs.gtk_drawing_area_new();
    libs.gtk_widget_set_app_paintable(state.boxes_area, 1);
    connect_signal(libs, state.boxes_area, "draw", &on_boxes_draw, &state);
    connect_signal(libs, state.overlay_stack, "get-child-position", &on_overlay_child_position, &state);
    libs.gtk_container_add(state.overlay_stack, state.boxes_area);
    libs.gtk_container_add(overlay_win, state.overlay_stack);

    // Create overlay_view immediately only when 2D Radar or HTTPS fallback requires a WebView.
    if (need_overlay_view(state)) {
        ensure_overlay_view(state);
    }

    libs.gtk_widget_realize(overlay_win);

    if (state.backend == active_backend::x11) {
        void* gdk_window = libs.gtk_widget_get_window(overlay_win);
        if (gdk_window && libs.gdk_x11_window_get_type && libs.gdk_x11_window_get_xid &&
            libs.g_type_check_instance_is_a(gdk_window, libs.gdk_x11_window_get_type())) {
            state.xid = libs.gdk_x11_window_get_xid(gdk_window);
        }
        if (libs.gdk_x11_display_get_xdisplay) {
            state.xdisplay = libs.gdk_x11_display_get_xdisplay(state.gdk_display);
        }
        if (state.xdisplay && libs.XShapeQueryExtension) {
            scoped_gdk_x11_error_trap trap(libs, state.gdk_display);
            int shape_event = 0;
            int shape_error = 0;
            state.xshape_available = libs.XShapeQueryExtension(state.xdisplay, &shape_event, &shape_error) != 0;
            if (!state.xshape_available) {
                std::fprintf(stderr, "Sladar overlay: XShape extension unavailable; click-through may not work\n");
            }
        }
        x11_init_atoms(libs, state.gdk_display, state.xdisplay, state.atoms);
        x11_set_premap_wm_state(libs, state.gdk_display, state.xdisplay, state.xid, state.atoms, state.fullscreen);
    }

    apply_overlay_click_through(state, true);
    libs.gtk_widget_show_all(overlay_win);
    apply_overlay_click_through(state, true);
    if (state.backend == active_backend::x11) {
        state.last_x11_raise = std::chrono::steady_clock::now();
        x11_assert_above_stacking(libs, state.gdk_display, state.xdisplay, state.xid, state.atoms);
    }

    // -------------------------------------------------------------------------
    // Window 2: Standalone Dear ImGui-styled settings & control menu
    // -------------------------------------------------------------------------
    void* menu_win = libs.gtk_window_new(gtk_window_toplevel);
    state.menu_window = menu_win;
    libs.gtk_window_set_title(menu_win, "Sladar Overlay — ImGui Menu");
    libs.gtk_window_set_decorated(menu_win, 1);
    libs.gtk_window_set_resizable(menu_win, 1);
    libs.gtk_window_set_default_size(menu_win, default_menu_width, default_menu_height);
    libs.gtk_window_resize(menu_win, default_menu_width, default_menu_height);
    connect_signal(libs, menu_win, "focus-in-event", &on_menu_focus_in, &state);
    connect_signal(libs, menu_win, "focus-out-event", &on_menu_focus_out, &state);
    connect_signal(libs, menu_win, "destroy", &on_any_window_destroy, &state);

    void* menu_mgr = libs.webkit_user_content_manager_new();
    void* menu_view = libs.webkit_web_view_new_with_user_content_manager(menu_mgr);
    libs.g_object_unref(menu_mgr);
    state.menu_view = menu_view;
    state.menu_js.view = menu_view;
    configure_low_resource_webkit_view(libs, menu_view);

    const GdkRGBA menu_bg{14.0 / 255.0, 16.0 / 255.0, 21.0 / 255.0, 1.0};
    libs.webkit_web_view_set_background_color(menu_view, &menu_bg);

    connect_signal(libs, menu_view, "notify::title", &on_menu_title_notify, &state);
    connect_signal(libs, menu_view, "web-process-terminated", &on_menu_web_process_terminated, &state);
    connect_signal(libs, menu_view, "context-menu", &on_context_menu, &state);
    connect_signal(libs, menu_view, "create", &on_create_view, &state);

    libs.gtk_container_add(menu_win, menu_view);
    const std::string menu_html = build_imgui_menu_html(state.config_json, state.options.url);
    libs.webkit_web_view_load_html(menu_view, menu_html.c_str(), state.options.url.c_str());

    if (!state.options.start_menu_hidden) {
        libs.gtk_widget_show_all(menu_win);
        libs.gtk_window_present(menu_win);
    }

    state.last_ui_heartbeat_ms.store(steady_ms_now(), std::memory_order_relaxed);
    state.direct_runner.set_heartbeat([&state](unsigned int cap_hz, std::uint64_t seq) {
        if (state.quitting.load()) {
            return;
        }
        const std::uint64_t now_ms = steady_ms_now();
        const std::uint64_t last_ui = state.last_ui_heartbeat_ms.load(std::memory_order_relaxed);
        const std::uint64_t ui_age_ms = now_ms >= last_ui ? (now_ms - last_ui) : 0;
        const bool stalled = ui_age_ms >= 3500;
        const bool want_debug = state.options.debug_telemetry && (now_ms - state.last_debug_log_ms >= 6000);
        if ((stalled && !state.stall_reported.exchange(true)) || want_debug) {
            state.last_debug_log_ms = now_ms;
            const unsigned long rss_mb = read_self_rss_mb();
            const unsigned long webkit_rss_mb = read_child_webkit_rss_mb();
            std::fprintf(stderr,
                         "Sladar overlay %s: cap=%uHz seq=%llu ui_age=%llums ticks=%llu draws=%llu "
                         "menu_js=%llu(in_flight=%d) overlay_js=%llu(in_flight=%d) rss=%luMB webkit_rss=%luMB\n",
                         stalled ? "WARNING [UI STALL]" : "[debug]", cap_hz, static_cast<unsigned long long>(seq),
                         static_cast<unsigned long long>(ui_age_ms),
                         static_cast<unsigned long long>(state.ui_tick_count.load(std::memory_order_relaxed)),
                         static_cast<unsigned long long>(state.draw_count.load(std::memory_order_relaxed)),
                         static_cast<unsigned long long>(state.menu_js_count.load(std::memory_order_relaxed)),
                         state.menu_js_in_flight_metric.load(std::memory_order_relaxed),
                         static_cast<unsigned long long>(state.overlay_js_count.load(std::memory_order_relaxed)),
                         state.overlay_js_in_flight_metric.load(std::memory_order_relaxed), rss_mb, webkit_rss_mb);
        }
    });

    sync_data_source_and_render_mode(state, true);

    // Start local Unix control socket + signals (+ optional X11 hotkey for hiding/showing menu window).
    std::string ipc_error;
    if (state.ipc.start(state.options.socket_path, ipc_error)) {
        state.ipc_source_id = libs.g_unix_fd_add(state.ipc.fd(), glib_io_in, &on_control_socket_ready, &state);
    } else {
        std::fprintf(stderr, "Sladar overlay: %s\n", ipc_error.c_str());
    }

    x11_hotkey_listener x11_hotkeys;
    state.x11_hotkeys = &x11_hotkeys;
    if (state.backend == active_backend::x11) {
        std::string hotkey_error;
        if (!x11_hotkeys.start(libs, state.options.hotkey, &on_hotkey_toggle_idle, &state, hotkey_error)) {
            std::fprintf(stderr, "Sladar overlay: %s\n", hotkey_error.c_str());
        }
    }

    state.sigint_source_id = libs.g_unix_signal_add(SIGINT, &on_sigint, &state);
    state.sigterm_source_id = libs.g_unix_signal_add(SIGTERM, &on_sigterm, &state);
    state.sigusr1_source_id = libs.g_unix_signal_add(SIGUSR1, &on_sigusr1, &state);
    if (state.options.debug_telemetry) {
        state.debug_source_id = libs.g_timeout_add(6000, &on_web_debug_timeout, &state);
    }

    std::fprintf(stderr,
                 "Sladar overlay [%s, WebKit2GTK %s, source: %s] %dx%d click-through overlay + ImGui menu (%s)\n",
                 backend_label(state.backend), libs.webkit_abi.c_str(),
                 is_direct_memory_mode(state) ? "direct-memory" : "web", state.target_rect.width,
                 state.target_rect.height, state.options.url.c_str());
    std::fprintf(stderr, "Sladar overlay: overlay-only settings stored at %s\n", state.settings_path.c_str());

    state.main_loop_running = true;
    libs.gtk_main();
    state.main_loop_running = false;

    state.quitting.store(true);
    stop_native_ui_pump(state);
    state.direct_runner.stop();
    state.web_runner.stop();
    x11_hotkeys.stop();
    state.x11_hotkeys = nullptr;
    cancel_source(state, state.retry_source_id);
    cancel_source(state, state.menu_reload_source_id);
    cancel_source(state, state.save_source_id);
    cancel_source(state, state.debug_source_id);
    flush_saved_config(state);
    cancel_source(state, state.ipc_source_id);
    cancel_source(state, state.sigint_source_id);
    cancel_source(state, state.sigterm_source_id);
    cancel_source(state, state.sigusr1_source_id);
    state.ipc.stop();
    if (state.cached_font_face && libs.cairo_font_face_destroy) {
        libs.cairo_font_face_destroy(state.cached_font_face);
        state.cached_font_face = nullptr;
    }
    return 0;
}
