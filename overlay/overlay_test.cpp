#include "control_ipc.h"
#include "options.h"
#include "overlay_web.h"
#include "settings_store.h"

#include <cstdio>
#include <cstdlib>
#include <string>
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
                  options.command == remote_command::none && !options.start_menu_hidden && !options.geometry &&
                  !options.monitor && options.memory_limit_mb == 0 && !options.socket_path.empty() &&
                  options.hotkey.label == default_hotkey,
              "default options open ImGui menu immediately with full-monitor click-through overlay");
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

}  // namespace

int main() {
    test_geometry();
    test_urls();
    test_hotkeys();
    test_cli_arguments();
    test_settings_store_and_bridge();
    test_ipc_roundtrip();
    test_escaping();
    if (failures != 0) {
        std::fprintf(stderr, "%d overlay test(s) failed\n", failures);
        return 1;
    }
    std::printf("All overlay tests passed.\n");
    return 0;
}
