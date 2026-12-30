#pragma once

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>
#include <unistd.h>

namespace sladar::overlay {

inline constexpr std::uint16_t default_port = 8380;
inline constexpr const char* default_url = "http://127.0.0.1:8380/";
inline constexpr const char* default_hotkey = "Alt+Shift+S";
inline constexpr int default_window_width = 960;
inline constexpr int default_window_height = 640;
inline constexpr int min_window_width = 280;
inline constexpr int min_window_height = 200;
inline constexpr int resize_border_px = 8;
inline constexpr unsigned int default_memory_limit_mb = 256;
inline constexpr unsigned int max_memory_limit_mb = 4096;

// Standard X11 modifier masks (<X11/X.h>).
inline constexpr unsigned int shift_mask = 1U << 0;
inline constexpr unsigned int lock_mask = 1U << 1;
inline constexpr unsigned int control_mask = 1U << 2;
inline constexpr unsigned int mod1_mask = 1U << 3;  // Alt
inline constexpr unsigned int mod2_mask = 1U << 4;  // NumLock
inline constexpr unsigned int mod4_mask = 1U << 6;  // Super / Meta

inline constexpr int max_geometry_size = 32767;
inline constexpr int min_geometry_coord = -32768;
inline constexpr int max_geometry_coord = 32767;
inline constexpr int max_monitor_index = 63;
inline constexpr std::size_t max_url_length = 2048;
inline constexpr std::size_t max_hotkey_length = 64;
inline constexpr std::size_t max_socket_path_length = 100;

enum class backend_preference {
    auto_detect,
    wayland,
    x11,
};

enum class remote_command {
    none,
    toggle_click_through,
    set_passthrough,
    set_interactive,
    toggle_controls,
    toggle_fullscreen,
    reload,
    quit,
};

// Matches GdkWindowEdge integer values (0..7) for direct drag handoff.
enum class resize_edge : int {
    none = -1,
    north_west = 0,
    north = 1,
    north_east = 2,
    west = 3,
    east = 4,
    south_west = 5,
    south = 6,
    south_east = 7,
};

struct geometry_spec {
    int width{};
    int height{};
    int x{};
    int y{};

    bool operator==(const geometry_spec&) const = default;
};

struct hotkey_spec {
    unsigned int modifiers{};
    std::string key;
    std::string label;

