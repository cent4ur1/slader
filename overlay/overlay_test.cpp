#include "control_ipc.h"
#include "options.h"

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
    check(parse_hotkey("Super+Shift+space", spec, error) && spec.modifiers == (mod4_mask | shift_mask) &&
              spec.key == "space" && spec.label == "Shift+Super+Space",
          "parse Super+Shift+space");

    check(!parse_hotkey("", spec, error), "reject empty hotkey");
    check(!parse_hotkey("s", spec, error), "reject bare letter key without modifier");
    check(!parse_hotkey("Alt+", spec, error), "reject trailing plus");
    check(!parse_hotkey("+S", spec, error), "reject leading plus");
    check(!parse_hotkey("Alt++S", spec, error), "reject double plus");
    check(!parse_hotkey("Alt+Shift", spec, error), "reject modifier-only hotkey");
    check(!parse_hotkey("Hyper+S", spec, error), "reject unknown modifier");
    check(!parse_hotkey("Alt+S!", spec, error), "reject punctuation key token");
}

void test_cli_arguments() {
    using namespace sladar::overlay;
    {
        overlay_options options;
        std::string error;
        bool help = false;
        check(parse_args({"sladar-overlay"}, options, error, help), "default args succeed");
        check(!help && options.url == default_url && options.backend == backend_preference::auto_detect &&
                  options.command == remote_command::none && !options.windowed && !options.decorated &&
                  !options.geometry && !options.monitor && options.click_through && !options.hide_controls &&
                  options.memory_limit_mb == default_memory_limit_mb && !options.socket_path.empty() &&
                  options.hotkey.label == default_hotkey,
              "default option values");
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
                          "1200x700+100+50", "--decorated", "--no-click-through", "--hide-controls",
                          "--memory-limit-mb", "192", "--hotkey", "Ctrl+Shift+R", "--socket", "/tmp/test.sock"},
                         options, error, help),
              "valid combined startup flags succeed");
        check(options.url == "http://127.0.0.1:9100/" && options.backend == backend_preference::wayland &&
                  options.windowed && options.decorated && options.geometry == geometry_spec{1200, 700, 100, 50} &&
                  !options.click_through && options.hide_controls && options.memory_limit_mb == 192 &&
                  options.socket_path == "/tmp/test.sock" && options.hotkey.label == "Ctrl+Shift+R",
              "valid combined startup flags populate options");
    }
    {
        overlay_options options;
        std::string error;
        bool help = false;
        check(parse_args({"sladar-overlay", "--socket", "/tmp/a.sock", "--toggle"}, options, error, help) &&
                  options.command == remote_command::toggle_click_through && options.socket_path == "/tmp/a.sock",
              "remote --toggle with --socket succeeds");
    }
    {
        overlay_options options;
        std::string error;
        bool help = false;
        check(parse_args({"sladar-overlay", "--windowed", "--monitor", "1"}, options, error, help) &&
                  options.windowed && options.monitor == 1,
              "valid --windowed with --monitor");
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
        check(!parse_args({"sladar-overlay", "--memory-limit-mb", "99999"}, options, error, help),
              "reject out-of-range --memory-limit-mb");
        check(!parse_args({"sladar-overlay", "--port", "0"}, options, error, help), "reject port 0");
        check(!parse_args({"sladar-overlay", "--unknown"}, options, error, help), "reject unknown flag");
    }
}

