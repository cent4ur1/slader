#include "cairo_box_renderer.h"
#include "control_ipc.h"
#include "direct_source.h"
#include "json.h"
#include "options.h"
#include "overlay_web.h"
#include "render_config.h"
#include "settings_store.h"
#include "web_source.h"

#include <arpa/inet.h>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <netinet/in.h>
#include <string>
#include <sys/socket.h>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace {

int failures = 0;

void check(bool condition, const char* description) {
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", description);
        ++failures;
    }
}

bool parse_args(std::vector<std::string> args, sladar::overlay::overlay_options& out, std::string& error, bool& help) {
    std::vector<char*> argv;
    argv.reserve(args.size() + 1);
    for (std::string& item : args) {
        argv.push_back(item.data());
    }
    argv.push_back(nullptr);
    return sladar::overlay::parse_arguments(static_cast<int>(args.size()), argv.data(), out, error, help);
}

void test_geometry() {
    using namespace sladar::overlay;
    geometry_spec spec{};
    std::string error;

    check(parse_geometry("1920x1080+0+0", spec, error) && spec == geometry_spec{1920, 1080, 0, 0},
          "geometry WxH+0+0");
    check(parse_geometry("1280x720+100+200", spec, error) && spec == geometry_spec{1280, 720, 100, 200},
          "geometry WxH+X+Y");
    check(parse_geometry("2560X1440-1920+40", spec, error) && spec == geometry_spec{2560, 1440, -1920, 40},
          "geometry uppercase X and negative x offset");
    check(parse_geometry("800x600+-100+-50", spec, error) && spec == geometry_spec{800, 600, -100, -50},
          "geometry +-X+-Y");
    check(parse_geometry("1024x768", spec, error) && spec == geometry_spec{1024, 768, 0, 0},
          "geometry WxH defaults offsets to 0,0");

    check(!parse_geometry("", spec, error), "reject empty geometry");
    check(!parse_geometry("200x600+0+0", spec, error), "reject width below minimum 280");
    check(!parse_geometry("600x100+0+0", spec, error), "reject height below minimum 200");
    check(!parse_geometry("40000x1080+0+0", spec, error), "reject out-of-range width");
    check(!parse_geometry("1920x1080+10", spec, error), "reject missing Y offset");
    check(!parse_geometry("1920x1080++10+20", spec, error), "reject double plus");
    check(!parse_geometry("1920x1080+10+20+30", spec, error), "reject extra offset");
    check(!parse_geometry("1920x1080+10+20px", spec, error), "reject trailing text");
    check(!parse_geometry("1920x1080+40000+0", spec, error), "reject out-of-range x coord");
}

void test_urls() {
    using namespace sladar::overlay;
    std::string error;

    check(validate_url("http://127.0.0.1:8380/", error), "accept loopback HTTP URL");
    check(validate_url("https://radar.example.ts.net/", error), "accept HTTPS URL");
    check(validate_url("http://localhost:9000/?foo=1", error), "accept localhost URL with query");

    check(!validate_url("", error), "reject empty URL");
    check(!validate_url("file:///etc/passwd", error), "reject file:// scheme");
    check(!validate_url("javascript:alert(1)", error), "reject javascript: scheme");
    check(!validate_url("http://", error), "reject missing host");
    check(!validate_url("http://:8380/", error), "reject empty host before port");
    check(!validate_url("http://127.0.0.1:8380/ bad", error), "reject whitespace in URL");
    check(!validate_url("http://127.0.0.1:8380/\"quoted\"", error), "reject quotes in URL");
}

void test_hotkeys() {
    using namespace sladar::overlay;
    hotkey_spec spec{};
    std::string error;

    check(parse_hotkey("Alt+Shift+S", spec, error) && spec.modifiers == (mod1_mask | shift_mask) &&
              spec.key == "s" && spec.label == "Alt+Shift+S",
          "parse default Alt+Shift+S");
    check(parse_hotkey("ctrl+alt+o", spec, error) && spec.modifiers == (control_mask | mod1_mask) &&
              spec.key == "o" && spec.label == "Ctrl+Alt+O",
          "parse case-insensitive Ctrl+Alt+O");
    check(parse_hotkey("f9", spec, error) && spec.modifiers == 0 && spec.key == "F9" && spec.label == "F9",
          "parse standalone function key F9");
    check(parse_hotkey("insert", spec, error) && spec.modifiers == 0 && spec.key == "Insert" &&
              spec.label == "Insert",
          "parse standalone Insert with canonical X11 keysym casing");

    check(!parse_hotkey("", spec, error), "reject empty hotkey");
    check(!parse_hotkey("s", spec, error), "reject bare letter key without modifier");
    check(!parse_hotkey("Alt+Shift", spec, error), "reject modifier-only hotkey");
    check(!parse_hotkey("Hyper+S", spec, error), "reject unknown modifier");
}