    bool operator==(const hotkey_spec&) const = default;
};

struct overlay_options {
    std::string url{default_url};
    std::optional<geometry_spec> geometry;
    std::optional<int> monitor;
    backend_preference backend{backend_preference::auto_detect};
    remote_command command{remote_command::none};
    bool windowed{false};
    bool decorated{false};
    bool click_through{true};
    bool hide_controls{false};
    unsigned int memory_limit_mb{default_memory_limit_mb};
    std::string socket_path;
    hotkey_spec hotkey{mod1_mask | shift_mask, "s", default_hotkey};
};

inline bool parse_int(std::string_view text, int& output) {
    if (text.empty()) {
        return false;
    }
    const auto result = std::from_chars(text.data(), text.data() + text.size(), output);
    return result.ec == std::errc{} && result.ptr == text.data() + text.size();
}

inline bool parse_signed_offset(std::string_view text, int& output) {
    if (text.size() < 2 || (text[0] != '+' && text[0] != '-')) {
        return false;
    }
    if (text[0] == '+') {
        text.remove_prefix(1);
        if (text.empty() || text[0] == '+') {
            return false;
        }
    }
    if (text[0] == '-' && (text.size() < 2 || !std::isdigit(static_cast<unsigned char>(text[1])))) {
        return false;
    }
    if (text[0] != '-' && !std::isdigit(static_cast<unsigned char>(text[0]))) {
        return false;
    }
    int value{};
    if (!parse_int(text, value) || value < min_geometry_coord || value > max_geometry_coord) {
        return false;
    }
    output = value;
    return true;
}

inline bool parse_geometry(std::string_view text, geometry_spec& output, std::string& error) {
    const std::size_t sep = text.find_first_of("xX");
    if (sep == std::string_view::npos || sep == 0 || sep + 1 >= text.size()) {
        error = "Invalid --geometry (expected WxH or WxH+X+Y)";
        return false;
    }
    int width{};
    if (!parse_int(text.substr(0, sep), width) || width < min_window_width || width > max_geometry_size) {
        error = "Invalid --geometry width (expected 280..32767)";
        return false;
    }

    const std::string_view rest = text.substr(sep + 1);
    const std::size_t first_sign = rest.find_first_of("+-");
    if (first_sign == std::string_view::npos) {
        int height{};
        if (!parse_int(rest, height) || height < min_window_height || height > max_geometry_size) {
            error = "Invalid --geometry height (expected 200..32767)";
            return false;
        }
        output = geometry_spec{width, height, 0, 0};
        return true;
    }

    int height{};
    if (first_sign == 0 || !parse_int(rest.substr(0, first_sign), height) || height < min_window_height ||
        height > max_geometry_size) {
        error = "Invalid --geometry height (expected 200..32767)";
        return false;
    }

    const std::string_view offsets = rest.substr(first_sign);
    std::size_t search_from = 1;
    if (offsets.size() >= 2 && offsets[0] == '+' && offsets[1] == '-') {
        search_from = 2;
    }
    const std::size_t second_sign = offsets.find_first_of("+-", search_from);
    if (second_sign == std::string_view::npos) {
        error = "Invalid --geometry (expected both X and Y offsets, e.g. WxH+X+Y)";
        return false;
    }

    int x{};
    int y{};
    if (!parse_signed_offset(offsets.substr(0, second_sign), x) ||
        !parse_signed_offset(offsets.substr(second_sign), y)) {
        error = "Invalid --geometry offsets (expected WxH+X+Y with coordinates in -32768..32767)";
        return false;
    }

    output = geometry_spec{width, height, x, y};
    return true;
}

inline bool validate_url(std::string_view url, std::string& error) {
    if (url.empty() || url.size() > max_url_length) {
        error = "--url must be a non-empty http:// or https:// URL";
        return false;
    }
    std::size_t prefix_len = 0;
    if (url.starts_with("http://")) {
        prefix_len = 7;
    } else if (url.starts_with("https://")) {
        prefix_len = 8;
    } else {
        error = "--url must start with http:// or https://";
        return false;
    }
    for (unsigned char ch : url) {
        if (ch <= 0x20U || ch >= 0x7FU || ch == '"' || ch == '\'' || ch == '<' || ch == '>') {
            error = "--url contains invalid characters";
            return false;
        }
    }
    const std::string_view after_scheme = url.substr(prefix_len);
    const std::size_t authority_end = after_scheme.find_first_of("/?#");
    const std::string_view authority =
        authority_end == std::string_view::npos ? after_scheme : after_scheme.substr(0, authority_end);
    if (authority.empty() || authority[0] == ':' || authority[0] == '@') {
        error = "--url must include a valid host";
        return false;
    }
    return true;
}

inline std::string ascii_lower(std::string_view text) {
    std::string result;
    result.reserve(text.size());
    for (unsigned char ch : text) {
        result.push_back(static_cast<char>(std::tolower(ch)));
    }
    return result;
}

inline std::optional<std::string_view> canonical_x11_keysym(std::string_view lower_key) {
    if (lower_key == "insert") return "Insert";
    if (lower_key == "delete") return "Delete";
    if (lower_key == "home") return "Home";
    if (lower_key == "end") return "End";
    if (lower_key == "pause") return "Pause";
    if (lower_key == "print") return "Print";
    if (lower_key == "scroll_lock") return "Scroll_Lock";
    if (lower_key == "tab") return "Tab";
    if (lower_key == "return") return "Return";
    if (lower_key == "escape") return "Escape";
    if (lower_key == "backspace") return "BackSpace";
    if (lower_key == "page_up") return "Page_Up";
    if (lower_key == "page_down") return "Page_Down";
    if (lower_key == "space") return "space";
    return std::nullopt;
}

inline bool is_standalone_hotkey_key(std::string_view lower_key) {
    if (lower_key.size() >= 2 && lower_key[0] == 'f') {
        int num{};
        if (parse_int(lower_key.substr(1), num) && num >= 1 && num <= 24) {
            return true;
        }
    }
    return lower_key == "insert" || lower_key == "delete" || lower_key == "home" || lower_key == "end" ||
           lower_key == "pause" || lower_key == "print" || lower_key == "scroll_lock";
}

inline bool parse_hotkey(std::string_view text, hotkey_spec& output, std::string& error) {
    if (text.empty() || text.size() > max_hotkey_length) {
        error = "Invalid --hotkey (expected e.g. Alt+Shift+S or F9)";
        return false;
    }

    unsigned int modifiers = 0;
    std::string_view remaining = text;
    std::string_view key_token;

    while (true) {
        const std::size_t plus = remaining.find('+');
        if (plus == std::string_view::npos) {
            key_token = remaining;
            break;
        }
        const std::string_view mod_token = remaining.substr(0, plus);
        remaining.remove_prefix(plus + 1);
        if (mod_token.empty() || remaining.empty()) {
            error = "Invalid --hotkey syntax (empty token around '+')";
            return false;
        }
        const std::string lower = ascii_lower(mod_token);
        if (lower == "ctrl" || lower == "control") {
            modifiers |= control_mask;
        } else if (lower == "alt" || lower == "mod1") {
            modifiers |= mod1_mask;
        } else if (lower == "shift") {
            modifiers |= shift_mask;
        } else if (lower == "super" || lower == "meta" || lower == "mod4") {
            modifiers |= mod4_mask;
        } else {
            error = "Unknown --hotkey modifier: " + std::string{mod_token};
            return false;
        }
    }

    if (key_token.empty()) {
        error = "Invalid --hotkey (missing key name)";
        return false;
    }
    for (unsigned char ch : key_token) {
        if (!std::isalnum(ch) && ch != '_') {
            error = "Invalid --hotkey key name: " + std::string{key_token};
            return false;
        }
    }

    const std::string lower_key = ascii_lower(key_token);
    if (lower_key == "ctrl" || lower_key == "control" || lower_key == "alt" || lower_key == "mod1" ||
        lower_key == "shift" || lower_key == "super" || lower_key == "meta" || lower_key == "mod4") {
        error = "--hotkey must end with a non-modifier key";
        return false;
    }
    if (modifiers == 0 && !is_standalone_hotkey_key(lower_key)) {
        error = "--hotkey requires a modifier (Ctrl/Alt/Shift/Super) unless using a function or navigation key";
        return false;
    }

    std::string keysym_name;
    std::string key_label;
    if (key_token.size() == 1 && std::isalpha(static_cast<unsigned char>(key_token[0]))) {
        keysym_name.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(key_token[0]))));
        key_label.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(key_token[0]))));
    } else if (lower_key.size() >= 2 && lower_key[0] == 'f' && is_standalone_hotkey_key(lower_key)) {
        keysym_name = "F" + std::string{lower_key.substr(1)};
        key_label = keysym_name;
    } else if (const auto canonical = canonical_x11_keysym(lower_key)) {
        keysym_name = std::string{*canonical};
        key_label = keysym_name == "space" ? "Space" : keysym_name;
    } else {
        keysym_name = std::string{key_token};
        key_label = std::string{key_token};
    }

    std::string label;
    auto append_mod = [&](const char* name) {
        if (!label.empty()) {
            label.push_back('+');
        }
        label += name;
    };
    if ((modifiers & control_mask) != 0) append_mod("Ctrl");
    if ((modifiers & mod1_mask) != 0) append_mod("Alt");
    if ((modifiers & shift_mask) != 0) append_mod("Shift");
    if ((modifiers & mod4_mask) != 0) append_mod("Super");
    if (!label.empty()) {
        label.push_back('+');
    }
    label += key_label;

    output = hotkey_spec{modifiers, std::move(keysym_name), std::move(label)};
    return true;
}