void test_resize_math() {
    using namespace sladar::overlay;

    check(hit_test_resize_edge(2, 2, 800, 600) == resize_edge::north_west, "hit test NW corner");
    check(hit_test_resize_edge(400, 2, 800, 600) == resize_edge::north, "hit test N edge");
    check(hit_test_resize_edge(796, 3, 800, 600) == resize_edge::north_east, "hit test NE corner");
    check(hit_test_resize_edge(3, 300, 800, 600) == resize_edge::west, "hit test W edge");
    check(hit_test_resize_edge(795, 300, 800, 600) == resize_edge::east, "hit test E edge");
    check(hit_test_resize_edge(4, 595, 800, 600) == resize_edge::south_west, "hit test SW corner");
    check(hit_test_resize_edge(400, 596, 800, 600) == resize_edge::south, "hit test S edge");
    check(hit_test_resize_edge(796, 596, 800, 600) == resize_edge::south_east, "hit test SE corner");
    check(hit_test_resize_edge(400, 300, 800, 600) == resize_edge::none, "hit test interior returns none");

    // Layer-shell drag move: moving pointer +40,+25 shifts margin and self-stabilizes after compositor commit.
    geometry_spec cur{800, 600, 100, 100};
    layer_drag_state move_drag{true, true, resize_edge::none, 20.0, 15.0, 0.0, 0.0};
    cur = apply_layer_drag(cur, move_drag, 60.0, 40.0, 1920, 1080);
    check(cur == geometry_spec{800, 600, 140, 125}, "layer move shifts x/y by pointer delta");
    // After compositor shifts surface origin by (+40,+25), stationary pointer reports local (20,15) again.
    cur = apply_layer_drag(cur, move_drag, 20.0, 15.0, 1920, 1080);
    check(cur == geometry_spec{800, 600, 140, 125}, "layer move stabilizes with zero drift after commit");

    // Layer-shell SE resize & clamping to minimum size.
    geometry_spec box{600, 400, 100, 100};
    layer_drag_state se_drag{true, false, resize_edge::south_east, 598.0, 398.0, 2.0, 2.0};
    box = apply_layer_drag(box, se_drag, 700.0, 500.0, 1920, 1080);
    check(box == geometry_spec{702, 502, 100, 100}, "layer SE resize grows width and height");
    box = apply_layer_drag(box, se_drag, 50.0, 50.0, 1920, 1080);
    check(box == geometry_spec{min_window_width, min_window_height, 100, 100}, "layer SE resize clamps to min size");

    // Layer-shell NW resize shifts x/y while anchoring opposite SE corner.
    geometry_spec nw_box{600, 400, 200, 150};
    layer_drag_state nw_drag{true, false, resize_edge::north_west, 2.0, 2.0, 598.0, 398.0};
    nw_box = apply_layer_drag(nw_box, nw_drag, 52.0, 32.0, 1920, 1080);
    check(nw_box == geometry_spec{550, 370, 250, 180}, "layer NW resize shrinks while keeping SE corner anchored");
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

    // Second server on same path must not hijack an active listener.
    control_server duplicate;
    std::string dup_error;
    check(!duplicate.start(sock, dup_error), "duplicate control_server refuses to hijack active socket");

    // Send a remote command from a client thread and accept on server.
    bool client_ok = false;
    std::string client_error;
    std::thread client([&] {
        client_ok = send_remote_command(sock, remote_command::toggle_click_through, client_error);
    });

    remote_command received = remote_command::none;
    for (int attempt = 0; attempt < 50 && received == remote_command::none; ++attempt) {
        if (!server.accept_one(received)) {
            usleep(5000);
        }
    }
    client.join();
    check(client_ok && received == remote_command::toggle_click_through, "IPC round-trip delivers toggle command");

    server.stop();
    check(stat(sock.c_str(), &st) != 0, "control_server unlinks socket on stop");
}

void test_escaping() {
    using namespace sladar::overlay;
    check(escape_html("<a&b>\"'c") == "&lt;a&amp;b&gt;&quot;&#39;c", "escape_html escapes HTML metacharacters");
    check(escape_js_string("Alt+'S'\\<x>\n") == "Alt+\\'S\\'\\\\\\u003cx\\u003e\\n",
          "escape_js_string escapes JS delimiters and angle brackets");
}

}  // namespace

int main() {
    test_geometry();
    test_urls();
    test_hotkeys();
    test_cli_arguments();
    test_resize_math();
    test_ipc_roundtrip();
    test_escaping();
    if (failures != 0) {
        std::fprintf(stderr, "%d overlay test(s) failed\n", failures);
        return 1;
    }
    std::printf("All overlay tests passed.\n");
    return 0;
}
