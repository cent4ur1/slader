#pragma once

#include <algorithm>
#include <cctype>
#include <charconv>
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
inline constexpr int min_window_width = 280;
inline constexpr int min_window_height = 200;
inline constexpr int default_menu_width = 560;
inline constexpr int default_menu_height = 760;
inline constexpr unsigned int default_memory_limit_mb = 0;
inline constexpr unsigned int max_memory_limit_mb = 4096;
inline constexpr unsigned int default_poll_ms = 4;
inline constexpr unsigned int min_poll_ms = 2;
inline constexpr unsigned int max_poll_ms = 50;

// Standard X11 / GDK modifier masks (<X11/X.h>, <gdk/gdktypes.h>).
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

enum class data_source_mode {
    web,
    memory,
};

enum class remote_command {
    none,
    toggle_menu,
    show_menu,
    hide_menu,
    reload,
    quit,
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
    std::optional<data_source_mode> source_override;
    std::optional<unsigned int> poll_ms_override;
    bool start_menu_hidden{false};  // By default, open the ImGui menu immediately when overlay runs.
    bool debug_telemetry{false};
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
        case remote_command::toggle_menu:
            return "toggle";
        case remote_command::show_menu:
            return "show-menu";
        case remote_command::hide_menu:
            return "hide-menu";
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
    if (text == "toggle") return remote_command::toggle_menu;
    if (text == "show-menu" || text == "show-ui" || text == "interactive") return remote_command::show_menu;
    if (text == "hide-menu" || text == "hide-ui" || text == "passthrough") return remote_command::hide_menu;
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
    return "sladar-overlay — Wayland & X11 transparent click-through overlay with ImGui menu\n\n"
           "usage: sladar-overlay [options]\n"
           "       sladar-overlay [--socket PATH] <remote-action>\n\n"
           "Startup options:\n"
           "  --url URL              Sladar web UI URL (default: http://127.0.0.1:8380/)\n"
           "  --port PORT            shorthand for http://127.0.0.1:PORT/ (1..65535)\n"
           "  --source MODE          override data source on startup: web or memory\n"
           "  --poll-ms N            override direct-memory poll interval in ms (2..50, default: 4)\n"
           "  --backend MODE         display backend: auto, wayland, or x11 (default: auto)\n"
           "  --monitor INDEX        0-based monitor index (default: primary monitor resolution)\n"
           "  --geometry WxH[+X+Y]   override overlay size/position instead of monitor resolution\n"
           "  --hide-menu            start with the ImGui menu window hidden\n"
           "  --hotkey SPEC          optional global X11 menu toggle hotkey (default: Alt+Shift+S)\n"
           "  --memory-limit-mb N    optional WebKit memory limit in MB, 0 disables (default: 0)\n"
           "  --debug                print periodic performance/RSS diagnostics to stderr\n"
           "  --socket PATH          Unix control socket path (default: $XDG_RUNTIME_DIR/sladar-overlay.sock)\n"
           "  -h, --help             show this help\n\n"
           "Remote actions:\n"
           "  --toggle               toggle ImGui menu window visibility (also SIGUSR1)\n"
           "  --show-menu            show the ImGui menu window\n"
           "  --hide-menu-now        hide the ImGui menu window (overlay stays active)\n"
           "  --reload               reload the Sladar overlay view\n"
           "  --quit                 exit a running overlay cleanly\n\n"
           "The transparent overlay matches your monitor resolution and stays 100% click-through.\n"
           "The ImGui menu opens alongside it and saves settings strictly for the overlay only.\n";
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
            if (!set_command(remote_command::toggle_menu)) return false;
            continue;
        }
        if (arg == "--show-menu" || arg == "--show-ui-now" || arg == "--interactive") {
            if (!set_command(remote_command::show_menu)) return false;
            continue;
        }
        if (arg == "--hide-menu-now" || arg == "--hide-ui" || arg == "--passthrough") {
            if (!set_command(remote_command::hide_menu)) return false;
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
        if (arg == "--hide-menu") {
            output.start_menu_hidden = true;
            has_startup_only = true;
            continue;
        }
        if (arg == "--debug") {
            output.debug_telemetry = true;
            has_startup_only = true;
            continue;
        }
        if (arg == "--show-ui" || arg == "--click-through" || arg == "--no-click-through") {
            output.start_menu_hidden = false;
            has_startup_only = true;
            continue;
        }
        if (arg == "--url" || arg == "--port" || arg == "--source" || arg == "--poll-ms" || arg == "--backend" ||
            arg == "--geometry" || arg == "--monitor" || arg == "--hotkey" || arg == "--memory-limit-mb" ||
            arg == "--socket") {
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
            } else if (arg == "--source") {
                const std::string lower = ascii_lower(value);
                if (lower == "web") {
                    output.source_override = data_source_mode::web;
                } else if (lower == "memory" || lower == "direct") {
                    output.source_override = data_source_mode::memory;
                } else {
                    error = "--source must be web or memory";
                    return false;
                }
            } else if (arg == "--poll-ms") {
                int ms{};
                if (!parse_int(value, ms) || ms < static_cast<int>(min_poll_ms) ||
                    ms > static_cast<int>(max_poll_ms)) {
                    error = "--poll-ms must be between 2 and 50";
                    return false;
                }
                output.poll_ms_override = static_cast<unsigned int>(ms);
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