inline const char* command_wire_name(remote_command cmd) {
    switch (cmd) {
        case remote_command::toggle_click_through:
            return "toggle";
        case remote_command::set_passthrough:
            return "passthrough";
        case remote_command::set_interactive:
            return "interactive";
        case remote_command::toggle_controls:
            return "toggle-controls";
        case remote_command::toggle_fullscreen:
            return "toggle-fullscreen";
        case remote_command::reload:
            return "reload";
        case remote_command::quit:
            return "quit";
        case remote_command::none:
            return "";
    }
    return "";
}

inline remote_command parse_command_wire_name(std::string_view text) {
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == ' ')) {
        text.remove_suffix(1);
    }
    if (text == "toggle") return remote_command::toggle_click_through;
    if (text == "passthrough") return remote_command::set_passthrough;
    if (text == "interactive") return remote_command::set_interactive;
    if (text == "toggle-controls") return remote_command::toggle_controls;
    if (text == "toggle-fullscreen") return remote_command::toggle_fullscreen;
    if (text == "reload") return remote_command::reload;
    if (text == "quit") return remote_command::quit;
    return remote_command::none;
}

inline std::string default_socket_path() {
    if (const char* runtime_dir = std::getenv("XDG_RUNTIME_DIR"); runtime_dir && runtime_dir[0] == '/') {
        std::string candidate = std::string{runtime_dir};
        if (!candidate.empty() && candidate.back() == '/') {
            candidate.pop_back();
        }
        candidate += "/sladar-overlay.sock";
        if (candidate.size() <= max_socket_path_length) {
            return candidate;
        }
    }
    return "/tmp/sladar-overlay-" + std::to_string(static_cast<unsigned long>(getuid())) + ".sock";
}

