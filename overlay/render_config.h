#pragma once

#include "options.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace sladar::overlay {

struct rgba_color {
    std::uint8_t r{239};
    std::uint8_t g{115};
    std::uint8_t b{121};
    std::uint8_t a{255};

    bool operator==(const rgba_color&) const = default;
};

struct overlay_render_config {
    data_source_mode source_mode{data_source_mode::web};
    unsigned int poll_ms{default_poll_ms};

    bool show_radar{true};
    std::string radar_layout{"minimap"};
    std::string minimap_position{"top-left"};
    int minimap_size{280};
    bool boxes{true};
    bool enemies{true};
    bool weapons{false};
    bool transparent_background{true};
    int box_fov{90};
    int max_range{0};

    rgba_color box_color{239, 115, 121, 255};
    rgba_color name_color{231, 240, 242, 255};
    bool show_name{true};
    bool show_distance{true};
    bool show_weapon{false};
    bool show_healthbar{true};
    bool healthbar_copy_box{false};
    bool show_crosshair{true};
    double line_width{1.5};
};

namespace detail {

inline void skip_json_ws(std::string_view text, std::size_t& pos) noexcept {
    while (pos < text.size() && (text[pos] == ' ' || text[pos] == '\t' || text[pos] == '\n' || text[pos] == '\r')) {
        ++pos;
    }
}

inline bool skip_json_string(std::string_view text, std::size_t& pos) noexcept {
    if (pos >= text.size() || text[pos] != '"') {
        return false;
    }
    ++pos;
    while (pos < text.size()) {
        if (text[pos] == '\\') {
            pos += 2;
            continue;
        }
        if (text[pos] == '"') {
            ++pos;
            return true;
        }
        ++pos;
    }
    return false;
}

inline bool read_json_string(std::string_view text, std::size_t& pos, std::string& output) {
    skip_json_ws(text, pos);
    if (pos >= text.size() || text[pos] != '"') {
        return false;
    }
    ++pos;
    output.clear();
    while (pos < text.size()) {
        const char ch = text[pos++];
        if (ch == '"') {
            return true;
        }
        if (ch == '\\') {
            if (pos >= text.size()) {
                return false;
            }
            const char esc = text[pos++];
            switch (esc) {
                case '"':
                case '\\':
                case '/':
                    output.push_back(esc);
                    break;
                case 'n':
                    output.push_back('\n');
                    break;
                case 'r':
                    output.push_back('\r');
                    break;
                case 't':
                    output.push_back('\t');
                    break;
                default:
                    output.push_back(esc);
                    break;
            }
        } else {
            output.push_back(ch);
        }
    }
    return false;
}

inline bool skip_json_value(std::string_view text, std::size_t& pos, int depth = 0) noexcept {
    if (depth > 16) {
        return false;
    }
    skip_json_ws(text, pos);
    if (pos >= text.size()) {
        return false;
    }
    const char ch = text[pos];
    if (ch == '"') {
        return skip_json_string(text, pos);
    }
    if (ch == '{' || ch == '[') {
        const char close = ch == '{' ? '}' : ']';
        ++pos;
        skip_json_ws(text, pos);
        if (pos < text.size() && text[pos] == close) {
            ++pos;
            return true;
        }
        while (pos < text.size()) {
            if (ch == '{') {
                skip_json_ws(text, pos);
                if (!skip_json_string(text, pos)) {
                    return false;
                }
                skip_json_ws(text, pos);
                if (pos >= text.size() || text[pos] != ':') {
                    return false;
                }
                ++pos;
            }
            if (!skip_json_value(text, pos, depth + 1)) {
                return false;
            }
            skip_json_ws(text, pos);
            if (pos >= text.size()) {
                return false;
            }
            if (text[pos] == ',') {
                ++pos;
                continue;
            }
            if (text[pos] == close) {
                ++pos;
                return true;
            }
            return false;
        }
        return false;
    }
    const std::size_t start = pos;
    while (pos < text.size() && text[pos] != ',' && text[pos] != '}' && text[pos] != ']' && text[pos] != ' ' &&
           text[pos] != '\t' && text[pos] != '\n' && text[pos] != '\r') {
        ++pos;
    }
    return pos > start;
}

// Extracts the raw value slice of a direct child key inside a JSON object.
inline std::optional<std::string_view> find_object_member(std::string_view obj, std::string_view wanted_key) noexcept {
    std::size_t pos = 0;
    skip_json_ws(obj, pos);
    if (pos >= obj.size() || obj[pos] != '{') {
        return std::nullopt;
    }
    ++pos;
    std::string key;
    while (pos < obj.size()) {
        skip_json_ws(obj, pos);
        if (pos >= obj.size() || obj[pos] == '}') {
            return std::nullopt;
        }
        if (!read_json_string(obj, pos, key)) {
            return std::nullopt;
        }
        skip_json_ws(obj, pos);
        if (pos >= obj.size() || obj[pos] != ':') {
            return std::nullopt;
        }
        ++pos;
        skip_json_ws(obj, pos);
        const std::size_t val_start = pos;
        if (!skip_json_value(obj, pos)) {
            return std::nullopt;
        }
        const std::size_t val_end = pos;
        if (key == wanted_key) {
            return obj.substr(val_start, val_end - val_start);
        }
        skip_json_ws(obj, pos);
        if (pos >= obj.size()) {
            return std::nullopt;
        }
        if (obj[pos] == ',') {
            ++pos;
            continue;
        }
        if (obj[pos] == '}') {
            return std::nullopt;
        }
        return std::nullopt;
    }
    return std::nullopt;
}

inline std::optional<bool> parse_json_bool(std::string_view slice) noexcept {
    if (slice == "true") {
        return true;
    }
    if (slice == "false") {
        return false;
    }
    return std::nullopt;
}

inline std::optional<double> parse_json_number(std::string_view slice) noexcept {
    if (slice.empty() || slice.size() > 32) {
        return std::nullopt;
    }
    std::string copy{slice};
    char* end = nullptr;
    const double val = std::strtod(copy.c_str(), &end);
    if (end != copy.c_str() + copy.size() || !std::isfinite(val)) {
        return std::nullopt;
    }
    return val;
}

inline std::optional<std::string> parse_json_string_slice(std::string_view slice) {
    std::size_t pos = 0;
    std::string out;
    if (!read_json_string(slice, pos, out)) {
        return std::nullopt;
    }
    return out;
}

inline rgba_color parse_rgba_object(std::string_view obj, rgba_color fallback) noexcept {
    auto chan = [&](std::string_view key, std::uint8_t fb) -> std::uint8_t {
        if (const auto slice = find_object_member(obj, key)) {
            if (const auto num = parse_json_number(*slice)) {
                return static_cast<std::uint8_t>(std::clamp<long>(std::lround(*num), 0L, 255L));
            }
        }
        return fb;
    };
    return rgba_color{
        chan("r", fallback.r),
        chan("g", fallback.g),
        chan("b", fallback.b),
        chan("a", fallback.a),
    };
}

}  // namespace detail

