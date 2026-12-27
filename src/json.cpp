#include "json.h"

#include <charconv>
#include <cmath>
#include <cstddef>
#include <limits>
#include <string>
#include <string_view>

namespace sladar {
namespace {

void append_quoted(std::string& output, std::string_view value) {
    static constexpr char hex[] = "0123456789abcdef";

    output.push_back('"');
    std::size_t index = 0;
    while (index < value.size()) {
        const auto byte = static_cast<unsigned char>(value[index]);
        if (byte < 0x80U) {
            switch (byte) {
                case '"':
                    output += "\\\"";
                    break;
                case '\\':
                    output += "\\\\";
                    break;
                case '\b':
                    output += "\\b";
                    break;
                case '\f':
                    output += "\\f";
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
                default:
                    if (byte < 0x20U) {
                        output += "\\u00";
                        output.push_back(hex[(byte >> 4U) & 0x0fU]);
                        output.push_back(hex[byte & 0x0fU]);
                    } else {
                        output.push_back(static_cast<char>(byte));
                    }
                    break;
            }
            ++index;
            continue;
        }

        std::size_t length = 0;
        if (byte >= 0xc2U && byte <= 0xdfU) {
            length = 2;
        } else if (byte >= 0xe0U && byte <= 0xefU) {
            length = 3;
        } else if (byte >= 0xf0U && byte <= 0xf4U) {
            length = 4;
        }

        bool valid = length != 0 && index + length <= value.size();
        if (valid) {
            for (std::size_t offset = 1; offset < length; ++offset) {
                const auto continuation = static_cast<unsigned char>(value[index + offset]);
                if ((continuation & 0xc0U) != 0x80U) {
                    valid = false;
                    break;
                }
            }
        }
        if (valid && length == 3) {
            const auto second = static_cast<unsigned char>(value[index + 1]);
            valid = !(byte == 0xe0U && second < 0xa0U) && !(byte == 0xedU && second >= 0xa0U);
        }
        if (valid && length == 4) {
            const auto second = static_cast<unsigned char>(value[index + 1]);
            valid = !(byte == 0xf0U && second < 0x90U) && !(byte == 0xf4U && second >= 0x90U);
        }

        if (!valid) {
            output += "\\ufffd";
            ++index;
            continue;
        }
        output.append(value.substr(index, length));
        index += length;
    }
    output.push_back('"');
}

void append_unsigned(std::string& output, std::uint64_t value) {
    char buffer[32];
    const auto result = std::to_chars(buffer, buffer + sizeof(buffer), value);
    output.append(buffer, result.ptr);
}

void append_float(std::string& output, float value) {
    if (!std::isfinite(value)) {
        output += "null";
        return;
    }

    char buffer[32];
    const auto result = std::to_chars(buffer, buffer + sizeof(buffer), value, std::chars_format::general,
                                      std::numeric_limits<float>::max_digits10);
    if (result.ec != std::errc{}) {
        output += "null";
        return;
    }
    output.append(buffer, result.ptr);
}

void append_position(std::string& output, const vec3& position) {
    output += "{\"x\":";
    append_float(output, position.x);
    output += ",\"y\":";
    append_float(output, position.y);
    output += ",\"z\":";
    append_float(output, position.z);
    output.push_back('}');
}

std::string_view item_kind_name(world_item_kind kind) {
    switch (kind) {
        case world_item_kind::grenade:
            return "grenade";
        case world_item_kind::bomb:
            return "bomb";
        case world_item_kind::equipment:
            return "equipment";
    }
    return "unknown";
}

std::string_view grenade_type_name(grenade_type type) {
    switch (type) {
        case grenade_type::none:
            return {};
        case grenade_type::smoke:
            return "smoke";
        case grenade_type::flashbang:
            return "flashbang";
        case grenade_type::he:
            return "he";
        case grenade_type::molotov:
            return "molotov";
        case grenade_type::incendiary:
            return "incendiary";
        case grenade_type::decoy:
            return "decoy";
        case grenade_type::fire:
            return "fire";
    }
    return {};
}

}  // namespace

std::string snapshot_json(const radar_snapshot& snapshot) {
    std::string output;
    output.reserve(512U + snapshot.players.size() * 384U + snapshot.items.size() * 192U);
    output += "{\"sequence\":";
    append_unsigned(output, snapshot.sequence);
    output += ",\"source\":";
    switch (snapshot.source) {
        case source_mode::waiting:
            output += "\"waiting\"";
            break;
        case source_mode::live:
            output += "\"live\"";
            break;
        case source_mode::demo:
            output += "\"demo\"";
            break;
    }
    output += snapshot.degraded ? ",\"degraded\":true" : ",\"degraded\":false";
    output += ",\"map\":";
    append_quoted(output, snapshot.map);
    output += ",\"localTeam\":";
    append_unsigned(output, snapshot.local_team);
    output += ",\"diagnostic\":";
    append_quoted(output, snapshot.diagnostic);
    output += ",\"players\":[";

    bool first = true;
    for (const auto& player : snapshot.players) {
        if (!first) {
            output.push_back(',');
        }
        first = false;
        output += "{\"id\":";
        append_unsigned(output, player.id);
        output += ",\"name\":";
        append_quoted(output, player.name);
        output += ",\"team\":";
        append_unsigned(output, player.team);
        output += ",\"competitiveColor\":";
        if (player.competitive_color) {
            append_unsigned(output, *player.competitive_color);
        } else {
            output += "null";
        }
        output += ",\"health\":";
        append_unsigned(output, player.health);
        output += ",\"armor\":";
        if (player.armor) {
            append_unsigned(output, *player.armor);
        } else {
            output += "null";
        }
        output += ",\"alive\":";
        output += player.alive ? "true" : "false";
        output += ",\"local\":";
        output += player.local ? "true" : "false";
        output += ",\"spotted\":";
        output += player.spotted ? (*player.spotted ? "true" : "false") : "null";
        output += ",\"weapon\":";
        append_quoted(output, player.weapon);
        output += ",\"position\":";
        append_position(output, player.position);
        output += ",\"yaw\":";
        append_float(output, player.yaw.value_or(std::numeric_limits<float>::quiet_NaN()));
        output += ",\"pitch\":";
        append_float(output, player.pitch.value_or(std::numeric_limits<float>::quiet_NaN()));
        output.push_back('}');
    }

    output += "],\"items\":[";
    first = true;
    for (const auto& item : snapshot.items) {
        if (!first) {
            output.push_back(',');
        }
        first = false;
        output += "{\"id\":";
        append_unsigned(output, item.id);
        output += ",\"kind\":";
        append_quoted(output, item_kind_name(item.kind));
        if (item.kind == world_item_kind::grenade) {
            output += ",\"grenadeType\":";
            const auto type = grenade_type_name(item.grenade);
            if (type.empty()) {
                output += "null";
            } else {
                append_quoted(output, type);
            }
            output += ",\"smokeActive\":";
            output += item.smoke_active ? (*item.smoke_active ? "true" : "false") : "null";
        }
        output += ",\"name\":";
        append_quoted(output, item.name);
        output += ",\"position\":";
        append_position(output, item.position);
        output.push_back('}');
    }
    output += "]}";
    return output;
}

std::string health_json(bool live, std::uint64_t sequence, const std::string& status, bool degraded,
                        std::uint64_t snapshot_age_ms) {
    std::string output;
    output.reserve(96U + status.size());
    output += "{\"live\":";
    output += live ? "true" : "false";
    output += ",\"sequence\":";
    append_unsigned(output, sequence);
    output += ",\"status\":";
    append_quoted(output, status);
    output += degraded ? ",\"degraded\":true" : ",\"degraded\":false";
    output += ",\"snapshotAgeMs\":";
    append_unsigned(output, snapshot_age_ms);
    output.push_back('}');
    return output;
}

std::string map_json(const map_calibration& map) {
    std::string output;
    output.reserve(160U + map.name.size() + map.image.size());
    output += "{\"name\":";
    append_quoted(output, map.name);
    output += ",\"image\":";
    append_quoted(output, map.image);
    output += ",\"positionX\":";
    append_float(output, map.position_x);
    output += ",\"positionY\":";
    append_float(output, map.position_y);
    output += ",\"scale\":";
    append_float(output, map.scale);
    output.push_back('}');
    return output;
}

}  // namespace sladar