void test_cli_arguments() {
    using namespace sladar::overlay;
    {
        overlay_options options;
        std::string error;
        bool help = false;
        check(parse_args({"sladar-overlay"}, options, error, help), "default args succeed");
        check(!help && options.url == default_url && options.backend == backend_preference::auto_detect &&
                  options.command == remote_command::none && !options.source_override && !options.poll_ms_override &&
                  !options.start_menu_hidden && !options.geometry && !options.monitor &&
                  options.memory_limit_mb == 0 && !options.socket_path.empty() &&
                  options.hotkey.label == default_hotkey,
              "default options open ImGui menu immediately with full-monitor click-through overlay");
    }
    {
        overlay_options options;
        std::string error;
        bool help = false;
        check(parse_args({"sladar-overlay", "--source", "memory", "--poll-ms", "6", "--debug"}, options, error, help),
              "--source memory, --poll-ms 6, and --debug succeed");
        check(options.source_override == data_source_mode::memory && options.poll_ms_override == 6U &&
                  options.debug_telemetry,
              "--source memory, --poll-ms, and --debug populate options");
        options = overlay_options{};
        check(parse_args({"sladar-overlay", "--source", "web"}, options, error, help) &&
                  options.source_override == data_source_mode::web,
              "--source web populates web override");
        check(!parse_args({"sladar-overlay", "--source", "magic"}, options, error, help),
              "reject invalid --source mode");
        check(!parse_args({"sladar-overlay", "--poll-ms", "1"}, options, error, help),
              "reject --poll-ms below 2");
        check(!parse_args({"sladar-overlay", "--poll-ms", "51"}, options, error, help),
              "reject --poll-ms above 50");
    }
    {
        overlay_options options;
        std::string error;
        bool help = false;
        check(parse_args({"sladar-overlay", "--help"}, options, error, help) && help, "--help sets help flag");
    }
    {
        overlay_options options;
        std::string error;
        bool help = false;
        check(parse_args({"sladar-overlay", "--port", "9100", "--backend", "wayland", "--geometry",
                          "1200x700+100+50", "--hide-menu", "--memory-limit-mb", "384", "--hotkey", "Ctrl+Shift+R",
                          "--socket", "/tmp/test.sock"},
                         options, error, help),
              "valid combined startup flags succeed");
        check(options.url == "http://127.0.0.1:9100/" && options.backend == backend_preference::wayland &&
                  options.geometry == geometry_spec{1200, 700, 100, 50} && options.start_menu_hidden &&
                  options.memory_limit_mb == 384 && options.socket_path == "/tmp/test.sock" &&
                  options.hotkey.label == "Ctrl+Shift+R",
              "valid combined startup flags populate options");
    }
    {
        overlay_options options;
        std::string error;
        bool help = false;
        check(parse_args({"sladar-overlay", "--socket", "/tmp/a.sock", "--toggle"}, options, error, help) &&
                  options.command == remote_command::toggle_menu && options.socket_path == "/tmp/a.sock",
              "remote --toggle with --socket succeeds");
        options = overlay_options{};
        check(parse_args({"sladar-overlay", "--show-menu"}, options, error, help) &&
                  options.command == remote_command::show_menu,
              "remote --show-menu parses cleanly");
        options = overlay_options{};
        check(parse_args({"sladar-overlay", "--hide-menu-now"}, options, error, help) &&
                  options.command == remote_command::hide_menu,
              "remote --hide-menu-now parses cleanly");
    }
    {
        overlay_options options;
        std::string error;
        bool help = false;
        check(!parse_args({"sladar-overlay", "--toggle", "--quit"}, options, error, help),
              "reject multiple remote actions");
        check(!parse_args({"sladar-overlay", "--toggle", "--port", "8380"}, options, error, help),
              "reject mixing remote action with startup flags");
        check(!parse_args({"sladar-overlay", "--url", "http://127.0.0.1:8380/", "--port", "8380"}, options, error,
                          help),
              "reject conflicting --url and --port");
        check(!parse_args({"sladar-overlay", "--geometry", "800x600+0+0", "--monitor", "0"}, options, error, help),
              "reject conflicting --geometry and --monitor");
        check(!parse_args({"sladar-overlay", "--backend", "motif"}, options, error, help), "reject invalid --backend");
        check(!parse_args({"sladar-overlay", "--port", "0"}, options, error, help), "reject port 0");
        check(!parse_args({"sladar-overlay", "--unknown"}, options, error, help), "reject unknown flag");
    }
}

void test_settings_store_and_bridge() {
    using namespace sladar::overlay;
    const std::string base =
        "/tmp/sladar-overlay-cfg-" + std::to_string(static_cast<unsigned long>(getpid()));
    const std::string file = base + "/nested/settings.json";

    check(looks_like_json_object(default_overlay_config_json), "default overlay config is a valid JSON object frame");
    check(!save_overlay_settings(file, "not-json"), "reject non-object settings payload");
    check(save_overlay_settings(file, default_overlay_config_json), "atomic settings save creates parent dirs");

    struct stat st{};
    check(stat(file.c_str(), &st) == 0 && (st.st_mode & 0777) == 0600, "settings file has 0600 owner-only mode");

    const auto loaded = load_overlay_settings(file);
    check(loaded.has_value() && *loaded == default_overlay_config_json, "settings load matches saved config");

    unlink(file.c_str());
    rmdir((base + "/nested").c_str());
    rmdir(base.c_str());

    const auto msg = parse_bridge_title("SLADAR_BRIDGE:CONFIG:42:{\"a\":1,\"b\":\"x:y\"}");
    check(msg.has_value() && msg->kind == "CONFIG" && msg->payload == "{\"a\":1,\"b\":\"x:y\"}",
          "parse_bridge_title parses kind and payload containing colons");
    check(!parse_bridge_title("Sladar Overlay"), "ignore normal document title");
    check(!parse_bridge_title("SLADAR_BRIDGE::1:{}"), "reject empty bridge kind");

    const std::string js = build_js_json_call("__sladarMenuState", "{\"name\":\"a\\\"<b>\\n\"}");
    check(js.find("window.__sladarMenuState") != std::string::npos && js.find("\\u003cb\\u003e") != std::string::npos,
          "build_js_json_call safely escapes JSON payload for JS");
}