inline resize_edge hit_test_resize_edge(double x, double y, int width, int height, int border = resize_border_px) {
    if (width <= 0 || height <= 0 || border <= 0) {
        return resize_edge::none;
    }
    const bool left = x >= 0.0 && x < static_cast<double>(border);
    const bool right = x <= static_cast<double>(width) && x >= static_cast<double>(width - border);
    const bool top = y >= 0.0 && y < static_cast<double>(border);
    const bool bottom = y <= static_cast<double>(height) && y >= static_cast<double>(height - border);

    if (top && left) return resize_edge::north_west;
    if (top && right) return resize_edge::north_east;
    if (bottom && left) return resize_edge::south_west;
    if (bottom && right) return resize_edge::south_east;
    if (top) return resize_edge::north;
    if (bottom) return resize_edge::south;
    if (left) return resize_edge::west;
    if (right) return resize_edge::east;
    return resize_edge::none;
}

inline const char* cursor_name_for_edge(resize_edge edge) {
    switch (edge) {
        case resize_edge::north_west:
            return "nw-resize";
        case resize_edge::north:
            return "n-resize";
        case resize_edge::north_east:
            return "ne-resize";
        case resize_edge::west:
            return "w-resize";
        case resize_edge::east:
            return "e-resize";
        case resize_edge::south_west:
            return "sw-resize";
        case resize_edge::south:
            return "s-resize";
        case resize_edge::south_east:
            return "se-resize";
        case resize_edge::none:
            return "default";
    }
    return "default";
}

struct layer_drag_state {
    bool active{false};
    bool moving{false};
    resize_edge edge{resize_edge::none};
    double anchor_local_x{0.0};
    double anchor_local_y{0.0};
    double right_offset{0.0};
    double bottom_offset{0.0};
};