// Parses the overlay-only config JSON needed by C++ (source mode, poll interval, and native Cairo box rendering).
inline overlay_render_config parse_overlay_render_config(std::string_view json) {
    overlay_render_config cfg;
    if (const auto source_obj = detail::find_object_member(json, "source")) {
        if (const auto mode_val = detail::find_object_member(*source_obj, "mode")) {
            if (const auto mode_str = detail::parse_json_string_slice(*mode_val)) {
                if (*mode_str == "memory") {
                    cfg.source_mode = data_source_mode::memory;
                } else if (*mode_str == "web") {
                    cfg.source_mode = data_source_mode::web;
                }
            }
        }
        if (const auto poll_val = detail::find_object_member(*source_obj, "pollMs")) {
            if (const auto num = detail::parse_json_number(*poll_val)) {
                const auto clamped = std::clamp<long>(std::lround(*num), static_cast<long>(min_poll_ms),
                                                      static_cast<long>(max_poll_ms));
                cfg.poll_ms = static_cast<unsigned int>(clamped);
            }
        }
    }

    if (const auto radar_obj = detail::find_object_member(json, "radar")) {
        if (const auto v = detail::find_object_member(*radar_obj, "showRadar")) {
            if (const auto b = detail::parse_json_bool(*v)) cfg.show_radar = *b;
        }
        if (const auto v = detail::find_object_member(*radar_obj, "layout")) {
            if (const auto s = detail::parse_json_string_slice(*v)) {
                if (*s == "minimap" || *s == "fullscreen") {
                    cfg.radar_layout = *s;
                }
            }
        }
        if (const auto v = detail::find_object_member(*radar_obj, "minimapPosition")) {
            if (const auto s = detail::parse_json_string_slice(*v)) {
                if (*s == "top-left" || *s == "top-right" || *s == "bottom-left" || *s == "bottom-right") {
                    cfg.minimap_position = *s;
                }
            }
        }
        if (const auto v = detail::find_object_member(*radar_obj, "minimapSize")) {
            if (const auto n = detail::parse_json_number(*v)) {
                cfg.minimap_size = static_cast<int>(std::clamp<long>(std::lround(*n), 160L, 560L));
            }
        }
        if (const auto v = detail::find_object_member(*radar_obj, "boxes")) {
            if (const auto b = detail::parse_json_bool(*v)) cfg.boxes = *b;
        }
        if (const auto v = detail::find_object_member(*radar_obj, "enemies")) {
            if (const auto b = detail::parse_json_bool(*v)) cfg.enemies = *b;
        }
        if (const auto v = detail::find_object_member(*radar_obj, "weapons")) {
            if (const auto b = detail::parse_json_bool(*v)) cfg.weapons = *b;
        }
        if (const auto v = detail::find_object_member(*radar_obj, "transparentBackground")) {
            if (const auto b = detail::parse_json_bool(*v)) cfg.transparent_background = *b;
        }
        if (const auto v = detail::find_object_member(*radar_obj, "boxFov")) {
            if (const auto n = detail::parse_json_number(*v)) {
                cfg.box_fov = static_cast<int>(std::clamp<long>(std::lround(*n), 60L, 120L));
            }
        }
        if (const auto v = detail::find_object_member(*radar_obj, "maxRange")) {
            if (const auto n = detail::parse_json_number(*v)) {
                cfg.max_range = static_cast<int>(std::clamp<long>(std::lround(*n), 0L, 500L));
            }
        }
    }

    if (const auto box_obj = detail::find_object_member(json, "box")) {
        if (const auto v = detail::find_object_member(*box_obj, "color")) {
            cfg.box_color = detail::parse_rgba_object(*v, cfg.box_color);
        }
        if (const auto v = detail::find_object_member(*box_obj, "nameColor")) {
            cfg.name_color = detail::parse_rgba_object(*v, cfg.name_color);
        }
        if (const auto v = detail::find_object_member(*box_obj, "showName")) {
            if (const auto b = detail::parse_json_bool(*v)) cfg.show_name = *b;
        }
        if (const auto v = detail::find_object_member(*box_obj, "showDistance")) {
            if (const auto b = detail::parse_json_bool(*v)) cfg.show_distance = *b;
        }
        if (const auto v = detail::find_object_member(*box_obj, "showWeapon")) {
            if (const auto b = detail::parse_json_bool(*v)) cfg.show_weapon = *b;
        }
        if (const auto v = detail::find_object_member(*box_obj, "showHealthbar")) {
            if (const auto b = detail::parse_json_bool(*v)) cfg.show_healthbar = *b;
        }
        if (const auto v = detail::find_object_member(*box_obj, "healthbarCopyBox")) {
            if (const auto b = detail::parse_json_bool(*v)) cfg.healthbar_copy_box = *b;
        }
        if (const auto v = detail::find_object_member(*box_obj, "showCrosshair")) {
            if (const auto b = detail::parse_json_bool(*v)) cfg.show_crosshair = *b;
        }
        if (const auto v = detail::find_object_member(*box_obj, "lineWidth")) {
            if (const auto n = detail::parse_json_number(*v)) {
                cfg.line_width = std::clamp(*n, 1.0, 4.0);
            }
        }
    }
    return cfg;
}

