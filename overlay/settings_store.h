#pragma once

#include <cerrno>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <optional>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>

namespace sladar::overlay {

inline constexpr std::size_t max_settings_bytes = 32768;

inline std::string default_settings_path() {
    if (const char* xdg = std::getenv("XDG_CONFIG_HOME"); xdg && xdg[0] == '/') {
        std::string dir{xdg};
        while (dir.size() > 1 && dir.back() == '/') {
            dir.pop_back();
        }
        return dir + "/sladar-overlay/settings.json";
    }
    if (const char* home = std::getenv("HOME"); home && home[0] == '/') {
        std::string dir{home};
        while (dir.size() > 1 && dir.back() == '/') {
            dir.pop_back();
        }
        return dir + "/.config/sladar-overlay/settings.json";
    }
    return "/tmp/sladar-overlay-" + std::to_string(static_cast<unsigned long>(getuid())) + "-settings.json";
}

inline bool ensure_parent_directory(std::string_view file_path) {
    const std::size_t slash = file_path.rfind('/');
    if (slash == std::string_view::npos || slash == 0) {
        return true;
    }
    const std::string dir{file_path.substr(0, slash)};
    for (std::size_t pos = 1; pos < dir.size(); ++pos) {
        if (dir[pos] == '/') {
            const std::string prefix = dir.substr(0, pos);
            if (mkdir(prefix.c_str(), 0700) != 0 && errno != EEXIST) {
                return false;
            }
        }
    }
    return mkdir(dir.c_str(), 0700) == 0 || errno == EEXIST;
}

inline bool looks_like_json_object(std::string_view text) {
    if (text.size() < 2 || text.size() > max_settings_bytes) {
        return false;
    }
    return text.front() == '{' && text.back() == '}';
}

inline std::optional<std::string> load_overlay_settings(const std::string& path) {
    const int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) {
        return std::nullopt;
    }
    struct stat st{};
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0 ||
        static_cast<std::size_t>(st.st_size) > max_settings_bytes) {
        close(fd);
        return std::nullopt;
    }
    std::string content(static_cast<std::size_t>(st.st_size), '\0');
    std::size_t offset = 0;
    while (offset < content.size()) {
        const ssize_t n = read(fd, content.data() + offset, content.size() - offset);
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n <= 0) {
            close(fd);
            return std::nullopt;
        }
        offset += static_cast<std::size_t>(n);
    }
    close(fd);
    if (!looks_like_json_object(content)) {
        return std::nullopt;
    }
    return content;
}

inline bool save_overlay_settings(const std::string& path, std::string_view json) {
    if (!looks_like_json_object(json)) {
        return false;
    }
    if (!ensure_parent_directory(path)) {
        return false;
    }
    const std::string tmp = path + ".tmp." + std::to_string(static_cast<unsigned long>(getpid()));
    const int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0) {
        return false;
    }
    std::size_t offset = 0;
    while (offset < json.size()) {
        const ssize_t n = write(fd, json.data() + offset, json.size() - offset);
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n <= 0) {
            close(fd);
            unlink(tmp.c_str());
            return false;
        }
        offset += static_cast<std::size_t>(n);
    }
    fchmod(fd, 0600);
    if (close(fd) != 0) {
        unlink(tmp.c_str());
        return false;
    }
    if (rename(tmp.c_str(), path.c_str()) != 0) {
        unlink(tmp.c_str());
        return false;
    }
    return true;
}

struct bridge_message {
    std::string kind;
    std::string payload;
};

// Parses document.title bridge frames of the form "SLADAR_BRIDGE:<kind>:<seq>:<payload>".
inline std::optional<bridge_message> parse_bridge_title(std::string_view title) {
    constexpr std::string_view prefix = "SLADAR_BRIDGE:";
    if (!title.starts_with(prefix)) {
        return std::nullopt;
    }
    std::string_view rest = title.substr(prefix.size());
    const std::size_t first_colon = rest.find(':');
    if (first_colon == std::string_view::npos || first_colon == 0) {
        return std::nullopt;
    }
    const std::string_view kind = rest.substr(0, first_colon);
    rest.remove_prefix(first_colon + 1);

    const std::size_t second_colon = rest.find(':');
    if (second_colon == std::string_view::npos) {
        return std::nullopt;
    }
    const std::string_view payload = rest.substr(second_colon + 1);
    return bridge_message{std::string{kind}, std::string{payload}};
}

// Safely quotes arbitrary JSON text as a JS string literal passed to JSON.parse(...)
// so untrusted game player names or Unicode characters can never break JS parsing.
inline std::string build_js_json_call(std::string_view fn_name, std::string_view json_payload) {
    std::string js;
    js.reserve(fn_name.size() + json_payload.size() + 64);
    js += "if (typeof window.";
    js += fn_name;
    js += " === 'function') { try { window.";
    js += fn_name;
    js += "(JSON.parse(\"";
    for (unsigned char ch : json_payload) {
        switch (ch) {
            case '\\':
                js += "\\\\";
                break;
            case '"':
                js += "\\\"";
                break;
            case '\n':
                js += "\\n";
                break;
            case '\r':
                js += "\\r";
                break;
            case '\t':
                js += "\\t";
                break;
            case '<':
                js += "\\u003c";
                break;
            case '>':
                js += "\\u003e";
                break;
            default:
                if (ch < 0x20U) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned int>(ch));
                    js += buf;
                } else {
                    js.push_back(static_cast<char>(ch));
                }
                break;
        }
    }
    js += "\")); } catch (_) {} }";
    return js;
}

}  // namespace sladar::overlay