// Computes the next floating geometry on Wayland layer-shell using surface-local
// coordinates (Wayland does not expose global pointer coordinates).
inline geometry_spec apply_layer_drag(const geometry_spec& current, const layer_drag_state& drag, double local_x,
                                      double local_y, int monitor_width, int monitor_height) {
    geometry_spec next = current;
    const int max_w = monitor_width > 0 ? std::max(min_window_width, monitor_width) : max_geometry_size;
    const int max_h = monitor_height > 0 ? std::max(min_window_height, monitor_height) : max_geometry_size;

    if (drag.moving) {
        const int dx = static_cast<int>(std::lround(local_x - drag.anchor_local_x));
        const int dy = static_cast<int>(std::lround(local_y - drag.anchor_local_y));
        next.x = std::clamp(current.x + dx, 0, std::max(0, max_w - current.width));
        next.y = std::clamp(current.y + dy, 0, std::max(0, max_h - current.height));
        return next;
    }

    const bool has_west = drag.edge == resize_edge::west || drag.edge == resize_edge::north_west ||
                          drag.edge == resize_edge::south_west;
    const bool has_east = drag.edge == resize_edge::east || drag.edge == resize_edge::north_east ||
                          drag.edge == resize_edge::south_east;
    const bool has_north = drag.edge == resize_edge::north || drag.edge == resize_edge::north_west ||
                           drag.edge == resize_edge::north_east;
    const bool has_south = drag.edge == resize_edge::south || drag.edge == resize_edge::south_west ||
                           drag.edge == resize_edge::south_east;

    if (has_west) {
        const int right_edge = current.x + current.width;
        const int dx = static_cast<int>(std::lround(local_x - drag.anchor_local_x));
        const int new_x = std::clamp(current.x + dx, 0, std::max(0, right_edge - min_window_width));
        next.x = new_x;
        next.width = std::clamp(right_edge - new_x, min_window_width, max_w);
    } else if (has_east) {
        const int raw_w = static_cast<int>(std::lround(local_x + drag.right_offset));
        next.width = std::clamp(raw_w, min_window_width, std::max(min_window_width, max_w - current.x));
    }

    if (has_north) {
        const int bottom_edge = current.y + current.height;
        const int dy = static_cast<int>(std::lround(local_y - drag.anchor_local_y));
        const int new_y = std::clamp(current.y + dy, 0, std::max(0, bottom_edge - min_window_height));
        next.y = new_y;
        next.height = std::clamp(bottom_edge - new_y, min_window_height, max_h);
    } else if (has_south) {
        const int raw_h = static_cast<int>(std::lround(local_y + drag.bottom_offset));
        next.height = std::clamp(raw_h, min_window_height, std::max(min_window_height, max_h - current.y));
    }

    return next;
}

inline geometry_spec default_windowed_geometry(int monitor_x, int monitor_y, int monitor_w, int monitor_h) {
    const int w = std::clamp(std::min(default_window_width, monitor_w * 3 / 4), min_window_width,
                             std::max(min_window_width, monitor_w));
    const int h = std::clamp(std::min(default_window_height, monitor_h * 3 / 4), min_window_height,
                             std::max(min_window_height, monitor_h));
    const int x = monitor_x + std::max(0, (monitor_w - w) / 2);
    const int y = monitor_y + std::max(0, (monitor_h - h) / 2);
    return geometry_spec{w, h, x, y};
}

inline std::string escape_html(std::string_view text) {
    std::string output;
    output.reserve(text.size());
    for (char ch : text) {
        switch (ch) {
            case '&':
                output += "&amp;";
                break;
            case '<':
                output += "&lt;";
                break;
            case '>':
                output += "&gt;";
                break;
            case '"':
                output += "&quot;";
                break;
            case '\'':
                output += "&#39;";
                break;
            default:
                output.push_back(ch);
                break;
        }
    }
    return output;
}