// Parses {"type":"select-player","id":5} or {"type":"select-player","id":null}.
// Returns true if the action was a select-player command (updating selected_id).
inline bool parse_select_player_action(std::string_view json, std::optional<std::uint32_t>& selected_id) {
    const auto type_slice = detail::find_object_member(json, "type");
    if (!type_slice) {
        return false;
    }
    const auto type_str = detail::parse_json_string_slice(*type_slice);
    if (!type_str || *type_str != "select-player") {
        return false;
    }
    const auto id_slice = detail::find_object_member(json, "id");
    if (!id_slice || *id_slice == "null") {
        selected_id.reset();
        return true;
    }
    if (const auto num = detail::parse_json_number(*id_slice)) {
        if (*num >= 0.0 && *num <= 65535.0) {
            selected_id = static_cast<std::uint32_t>(std::lround(*num));
            return true;
        }
    }
    selected_id.reset();
    return true;
}

// Applies optional CLI --source / --poll-ms overrides to the initial config JSON string
// so both C++ and the ImGui menu start in agreement.
inline std::string apply_cli_source_overrides(std::string_view json, std::optional<data_source_mode> mode_override,
                                              std::optional<unsigned int> poll_override) {
    if (!mode_override && !poll_override) {
        return std::string{json};
    }
    const overlay_render_config current = parse_overlay_render_config(json);
    const data_source_mode effective_mode = mode_override.value_or(current.source_mode);
    const unsigned int effective_poll =
        std::clamp(poll_override.value_or(current.poll_ms), min_poll_ms, max_poll_ms);
    const std::string replacement =
        std::string{"{\"mode\":\""} + (effective_mode == data_source_mode::memory ? "memory" : "web") +
        "\",\"pollMs\":" + std::to_string(effective_poll) + "}";

    if (const auto existing = detail::find_object_member(json, "source")) {
        const std::size_t offset = static_cast<std::size_t>(existing->data() - json.data());
        std::string out;
        out.reserve(json.size() + replacement.size());
        out.append(json.substr(0, offset));
        out.append(replacement);
        out.append(json.substr(offset + existing->size()));
        return out;
    }

    // Insert "source":{...} right after opening '{'.
    std::size_t open = json.find('{');
    if (open == std::string_view::npos) {
        return std::string{json};
    }
    std::size_t next = open + 1;
    detail::skip_json_ws(json, next);
    const bool empty_object = next < json.size() && json[next] == '}';
    std::string out;
    out.reserve(json.size() + replacement.size() + 16);
    out.append(json.substr(0, open + 1));
    out.append("\"source\":");
    out.append(replacement);
    if (!empty_object) {
        out.push_back(',');
    }
    out.append(json.substr(open + 1));
    return out;
}

}  // namespace sladar::overlay