void test_ipc_roundtrip() {
    using namespace sladar::overlay;
    const std::string sock =
        "/tmp/sladar-overlay-test-" + std::to_string(static_cast<unsigned long>(getpid())) + ".sock";
    control_server server;
    std::string error;

    check(server.start(sock, error), "control_server binds Unix socket");
    struct stat st{};
    check(stat(sock.c_str(), &st) == 0 && (st.st_mode & 0777) == 0600, "control socket has 0600 owner-only mode");

    control_server duplicate;
    std::string dup_error;
    check(!duplicate.start(sock, dup_error), "duplicate control_server refuses to hijack active socket");

    bool client_ok = false;
    std::string client_error;
    std::thread client([&] {
        client_ok = send_remote_command(sock, remote_command::toggle_menu, client_error);
    });

    remote_command received = remote_command::none;
    for (int attempt = 0; attempt < 50 && received == remote_command::none; ++attempt) {
        remote_command cmd = remote_command::none;
        if (server.accept_one(cmd)) {
            if (cmd != remote_command::none) {
                received = cmd;
            }
        } else {
            usleep(5000);
        }
    }
    client.join();
    check(client_ok && received == remote_command::toggle_menu, "IPC round-trip delivers toggle command");

    server.stop();
    check(stat(sock.c_str(), &st) != 0, "control_server unlinks socket on stop");
}

void test_escaping() {
    using namespace sladar::overlay;
    check(escape_html("<a&b>\"'c") == "&lt;a&amp;b&gt;&quot;&#39;c", "escape_html escapes HTML metacharacters");
    check(escape_js_string("Alt+'S'\\<x>\n") == "Alt+\\'S\\'\\\\\\u003cx\\u003e\\n",
          "escape_js_string escapes JS string delimiters and angle brackets");
}

void test_render_config_and_overrides() {
    using namespace sladar::overlay;
    const overlay_render_config def = parse_overlay_render_config(default_overlay_config_json);
    check(def.source_mode == data_source_mode::web && def.poll_ms == 4 && def.show_radar && def.boxes &&
              def.enemies && def.box_fov == 90 && def.max_range == 0 && def.transparent_background &&
              def.box_color == rgba_color{239, 115, 121, 255} &&
              def.name_color == rgba_color{231, 240, 242, 255} && def.show_name && def.show_distance &&
              !def.show_weapon && def.show_healthbar && !def.healthbar_copy_box && def.show_crosshair,
          "parse_overlay_render_config matches default_overlay_config_json");

    const std::string_view def_json{default_overlay_config_json};
    check(def_json.find("\"version\":2") != std::string_view::npos &&
              def_json.find("\"showRadar\":true") != std::string_view::npos &&
              def_json.find("\"layout\":\"minimap\"") != std::string_view::npos &&
              def_json.find("\"rotate\":true") != std::string_view::npos &&
              def_json.find("\"follow\":true") != std::string_view::npos &&
              def_json.find("\"enemies\":true") != std::string_view::npos &&
              def_json.find("\"health\":true") != std::string_view::npos &&
              def_json.find("\"bomb\":true") != std::string_view::npos &&
              def_json.find("\"teammates\":false") != std::string_view::npos &&
              def_json.find("\"cones\":false") != std::string_view::npos &&
              def_json.find("\"names\":false") != std::string_view::npos &&
              def_json.find("\"armor\":false") != std::string_view::npos &&
              def_json.find("\"weapons\":false") != std::string_view::npos &&
              def_json.find("\"grenades\":false") != std::string_view::npos &&
              def_json.find("\"equipment\":false") != std::string_view::npos &&
              def_json.find("\"spotted\":false") != std::string_view::npos,
          "default_overlay_config_json enables rotating/following minimap with enemies, health, and C4 only");

    const overlay_render_config radar_off = parse_overlay_render_config(
        R"({"version":2,"radar":{"showRadar":false,"layout":"fullscreen","minimapPosition":"bottom-right","minimapSize":360,"boxes":true}})");
    check(!radar_off.show_radar && radar_off.radar_layout == "fullscreen" &&
              radar_off.minimap_position == "bottom-right" && radar_off.minimap_size == 360 && radar_off.boxes,
          "parse_overlay_render_config parses radar.showRadar and minimap layout/position/size");

    const std::string overridden =
        apply_cli_source_overrides(default_overlay_config_json, data_source_mode::memory, 8U);
    const overlay_render_config parsed = parse_overlay_render_config(overridden);
    check(parsed.source_mode == data_source_mode::memory && parsed.poll_ms == 8U && parsed.boxes,
          "apply_cli_source_overrides updates existing source object cleanly");

    // Legacy saved settings.json without a "source" section must accept CLI overrides too.
    const std::string legacy =
        R"({"version":1,"radar":{"boxes":true,"enemies":true,"boxFov":105,"maxRange":40},)"
        R"("box":{"color":{"r":10,"g":20,"b":30,"a":200},"healthbarCopyBox":true,"lineWidth":2.5}})";
    const std::string legacy_overridden =
        apply_cli_source_overrides(legacy, data_source_mode::memory, 5U);
    const overlay_render_config legacy_cfg = parse_overlay_render_config(legacy_overridden);
    check(legacy_cfg.source_mode == data_source_mode::memory && legacy_cfg.poll_ms == 5U &&
              legacy_cfg.box_fov == 105 && legacy_cfg.max_range == 40 &&
              legacy_cfg.box_color == rgba_color{10, 20, 30, 200} && legacy_cfg.healthbar_copy_box &&
              std::abs(legacy_cfg.line_width - 2.5) < 1e-6,
          "apply_cli_source_overrides inserts source section into legacy config");

    std::optional<std::uint32_t> selected;
    check(parse_select_player_action(R"({"type":"select-player","id":7})", selected) && selected == 7U,
          "parse_select_player_action extracts numeric player id");
    check(parse_select_player_action(R"({"type":"select-player","id":null})", selected) && !selected.has_value(),
          "parse_select_player_action clears player id on null");
    check(!parse_select_player_action(R"({"type":"fit"})", selected),
          "parse_select_player_action ignores unrelated actions");
}