inline std::string escape_js_string(std::string_view text) {
    std::string output;
    output.reserve(text.size());
    for (unsigned char ch : text) {
        switch (ch) {
            case '\\':
                output += "\\\\";
                break;
            case '\'':
                output += "\\'";
                break;
            case '"':
                output += "\\\"";
                break;
            case '\n':
                output += "\\n";
                break;
            case '\r':
                output += "\\r";
                break;
            case '\t':
                output += "\\t";
                break;
            case '<':
                output += "\\u003c";
                break;
            case '>':
                output += "\\u003e";
                break;
            default:
                if (ch >= 0x20U && ch < 0x7FU) {
                    output.push_back(static_cast<char>(ch));
                }
                break;
        }
    }
    return output;
}

inline std::string_view usage_text() {
    return "sladar-overlay — Wayland & X11 transparent web overlay shell for Sladar\n\n"
           "usage: sladar-overlay [options]\n"
           "       sladar-overlay [--socket PATH] <remote-action>\n\n"
           "Startup options:\n"
           "  --url URL              Sladar web UI URL (default: http://127.0.0.1:8380/)\n"
           "  --port PORT            shorthand for http://127.0.0.1:PORT/ (1..65535)\n"
           "  --backend MODE         display backend: auto, wayland, or x11 (default: auto)\n"
           "  --windowed             start as a resizable floating window instead of fullscreen\n"
           "  --geometry WxH[+X+Y]   start windowed at explicit size and optional position\n"
           "  --monitor INDEX        0-based monitor index (default: primary)\n"
           "  --decorated            show native OS titlebar and window borders when windowed\n"
           "  --click-through        start with mouse/keyboard pass-through enabled (default)\n"
           "  --no-click-through     start in interactive mode\n"
           "  --hide-controls        hide Sladar top bar and zoom controls during click-through\n"
           "  --hotkey SPEC          global X11 toggle shortcut (default: Alt+Shift+S)\n"
           "  --memory-limit-mb N    WebKit memory pressure limit in MB, 0 disables (default: 256)\n"
           "  --socket PATH          Unix control socket path (default: $XDG_RUNTIME_DIR/sladar-overlay.sock)\n"
           "  -h, --help             show this help\n\n"
           "Remote actions (for Wayland compositor keybinds or scripts):\n"
           "  --toggle               toggle click-through on a running overlay\n"
           "  --passthrough          enable click-through on a running overlay\n"
           "  --interactive          switch a running overlay to interactive mode\n"
           "  --toggle-controls      toggle hiding controls during click-through\n"
           "  --toggle-fullscreen    toggle between fullscreen and resizable floating mode\n"
           "  --reload               reload the Sladar page\n"
           "  --quit                 exit a running overlay cleanly\n\n"
           "In interactive mode, drag any window edge/corner to resize, drag the Move grip (or\n"
           "Alt+Left-drag) to move, and press F11 (or click Window/Full) to toggle fullscreen.\n"
           "SIGUSR1 also toggles click-through and SIGUSR2 toggles control hiding.\n";
}

inline bool parse_arguments(int argc, char** argv, overlay_options& output, std::string& error, bool& help) {
    bool has_url = false;
    bool has_port = false;
    bool has_geometry = false;
    bool has_monitor = false;
    bool has_startup_only = false;

    auto set_command = [&](remote_command cmd) -> bool {
        if (output.command != remote_command::none) {
            error = "Specify only one remote control action";
            return false;
        }
        output.command = cmd;
        return true;
    };

    for (int i = 1; i < argc; ++i) {
        const std::string_view arg{argv[i]};
        if (arg == "--help" || arg == "-h") {
            help = true;
            return true;
        }
        if (arg == "--toggle") {
            if (!set_command(remote_command::toggle_click_through)) return false;
            continue;
        }
        if (arg == "--passthrough") {
            if (!set_command(remote_command::set_passthrough)) return false;
            continue;
        }
        if (arg == "--interactive") {
            if (!set_command(remote_command::set_interactive)) return false;
            continue;
        }
        if (arg == "--toggle-controls") {
            if (!set_command(remote_command::toggle_controls)) return false;
            continue;
        }
        if (arg == "--toggle-fullscreen") {
            if (!set_command(remote_command::toggle_fullscreen)) return false;
            continue;
        }
        if (arg == "--reload") {
            if (!set_command(remote_command::reload)) return false;
            continue;
        }
        if (arg == "--quit") {
            if (!set_command(remote_command::quit)) return false;
            continue;
        }
        if (arg == "--click-through") {
            output.click_through = true;
            has_startup_only = true;
            continue;
        }
        if (arg == "--no-click-through") {
            output.click_through = false;
            has_startup_only = true;
            continue;
        }
        if (arg == "--windowed") {
            output.windowed = true;
            has_startup_only = true;
            continue;
        }
        if (arg == "--decorated") {
            output.decorated = true;
            has_startup_only = true;
            continue;
        }
        if (arg == "--hide-controls") {
            output.hide_controls = true;
            has_startup_only = true;
            continue;
        }
        if (arg == "--url" || arg == "--port" || arg == "--backend" || arg == "--geometry" || arg == "--monitor" ||
            arg == "--hotkey" || arg == "--memory-limit-mb" || arg == "--socket") {
            if (++i >= argc) {
                error = std::string{arg} + " requires a value";
                return false;
            }
            const std::string_view value{argv[i]};
            if (arg == "--socket") {
                if (value.empty() || value.size() > max_socket_path_length) {
                    error = "--socket path must be 1..100 bytes";
                    return false;
                }
                output.socket_path = std::string{value};
                continue;
            }
            has_startup_only = true;
            if (arg == "--url") {
                if (!validate_url(value, error)) {
                    return false;
                }
                output.url = std::string{value};
                has_url = true;
            } else if (arg == "--port") {
                int port{};
                if (!parse_int(value, port) || port < 1 || port > 65535) {
                    error = "--port must be between 1 and 65535";
                    return false;
                }
                output.url = "http://127.0.0.1:" + std::to_string(port) + "/";
                has_port = true;
            } else if (arg == "--backend") {
                const std::string lower = ascii_lower(value);
                if (lower == "auto") {
                    output.backend = backend_preference::auto_detect;
                } else if (lower == "wayland") {
                    output.backend = backend_preference::wayland;
                } else if (lower == "x11") {
                    output.backend = backend_preference::x11;
                } else {
                    error = "--backend must be auto, wayland, or x11";
                    return false;
                }
            } else if (arg == "--geometry") {
                geometry_spec spec{};
                if (!parse_geometry(value, spec, error)) {
                    return false;
                }
                output.geometry = spec;
                output.windowed = true;
                has_geometry = true;
            } else if (arg == "--monitor") {
                int index{};
                if (!parse_int(value, index) || index < 0 || index > max_monitor_index) {
                    error = "--monitor must be between 0 and 63";
                    return false;
                }
                output.monitor = index;
                has_monitor = true;
            } else if (arg == "--hotkey") {
                hotkey_spec spec{};
                if (!parse_hotkey(value, spec, error)) {
                    return false;
                }
                output.hotkey = std::move(spec);
            } else if (arg == "--memory-limit-mb") {
                int mb{};
                if (!parse_int(value, mb) || mb < 0 || static_cast<unsigned int>(mb) > max_memory_limit_mb) {
                    error = "--memory-limit-mb must be between 0 and 4096";
                    return false;
                }
                output.memory_limit_mb = static_cast<unsigned int>(mb);
            }
            continue;
        }
        error = "Unknown option: " + std::string{arg};
        return false;
    }

    if (output.command != remote_command::none && has_startup_only) {
        error = "Remote control actions can only be combined with --socket";
        return false;
    }
    if (has_url && has_port) {
        error = "Use only one of --url and --port";
        return false;
    }
    if (has_geometry && has_monitor) {
        error = "Use only one of --geometry and --monitor";
        return false;
    }
    if (output.socket_path.empty()) {
        output.socket_path = default_socket_path();
    }
    return true;
}

}  // namespace sladar::overlay