void test_box_projection_and_health_gradient() {
    using namespace sladar;
    using namespace sladar::overlay;

    check(health_gradient_rgba(100) == rgba_color{46, 230, 107, 255}, "health gradient at 100% is green");
    check(health_gradient_rgba(1) == rgba_color{255, 59, 59, 255}, "health gradient at 1% is red");
    const rgba_color mid = health_gradient_rgba(50);
    check(mid.r > 230 && mid.g > 200 && mid.b < 100, "health gradient near 50% is yellow");

    radar_snapshot snap;
    snap.source = source_mode::live;
    snap.local_team = 3;

    player_snapshot local;
    local.id = 1;
    local.name = "Local";
    local.team = 3;
    local.alive = true;
    local.local = true;
    local.health = 100;
    local.position = vec3{0.0F, 0.0F, 0.0F};
    local.yaw = 0.0F;    // Looking along +X
    local.pitch = 0.0F;  // Level horizon
    snap.players.push_back(local);

    player_snapshot front_enemy;
    front_enemy.id = 2;
    front_enemy.name = "FrontEnemy";
    front_enemy.team = 2;
    front_enemy.alive = true;
    front_enemy.health = 80;
    front_enemy.position = vec3{300.0F, 0.0F, 0.0F};
    snap.players.push_back(front_enemy);

    player_snapshot behind_enemy = front_enemy;
    behind_enemy.id = 3;
    behind_enemy.name = "BehindEnemy";
    behind_enemy.position = vec3{-300.0F, 0.0F, 0.0F};
    snap.players.push_back(behind_enemy);

    player_snapshot teammate = front_enemy;
    teammate.id = 4;
    teammate.name = "Teammate";
    teammate.team = 3;
    snap.players.push_back(teammate);

    overlay_render_config cfg = parse_overlay_render_config(default_overlay_config_json);
    const auto boxes = compute_enemy_boxes(snap, cfg, 1920.0, 1080.0);
    check(boxes.size() == 1 && boxes[0].player->id == 2U,
          "compute_enemy_boxes projects front alive enemy and culls behind-camera & teammate");
    check(enemy_boxes_visually_equal(boxes.data(), boxes.size(), boxes.data(), boxes.size(), std::nullopt,
                                     std::nullopt),
          "enemy_boxes_visually_equal returns true for identical boxes");
    check(!enemy_boxes_visually_equal(boxes.data(), boxes.size(), boxes.data(), boxes.size(), std::nullopt,
                                      std::uint32_t{2}),
          "enemy_boxes_visually_equal detects selection changes");
    if (boxes.size() == 1) {
        const double center_x = (boxes[0].left + boxes[0].right) * 0.5;
        check(std::abs(center_x - 960.0) < 1.0, "enemy directly ahead projects to horizontal screen center");
    }

    // Immediate yaw turn of 90 degrees left (+Y) must instantly cull +X enemy with zero lag.
    snap.players[0].yaw = 90.0F;
    check(compute_enemy_boxes(snap, cfg, 1920.0, 1080.0).empty(),
          "camera yaw change takes effect immediately with zero interpolation lag");

    // Distance limit filter.
    snap.players[0].yaw = 0.0F;
    cfg.max_range = 5;  // 300 units * 0.0254 = 7.62 m > 5 m
    check(compute_enemy_boxes(snap, cfg, 1920.0, 1080.0).empty(), "max_range filters out distant enemies");

    // Verify dirty-rect computation bounds moving boxes without invalidating the entire monitor.
    cfg.max_range = 0;
    const auto boxes_a = compute_enemy_boxes(snap, cfg, 1920.0, 1080.0);
    snap.players[1].position.y = 40.0F;
    const auto boxes_b = compute_enemy_boxes(snap, cfg, 1920.0, 1080.0);
    const dirty_rect empty_dirty = compute_boxes_dirty_rect(nullptr, 0, nullptr, 0, 1920.0, 1080.0);
    const dirty_rect moved_dirty =
        compute_boxes_dirty_rect(boxes_a.data(), boxes_a.size(), boxes_b.data(), boxes_b.size(), 1920.0, 1080.0);
    check(empty_dirty.empty(), "compute_boxes_dirty_rect returns empty when no boxes exist");
    check(!moved_dirty.empty() && moved_dirty.x >= 0 && moved_dirty.y >= 0 &&
              moved_dirty.x + moved_dirty.width <= 1920 && moved_dirty.y + moved_dirty.height <= 1080 &&
              moved_dirty.width < 1920 && moved_dirty.height < 1080,
          "compute_boxes_dirty_rect produces tight clamped damage rect smaller than full screen");

    // Verify injected overlay web script guards about:blank, supports independent 2D minimap/hidden radar,
    // migrates legacy v1 settings, keeps transparent body class, coalesces minimap forwarding,
    // uses raw zero-lag local camera angles, and clears only dirty box bounds.
    const std::string init_js = build_overlay_init_script(default_overlay_config_json);
    const std::string menu_html = build_imgui_menu_html(default_overlay_config_json, default_url);
    const std::string_view css{overlay_view_stylesheet};
    check(init_js.find("location.protocol !== 'http:'") != std::string::npos &&
              init_js.find("boxCamera(state.local, state.width)") != std::string::npos &&
              init_js.find("function queueRadarForward(") != std::string::npos &&
              init_js.find("function expandDirty(") != std::string::npos &&
              init_js.find("msg.type === 'menu-active'") != std::string::npos &&
              init_js.find("isLegacyV1") != std::string::npos &&
              init_js.find("applyRootClasses()") != std::string::npos &&
              menu_html.find("opt-show-radar") != std::string::npos &&
              menu_html.find("quick-radar") != std::string::npos &&
              menu_html.find("opt-minimap-pos") != std::string::npos &&
              menu_html.find("isLegacyV1") != std::string::npos &&
              css.find("display: none !important;") != std::string_view::npos &&
              css.find("sladar-overlay-transparent") != std::string_view::npos &&
              css.find("sladar-overlay-radar-minimap") != std::string_view::npos &&
              css.find("sladar-overlay-radar-hidden") != std::string_view::npos,
          "overlay web script and menu support zero-lag camera boxes, dirty-rect clear, coalesced minimap, and v1->v2 migration");

    const std::string menu_json =
        build_direct_menu_state_json(snap, cfg, std::uint32_t{2}, 240U, "Attached read-only", 1920.0);
    check(menu_json.find("\"dataSource\":\"memory\"") != std::string::npos &&
              menu_json.find("\"label\":\"Direct Live\"") != std::string::npos &&
              menu_json.find("\"fpsHz\":240") != std::string::npos &&
              menu_json.find("\"FrontEnemy\"") != std::string::npos,
          "build_direct_menu_state_json produces valid ImGui menu payload");

    // Verify UTF-8 sanitizer never passes truncated/invalid bytes or control chars to Cairo.
    char clean[32]{};
    const std::string bad_utf8 = std::string{"Bot\x01\x1f"} + "\xD0" + "\xE2\x82" + "OK" + "\xFF";
    const std::size_t n = sanitize_utf8_to_buf(bad_utf8, clean, sizeof(clean));
    check(n > 0 && std::string_view{clean} == "Bot???OK?",
          "sanitize_utf8_to_buf strips control chars and replaces broken UTF-8 tails");
    char tiny[5]{};
    const std::string emoji = "AB\xF0\x9F\x98\x80";  // 2 ASCII + 4-byte UTF-8 emoji
    const std::size_t tn = sanitize_utf8_to_buf(emoji, tiny, sizeof(tiny));
    check(tn == 2 && std::string_view{tiny} == "AB",
          "sanitize_utf8_to_buf never splits multi-byte UTF-8 across buffer capacity");

    // Verify native_boxes init script disables JS box canvas and applies compact minimap widget CSS.
    const std::string native_init_js = build_overlay_init_script(default_overlay_config_json, true);
    check(native_init_js.find("const NATIVE_BOXES = true;") != std::string::npos &&
              css.find("sladar-overlay-minimap-widget") != std::string_view::npos,
          "native_boxes mode disables JS box canvas and fits minimap edge-to-edge in compact WebView");
}

void test_web_sse_source_and_json_parser() {
    using namespace sladar;
    using namespace sladar::overlay;

    http_endpoint ep;
    check(parse_http_endpoint("http://127.0.0.1:8380/", ep) && ep.host == "127.0.0.1" && ep.port == 8380 &&
              ep.base_path == "/",
          "parse_http_endpoint parses loopback HTTP URL");
    check(parse_http_endpoint("http://localhost:9001/sub?x=1", ep) && ep.host == "localhost" && ep.port == 9001 &&
              ep.base_path == "/sub/",
          "parse_http_endpoint strips query and normalizes trailing slash");
    check(!parse_http_endpoint("https://radar.example.ts.net/", ep),
          "parse_http_endpoint rejects HTTPS URLs so WebKit fallback handles TLS");

    // Verify parse_radar_snapshot_json round-trips production snapshot_json() faithfully.
    radar_snapshot expected;
    expected.sequence = 42;
    expected.source = source_mode::live;
    expected.degraded = false;
    expected.map = "de_mirage";
    expected.local_team = 3;
    expected.diagnostic = "";

    player_snapshot p1;
    p1.id = 1;
    p1.name = "LocalHero";
    p1.team = 3;
    p1.alive = true;
    p1.local = true;
    p1.health = 100;
    p1.armor = 100;
    p1.weapon = "M4A4";
    p1.spotted = false;
    p1.competitive_color = 2;
    p1.position = vec3{12.5F, -45.25F, 64.0F};
    p1.yaw = 135.5F;
    p1.pitch = -3.25F;
    expected.players.push_back(p1);

    player_snapshot p2;
    p2.id = 7;
    p2.name = "Enemy\"One";
    p2.team = 2;
    p2.alive = true;
    p2.local = false;
    p2.health = 62;
    p2.armor = 50;
    p2.weapon = "AK-47";
    p2.spotted = true;
    p2.position = vec3{320.0F, 88.0F, 64.0F};
    p2.yaw = -45.0F;
    p2.pitch = 1.0F;
    expected.players.push_back(p2);

    const std::string encoded = snapshot_json(expected);
    radar_snapshot decoded;
    check(parse_radar_snapshot_json(encoded, decoded) && decoded.sequence == 42 &&
              decoded.source == source_mode::live && decoded.map == "de_mirage" && decoded.local_team == 3 &&
              decoded.players.size() == 2 && decoded.players[0].local && decoded.players[0].name == "LocalHero" &&
              decoded.players[0].yaw.has_value() && std::abs(*decoded.players[0].yaw - 135.5F) < 0.01F &&
              decoded.players[0].pitch.has_value() && std::abs(*decoded.players[0].pitch + 3.25F) < 0.01F &&
              decoded.players[1].id == 7 && decoded.players[1].name == "Enemy\"One" && decoded.players[1].health == 62 &&
              decoded.players[1].spotted == true && decoded.players[1].weapon == "AK-47",
          "parse_radar_snapshot_json round-trips snapshot_json() with exact camera angles and player state");

    // Verify web_sse_runner streams from a real loopback SSE server and coalesces bursts to the newest snapshot.
    int listen_fd = ::socket(AF_INET, SOCK_STREAM, 0);
    check(listen_fd >= 0, "create loopback test socket for web_sse_runner");
    if (listen_fd < 0) {
        return;
    }
    int reuse = 1;
    (void)::setsockopt(listen_fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    check(::bind(listen_fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0 && ::listen(listen_fd, 4) == 0,
          "bind and listen on ephemeral loopback port");
    socklen_t alen = sizeof(addr);
    (void)::getsockname(listen_fd, reinterpret_cast<sockaddr*>(&addr), &alen);
    const std::uint16_t port = ntohs(addr.sin_port);

    radar_snapshot snap2 = expected;
    snap2.sequence = 99;
    snap2.players[0].yaw = -90.0F;
    const std::string burst =
        "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nCache-Control: no-store\r\n\r\n"
        "event: map-source\ndata: map de_mirage\n\n"
        "event: radar\ndata: " + encoded + "\n\n"
        "event: radar\ndata: " + snapshot_json(snap2) + "\n\n";

    std::atomic<bool> stop_srv{false};
    std::thread srv([&] {
        pollfd pfd{.fd = listen_fd, .events = POLLIN, .revents = 0};
        if (::poll(&pfd, 1, 2000) > 0) {
            int client = ::accept(listen_fd, nullptr, nullptr);
            if (client >= 0) {
                char req_buf[1024];
                (void)::recv(client, req_buf, sizeof(req_buf), 0);
                (void)::send(client, burst.data(), burst.size(), MSG_NOSIGNAL);
                for (int i = 0; i < 40 && !stop_srv.load(); ++i) {
                    usleep(10000);
                }
                ::close(client);
            }
        }
        ::close(listen_fd);
    });

    web_sse_runner runner;
    check(runner.start("http://127.0.0.1:" + std::to_string(port) + "/"), "web_sse_runner starts on loopback HTTP URL");
    radar_snapshot got;
    std::string status;
    std::string map_report;
    unsigned int hz = 0;
    bool connected = false;
    bool attempted = false;
    for (int i = 0; i < 100; ++i) {
        runner.latest(got, status, hz, connected, attempted, map_report);
        if (got.sequence == 99) {
            break;
        }
        usleep(10000);
    }
    stop_srv.store(true);
    runner.stop();
    srv.join();
    check(!runner.is_running() && connected && got.sequence == 99 && map_report == "map de_mirage" &&
              got.players.size() == 2 && got.players[0].yaw.has_value() && std::abs(*got.players[0].yaw + 90.0F) < 0.01F,
          "web_sse_runner receives latest coalesced snapshot and map-source report cleanly");
}

// Synthetic in-memory process fixture (unrelated offsets) verifying that capture_players_fast
// produces the exact same player_snapshot list as production sladar::live_source::capture().
class synthetic_memory final : public sladar::process_memory {
public:
    void write_bytes(std::uintptr_t addr, const void* src, std::size_t len) {
        const auto* bytes_ptr = static_cast<const std::uint8_t*>(src);
        for (std::size_t i = 0; i < len; ++i) {
            mem_[addr + i] = bytes_ptr[i];
        }
    }

    template <typename T>
    void write_val(std::uintptr_t addr, const T& val) {
        write_bytes(addr, &val, sizeof(T));
    }

    void write_str(std::uintptr_t addr, std::string_view text) {
        write_bytes(addr, text.data(), text.size());
        const char nul = '\0';
        write_bytes(addr + text.size(), &nul, 1);
    }

    [[nodiscard]] bool read(std::uintptr_t address, void* output, std::size_t size) const noexcept override {
        auto* dst = static_cast<std::uint8_t*>(output);
        std::memset(dst, 0, size);
        const std::uintptr_t end_addr = address + size;
        for (auto it = mem_.lower_bound(address); it != mem_.end() && it->first < end_addr; ++it) {
            dst[it->first - address] = it->second;
        }
        return true;
    }

    [[nodiscard]] std::vector<sladar::memory_region> regions() const override {
        return {};
    }

private:
    std::map<std::uintptr_t, std::uint8_t> mem_;
};

void test_direct_fast_capture_parity_with_live_source() {
    using namespace sladar;
    using namespace sladar::overlay;

    auto mem = std::make_shared<synthetic_memory>();

    // Synthetic unrelated layout offsets (not any real CS2 build).
    radar_bindings b;
    b.entity_system = 0x10000;
    b.local_controller = 0x10010;
    b.entity_list = 0x20;
    b.identity_size = 0x80;
    b.pawn_handle = 0x40;
    b.player_name = 0x60;
    b.health = 0x24;
    b.life_state = 0x28;
    b.team = 0x2c;
    b.armor = 0x30;
    b.scene_node = 0x38;
    b.origin = 0x18;
    b.eye_angles = 0x48;
    b.weapon_services = 0x60;
    b.active_weapon = 0x14;
    b.owner = 0x70;
    b.designer_name = 0x30;
    b.spotted_state = 0x80;
    b.spotted = 0x08;
    b.competitive_color = 0x50;

    constexpr std::uintptr_t entity_system_obj = 0x20000;
    constexpr std::uintptr_t chunk0_addr = 0x30000;
    constexpr std::uintptr_t local_ctrl = 0x50000;
    constexpr std::uintptr_t local_pawn = 0x51000;
    constexpr std::uintptr_t local_node = 0x52000;
    constexpr std::uintptr_t enemy_ctrl = 0x60000;
    constexpr std::uintptr_t enemy_pawn = 0x61000;
    constexpr std::uintptr_t enemy_node = 0x62000;
    constexpr std::uintptr_t enemy_wsvc = 0x63000;
    constexpr std::uintptr_t weapon_ent = 0x64000;
    constexpr std::uintptr_t weapon_name = 0x65000;

    mem->write_val(b.entity_system, entity_system_obj);
    mem->write_val(b.local_controller, local_ctrl);
    mem->write_val(entity_system_obj + static_cast<std::uintptr_t>(b.entity_list), chunk0_addr);

    auto put_identity = [&](std::size_t idx, std::uintptr_t entity, std::uint32_t handle,
                            std::uintptr_t designer_ptr = 0) {
        const std::uintptr_t id_addr = chunk0_addr + idx * static_cast<std::size_t>(b.identity_size);
        mem->write_val(id_addr, entity);
        mem->write_val(id_addr + 2 * sizeof(void*), handle);
        if (designer_ptr != 0) {
            mem->write_val(id_addr + static_cast<std::uintptr_t>(b.designer_name), designer_ptr);
        }
    };

    // Slot 1: local CT player, pawn at index 100
    const std::uint32_t local_pawn_handle = (1U << 15) | 100U;
    put_identity(1, local_ctrl, (1U << 15) | 1U);
    put_identity(100, local_pawn, local_pawn_handle);
    mem->write_val(local_ctrl + static_cast<std::uintptr_t>(b.pawn_handle), local_pawn_handle);
    mem->write_str(local_ctrl + static_cast<std::uintptr_t>(b.player_name), "Observer");
    mem->write_val<std::int32_t>(local_ctrl + static_cast<std::uintptr_t>(b.competitive_color), 2);
    mem->write_val(local_pawn + static_cast<std::uintptr_t>(b.scene_node), local_node);
    mem->write_val(local_node + static_cast<std::uintptr_t>(b.origin), vec3{10.0F, 20.0F, 30.0F});
    mem->write_val<std::int32_t>(local_pawn + static_cast<std::uintptr_t>(b.health), 100);
    mem->write_val<std::uint8_t>(local_pawn + static_cast<std::uintptr_t>(b.life_state), 0);
    mem->write_val<std::uint8_t>(local_pawn + static_cast<std::uintptr_t>(b.team), 3);
    mem->write_val<std::int32_t>(local_pawn + static_cast<std::uintptr_t>(b.armor), 100);
    mem->write_val(local_pawn + static_cast<std::uintptr_t>(b.eye_angles), vec3{-4.5F, 125.25F, 0.0F});

    // Slot 2: enemy T player with AK-47, pawn at index 101, weapon at index 200
    const std::uint32_t enemy_pawn_handle = (2U << 15) | 101U;
    const std::uint32_t weapon_handle = (3U << 15) | 200U;
    put_identity(2, enemy_ctrl, (2U << 15) | 2U);
    put_identity(101, enemy_pawn, enemy_pawn_handle);
    put_identity(200, weapon_ent, weapon_handle, weapon_name);
    mem->write_str(weapon_name, "weapon_ak47");
    mem->write_val(enemy_ctrl + static_cast<std::uintptr_t>(b.pawn_handle), enemy_pawn_handle);
    mem->write_str(enemy_ctrl + static_cast<std::uintptr_t>(b.player_name), "TargetAlpha");
    mem->write_val(enemy_pawn + static_cast<std::uintptr_t>(b.scene_node), enemy_node);
    mem->write_val(enemy_node + static_cast<std::uintptr_t>(b.origin), vec3{420.0F, -110.0F, 30.0F});
    mem->write_val<std::int32_t>(enemy_pawn + static_cast<std::uintptr_t>(b.health), 67);
    mem->write_val<std::uint8_t>(enemy_pawn + static_cast<std::uintptr_t>(b.life_state), 0);
    mem->write_val<std::uint8_t>(enemy_pawn + static_cast<std::uintptr_t>(b.team), 2);
    mem->write_val<std::int32_t>(enemy_pawn + static_cast<std::uintptr_t>(b.armor), 85);
    mem->write_val(enemy_pawn + static_cast<std::uintptr_t>(b.eye_angles), vec3{1.0F, -45.0F, 0.0F});
    mem->write_val<std::uint8_t>(enemy_pawn + static_cast<std::uintptr_t>(b.spotted_state + b.spotted), 1);
    mem->write_val(enemy_pawn + static_cast<std::uintptr_t>(b.weapon_services), enemy_wsvc);
    mem->write_val(enemy_wsvc + static_cast<std::uintptr_t>(b.active_weapon), weapon_handle);

    live_source prod_source(mem, b, 12345);
    const radar_snapshot full = prod_source.capture(99);
    const radar_snapshot fast = capture_players_fast(*mem, b, 99);

    check(full.source == source_mode::live && fast.source == source_mode::live && full.local_team == fast.local_team &&
              full.players.size() == 2 && fast.players.size() == full.players.size(),
          "capture_players_fast and live_source produce matching live snapshots");
    if (full.players.size() == 2 && fast.players.size() == 2) {
        for (std::size_t i = 0; i < 2; ++i) {
            const auto& a = full.players[i];
            const auto& c = fast.players[i];
            check(a.id == c.id && a.name == c.name && a.weapon == c.weapon && a.health == c.health &&
                      a.armor == c.armor && a.team == c.team && a.alive == c.alive && a.local == c.local &&
                      a.spotted == c.spotted && a.competitive_color == c.competitive_color &&
                      a.yaw == c.yaw && a.pitch == c.pitch && a.position.x == c.position.x &&
                      a.position.y == c.position.y && a.position.z == c.position.z,
                  "capture_players_fast player fields match sladar::live_source byte-for-byte");
        }
        check(fast.players[1].weapon == "AK-47" && fast.players[1].spotted == true,
              "capture_players_fast resolves weapon labels and spotted state");
    }

    // Verify direct_memory_runner waiting state and immediate stop without touching host /proc.
    {
        std::atomic<int> notifications{0};
        direct_memory_runner runner(
            [](std::string& diag) -> std::optional<direct_memory_runner::attached_session> {
                diag = "CS2 process not found: cs2; retrying automatic discovery every 2 seconds";
                return std::nullopt;
            },
            [](const process_identity&) { return false; });
        runner.start(
            [](void* data) {
                auto* count = static_cast<std::atomic<int>*>(data);
                count->fetch_add(1);
            },
            &notifications, 4U, true);
        for (int i = 0; i < 100 && notifications.load() == 0; ++i) {
            usleep(5000);
        }
        runner.set_poll_ms(8U);
        runner.set_players_only(false);
        radar_snapshot latest;
        std::string status;
        unsigned int hz = 999U;
        runner.latest(latest, status, hz);
        runner.stop();
        check(!runner.is_running() && notifications.load() >= 1 && latest.source == source_mode::waiting &&
                  !status.empty() && hz == 0U,
              "direct_memory_runner publishes waiting diagnostic and joins promptly on stop");
    }

    // Verify direct_memory_runner live capture mode using the synthetic session without touching host /proc.
    {
        std::atomic<int> notifications{0};
        direct_memory_runner runner(
            [mem, b](std::string& diag) -> std::optional<direct_memory_runner::attached_session> {
                diag.clear();
                direct_memory_runner::attached_session s;
                s.identity = process_identity{12345U, 999U};
                s.memory = mem;
                s.bindings = b;
                s.full_source = std::make_shared<live_source>(mem, b, 12345U);
                return s;
            },
            [](const process_identity& id) { return id.pid == 12345U; });
        runner.start(
            [](void* data) {
                auto* count = static_cast<std::atomic<int>*>(data);
                count->fetch_add(1);
            },
            &notifications, 4U, true);
        for (int i = 0; i < 100 && notifications.load() == 0; ++i) {
            usleep(5000);
        }
        runner.clear_notify_flag();
        runner.set_players_only(false);
        for (int i = 0; i < 100 && notifications.load() < 2; ++i) {
            usleep(5000);
        }
        radar_snapshot latest;
        std::string status;
        unsigned int hz = 0U;
        runner.latest(latest, status, hz);
        runner.stop();
        check(!runner.is_running() && notifications.load() >= 2 && latest.source == source_mode::live &&
                  latest.players.size() == 2 && status.find("12345") != std::string::npos && runner.version() >= 2,
              "direct_memory_runner streams live snapshots across fast and full modes and joins cleanly");
    }

    // Stress-test high-frequency fast capture + zero-alloc box projection with reusable scratch buffer.
    {
        mem->write_val(local_pawn + static_cast<std::uintptr_t>(b.eye_angles), vec3{0.0F, -18.0F, 0.0F});
        std::vector<std::uint8_t> scratch;
        std::array<projected_enemy_box, 64> boxes{};
        const overlay_render_config cfg = parse_overlay_render_config(default_overlay_config_json);
        std::size_t total_boxes = 0;
        for (std::uint64_t iter = 0; iter < 5000; ++iter) {
            const radar_snapshot snap = capture_players_fast(*mem, b, iter + 1, &scratch);
            total_boxes += compute_enemy_boxes_into(snap, cfg, 1920.0, 1080.0, boxes.data(), boxes.size());
        }
        check(scratch.size() == (64U + 1U) * static_cast<std::size_t>(b.identity_size) && total_boxes == 5000U,
              "5000-iteration fast capture + zero-alloc box projection stress loop completes cleanly");
    }

    // Verify a single transient identity check failure does not drop an active session.
    {
        std::atomic<int> discover_calls{0};
        std::atomic<int> alive_checks{0};
        direct_memory_runner runner(
            [mem, b, &discover_calls](std::string& diag) -> std::optional<direct_memory_runner::attached_session> {
                discover_calls.fetch_add(1);
                diag.clear();
                direct_memory_runner::attached_session s;
                s.identity = process_identity{12345U, 999U};
                s.memory = mem;
                s.bindings = b;
                s.full_source = std::make_shared<live_source>(mem, b, 12345U);
                return s;
            },
            [&alive_checks](const process_identity&) {
                const int n = alive_checks.fetch_add(1);
                return n != 0;  // Single transient miss on first check, then healthy.
            });
        runner.start(nullptr, nullptr, 4U, true);
        for (int i = 0; i < 120 && alive_checks.load() < 2; ++i) {
            usleep(10000);
        }
        runner.stop();
        check(discover_calls.load() == 1 && alive_checks.load() >= 2,
              "single transient identity check glitch does not trigger redundant re-attachment");
    }
}

}  // namespace

int main() {
    test_geometry();
    test_urls();
    test_hotkeys();
    test_cli_arguments();
    test_settings_store_and_bridge();
    test_ipc_roundtrip();
    test_escaping();
    test_render_config_and_overrides();
    test_box_projection_and_health_gradient();
    test_web_sse_source_and_json_parser();
    test_direct_fast_capture_parity_with_live_source();
    if (failures != 0) {
        std::fprintf(stderr, "%d overlay test(s) failed\n", failures);
        return 1;
    }
    std::printf("All overlay tests passed.\n");
    return 0;
}
