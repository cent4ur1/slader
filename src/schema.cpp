#include "schema.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <exception>
#include <limits>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace sladar {
namespace {

constexpr std::size_t descriptor_size = 64;
constexpr std::size_t field_stride = 32;

struct copied_region {
    std::uintptr_t start{};
    std::vector<std::uint8_t> bytes;
    bool writable{};
    bool executable{};

    [[nodiscard]] bool contains(std::uintptr_t address, std::size_t size) const noexcept {
        if (address < start) {
            return false;
        }
        const auto offset = address - start;
        return offset <= bytes.size() && size <= bytes.size() - offset;
    }
};

struct module_image {
    std::vector<copied_region> regions;

    [[nodiscard]] bool read(std::uintptr_t address, void* output, std::size_t size) const noexcept {
        for (const auto& region : regions) {
            if (!region.contains(address, size)) {
                continue;
            }
            std::memcpy(output, region.bytes.data() + (address - region.start), size);
            return true;
        }
        return false;
    }

    template <typename T>
    [[nodiscard]] bool read(std::uintptr_t address, T& output) const noexcept {
        return read(address, &output, sizeof(output));
    }

    [[nodiscard]] bool writable(std::uintptr_t address, std::size_t size) const noexcept {
        for (const auto& region : regions) {
            if (region.writable && !region.executable && region.contains(address, size)) {
                return true;
            }
        }
        return false;
    }

    [[nodiscard]] bool data(std::uintptr_t address, std::size_t size) const noexcept {
        for (const auto& region : regions) {
            if (!region.executable && region.contains(address, size)) {
                return true;
            }
        }
        return false;
    }

    [[nodiscard]] bool named(std::uintptr_t address, std::string_view expected) const noexcept {
        if (expected.size() >= 128) {
            return false;
        }
        std::array<char, 128> text{};
        return read(address, text.data(), expected.size() + 1) &&
               std::memcmp(text.data(), expected.data(), expected.size()) == 0 && text[expected.size()] == '\0';
    }
};

struct pattern_byte {
    std::uint8_t value{};
    bool wildcard{};
};

std::uintptr_t unique_pattern(const module_image& image, std::span<const pattern_byte> pattern) noexcept {
    if (pattern.empty()) {
        return 0;
    }
    std::size_t anchor = 0;
    while (anchor < pattern.size() && pattern[anchor].wildcard) {
        ++anchor;
    }
    if (anchor == pattern.size()) {
        return 0;
    }

    std::uintptr_t match{};
    std::size_t matches = 0;
    for (const auto& region : image.regions) {
        if (!region.executable || region.bytes.size() < pattern.size()) {
            continue;
        }
        const auto last = region.bytes.size() - pattern.size();
        std::size_t offset = 0;
        while (offset <= last) {
            const auto* hit = static_cast<const std::uint8_t*>(
                std::memchr(region.bytes.data() + offset + anchor, pattern[anchor].value, last - offset + 1));
            if (hit == nullptr) {
                break;
            }
            offset = static_cast<std::size_t>(hit - region.bytes.data()) - anchor;
            bool equal = true;
            for (std::size_t index = 0; index < pattern.size(); ++index) {
                if (!pattern[index].wildcard && region.bytes[offset + index] != pattern[index].value) {
                    equal = false;
                    break;
                }
            }
            if (equal) {
                match = region.start + offset;
                ++matches;
                if (matches > 1) {
                    return 0;
                }
            }
            ++offset;
        }
    }
    return matches == 1 ? match : 0;
}

bool relative_target(const module_image& image, std::uintptr_t instruction, std::size_t operand, std::size_t relative,
                     std::uintptr_t& target) noexcept {
    if (instruction > std::numeric_limits<std::uintptr_t>::max() - operand - sizeof(std::int32_t)) {
        return false;
    }
    const auto operand_address = instruction + operand;
    std::int32_t displacement{};
    if (!image.read(operand_address, displacement)) {
        return false;
    }
    const auto next = operand_address + relative;
    if (displacement >= 0) {
        const auto distance = static_cast<std::uintptr_t>(displacement);
        if (distance > std::numeric_limits<std::uintptr_t>::max() - next) {
            return false;
        }
        target = next + distance;
        return true;
    }
    const auto distance = static_cast<std::uintptr_t>(-static_cast<std::int64_t>(displacement));
    if (distance > next) {
        return false;
    }
    target = next - distance;
    return true;
}

struct schema_class {
    std::uint32_t size{};
    std::uint16_t fields{};
    std::uintptr_t fields_address{};
};

struct class_limits {
    std::uint32_t minimum{8};
    std::uint32_t maximum{0x100000};
    bool require_fields{true};
};

bool find_class(const module_image& image, std::string_view name, schema_class& output, class_limits limits = {},
                bool* ambiguous = nullptr) noexcept {
    bool found = false;
    schema_class candidate;
    for (const auto& region : image.regions) {
        if (region.executable || region.bytes.size() < descriptor_size) {
            continue;
        }
        const auto alignment = static_cast<std::size_t>((8 - region.start % 8) % 8);
        for (std::size_t offset = alignment; offset + descriptor_size <= region.bytes.size(); offset += 8) {
            const auto* data = region.bytes.data() + offset;
            std::uintptr_t name_address{};
            std::uintptr_t fields{};
            std::uint32_t size{};
            std::uint16_t count{};
            std::memcpy(&name_address, data, sizeof(name_address));
            std::memcpy(&size, data + 24, sizeof(size));
            std::memcpy(&count, data + 28, sizeof(count));
            std::memcpy(&fields, data + 40, sizeof(fields));
            if (!image.named(name_address, name) || size < limits.minimum || size > limits.maximum || count > 256 ||
                (limits.require_fields && count == 0)) {
                continue;
            }
            if (count != 0 && (fields == 0 || !image.data(fields, std::size_t{count} * field_stride))) {
                continue;
            }
            if (found) {
                if (ambiguous)
                    *ambiguous = true;
                return false;
            }
            candidate = {size, count, fields};
            found = true;
        }
    }
    if (!found) {
        return false;
    }
    output = candidate;
    return true;
}

enum class field_result { missing, invalid, found };

field_result find_field(const module_image& image, const schema_class& descriptor, std::string_view field_name,
                        std::ptrdiff_t& output, bool allow_zero = false) noexcept {
    bool found = false;
    std::uint32_t value{};
    for (std::uint16_t index = 0; index < descriptor.fields; ++index) {
        const auto address = descriptor.fields_address + std::size_t{index} * field_stride;
        std::uintptr_t name_address{};
        std::uint32_t offset{};
        if (!image.read(address, name_address) || !image.read(address + 16, offset)) {
            return field_result::invalid;
        }
        if (!image.named(name_address, field_name)) {
            continue;
        }
        if (found || (offset == 0 && !allow_zero) || offset >= descriptor.size) {
            return field_result::invalid;
        }
        value = offset;
        found = true;
    }
    if (!found) {
        return field_result::missing;
    }
    output = static_cast<std::ptrdiff_t>(value);
    return field_result::found;
}

bool find_adjacent_field(const module_image& image, std::string_view name, std::string_view next,
                         std::ptrdiff_t& output, bool allow_zero = false) noexcept {
    bool found = false;
    std::uint32_t value{};
    for (const auto& region : image.regions) {
        if (region.executable || region.bytes.size() < descriptor_size) {
            continue;
        }
        const auto alignment = static_cast<std::size_t>((8 - region.start % 8) % 8);
        for (std::size_t offset = alignment; offset + descriptor_size <= region.bytes.size(); offset += 8) {
            const auto* data = region.bytes.data() + offset;
            std::uintptr_t name_address{};
            std::uintptr_t next_address{};
            std::uint32_t field_offset{};
            std::uint32_t count{};
            std::uint32_t next_offset{};
            std::uint32_t next_count{};
            std::memcpy(&name_address, data, sizeof(name_address));
            if (!image.named(name_address, name)) {
                continue;
            }
            std::memcpy(&next_address, data + field_stride, sizeof(next_address));
            std::memcpy(&field_offset, data + 16, sizeof(field_offset));
            std::memcpy(&count, data + 20, sizeof(count));
            std::memcpy(&next_offset, data + field_stride + 16, sizeof(next_offset));
            std::memcpy(&next_count, data + field_stride + 20, sizeof(next_count));
            if (!image.named(next_address, next) || (field_offset == 0 && !allow_zero) || field_offset > 0x100000 ||
                count > 64 || next_offset <= field_offset || next_offset > 0x100000 || next_count > 64) {
                continue;
            }
            if (found) {
                return false;
            }
            value = field_offset;
            found = true;
        }
    }
    if (!found) {
        return false;
    }
    output = static_cast<std::ptrdiff_t>(value);
    return true;
}

bool copy_client(const process_memory& memory, const std::string& client_path, module_image& output,
                 std::string& error) {
    const auto regions = memory.module_regions(client_path);
    for (const auto& region : regions) {
        if (!region.readable || region.end <= region.start) {
            continue;
        }
        const auto span = region.end - region.start;
        if (span > 512U * 1024U * 1024U) {
            error = "libclient.so mapping is too large to inspect safely";
            return false;
        }
        auto bytes = memory.bytes(region.start, static_cast<std::size_t>(span));
        if (bytes.empty()) {
            error = "Could not copy readable libclient.so mapping at " + std::to_string(region.start);
            return false;
        }
        output.regions.push_back({region.start, std::move(bytes), region.writable, region.executable});
    }
    if (output.regions.empty()) {
        error = "No readable libclient.so mappings were found for " + client_path;
        return false;
    }
    return true;
}

bool required_class(const module_image& image, std::string_view name, schema_class& output, std::string& error) {
    if (!find_class(image, name, output)) {
        error = "Missing, duplicate, or invalid required schema class '" + std::string{name} + "'";
        return false;
    }
    return true;
}

bool field_fits(const schema_class& owner, std::ptrdiff_t offset, std::size_t width, std::size_t alignment = 1) {
    return offset >= 0 && static_cast<std::size_t>(offset) % alignment == 0 && width <= owner.size &&
           static_cast<std::size_t>(offset) <= owner.size - width;
}

template <typename T>
void optional_field(const module_image& image, const schema_class& owner, std::string_view name,
                    std::ptrdiff_t& output) {
    if (find_field(image, owner, name, output) == field_result::found &&
        !field_fits(owner, output, sizeof(T), alignof(T))) {
        output = -1;
    }
}

template <typename T>
bool required_field(const module_image& image, const schema_class& descriptor, std::string_view class_name,
                    std::string_view field_name, std::ptrdiff_t& output, std::string& error) {
    if (find_field(image, descriptor, field_name, output) != field_result::found ||
        !field_fits(descriptor, output, sizeof(T), alignof(T))) {
        error = "Missing, duplicate, zero, or out-of-range required schema field '" + std::string{class_name} +
                "::" + std::string{field_name} + "'";
        return false;
    }
    return true;
}

}  // namespace

schema_resolver::schema_resolver(std::shared_ptr<const process_memory> memory, std::string client_path)
    : memory_{std::move(memory)}, client_path_{std::move(client_path)} {
}

bool schema_resolver::resolve(radar_bindings& output, std::string& error) const {
    output = {};
    if (memory_ == nullptr) {
        error = "Schema resolution requires an attached process";
        return false;
    }

    try {
        module_image client;
        if (!copy_client(*memory_, client_path_, client, error)) {
            return false;
        }

        constexpr std::array entity_system_pattern{
            pattern_byte{0x4c, false}, pattern_byte{0x63, false}, pattern_byte{0, true}, pattern_byte{0, true},
            pattern_byte{0, true},     pattern_byte{0, true},     pattern_byte{0, true}, pattern_byte{0x48, false},
            pattern_byte{0x89, false}, pattern_byte{0x1d, false}, pattern_byte{0, true}, pattern_byte{0, true},
            pattern_byte{0, true},     pattern_byte{0, true},
        };
        constexpr std::array entity_list_pattern{
            pattern_byte{0x4c, false}, pattern_byte{0x8d, false}, pattern_byte{0x6f, false}, pattern_byte{0, true},
            pattern_byte{0x41, false}, pattern_byte{0x54, false}, pattern_byte{0x53, false}, pattern_byte{0x48, false},
            pattern_byte{0x89, false}, pattern_byte{0xfb, false}, pattern_byte{0x48, false}, pattern_byte{0x83, false},
            pattern_byte{0xec, false}, pattern_byte{0, true},     pattern_byte{0x48, false}, pattern_byte{0x89, false},
            pattern_byte{0x07, false}, pattern_byte{0x48, false},
        };
        constexpr std::array local_controller_pattern{
            pattern_byte{0x48, false}, pattern_byte{0x83, false}, pattern_byte{0x3d, false}, pattern_byte{0, true},
            pattern_byte{0, true},     pattern_byte{0, true},     pattern_byte{0, true},     pattern_byte{0, true},
            pattern_byte{0x0f, false}, pattern_byte{0x95, false}, pattern_byte{0xc0, false}, pattern_byte{0xc3, false},
        };

        radar_bindings resolved;
        if (!relative_target(client, unique_pattern(client, entity_system_pattern), 10, 4, resolved.entity_system)) {
            error = "Missing, ambiguous, or truncated entity-system signature";
            return false;
        }
        const auto list_instruction = unique_pattern(client, entity_list_pattern);
        std::int8_t list_offset{};
        if (list_instruction == 0 || !client.read(list_instruction + 3, list_offset)) {
            error = "Missing, ambiguous, or truncated entity-list signature";
            return false;
        }
        if (list_offset < 0) {
            error = "Entity-list displacement is negative";
            return false;
        }
        resolved.entity_list = list_offset;
        if (!relative_target(client, unique_pattern(client, local_controller_pattern), 3, 5,
                             resolved.local_controller)) {
            error = "Missing, ambiguous, or truncated local-controller signature";
            return false;
        }
        if (!client.writable(resolved.entity_system, sizeof(void*))) {
            error = "Entity-system target is outside readable, writable libclient.so memory (" +
                    std::to_string(resolved.entity_system) + ")";
            return false;
        }
        if (!client.writable(resolved.local_controller, sizeof(void*))) {
            error = "Local-controller target is outside readable, writable libclient.so memory (" +
                    std::to_string(resolved.local_controller) + ")";
            return false;
        }

        schema_class identity;
        if (!find_class(client, "CEntityIdentity", identity, {64, 0x10000, false})) {
            error = "Missing, duplicate, or invalid required schema class 'CEntityIdentity'";
            return false;
        }
        resolved.identity_size = static_cast<std::ptrdiff_t>(identity.size);

        schema_class controller;
        schema_class base_entity;
        schema_class scene_node;
        schema_class base_pawn;
        schema_class weapon_services;
        if (!required_class(client, "CBasePlayerController", controller, error) ||
            !required_class(client, "C_BaseEntity", base_entity, error) ||
            !required_class(client, "CGameSceneNode", scene_node, error) ||
            !required_class(client, "C_BasePlayerPawn", base_pawn, error) ||
            !required_class(client, "CPlayer_WeaponServices", weapon_services, error)) {
            return false;
        }

        const auto pawn_field = find_field(client, controller, "m_hPlayerPawn", resolved.pawn_handle);
        if (pawn_field == field_result::invalid) {
            error = "Invalid or ambiguous controller pawn-handle schema field";
            return false;
        }
        if (pawn_field == field_result::missing) {
            constexpr std::array pawn_pattern{
                pattern_byte{0x84, false}, pattern_byte{0xc0, false}, pattern_byte{0x75, false}, pattern_byte{0, true},
                pattern_byte{0x8b, false}, pattern_byte{0x8f, false}, pattern_byte{0, true},     pattern_byte{0, true},
                pattern_byte{0, true},     pattern_byte{0, true},
            };
            const auto instruction = unique_pattern(client, pawn_pattern);
            std::int32_t offset{};
            if (instruction == 0 || !client.read(instruction + 6, offset) || offset <= 0) {
                error = "Missing, ambiguous, or invalid controller pawn-handle schema field and signature";
                return false;
            }
            resolved.pawn_handle = offset;
        }
        schema_class derived_controller;
        const bool has_derived_controller = find_class(client, "CCSPlayerController", derived_controller);
        if (!field_fits(controller, resolved.pawn_handle, sizeof(std::uint32_t), alignof(std::uint32_t))) {
            if (pawn_field != field_result::missing || !has_derived_controller ||
                !field_fits(derived_controller, resolved.pawn_handle, sizeof(std::uint32_t), alignof(std::uint32_t))) {
                error = "Controller pawn handle exceeds its owning class or is misaligned";
                return false;
            }
        }
        if (!required_field<char[128]>(client, controller, "CBasePlayerController", "m_iszPlayerName",
                                       resolved.player_name, error) ||
            !required_field<std::int32_t>(client, base_entity, "C_BaseEntity", "m_iHealth", resolved.health, error) ||
            !required_field<std::uint8_t>(client, base_entity, "C_BaseEntity", "m_lifeState", resolved.life_state,
                                          error) ||
            !required_field<std::uint8_t>(client, base_entity, "C_BaseEntity", "m_iTeamNum", resolved.team, error) ||
            !required_field<std::uintptr_t>(client, base_entity, "C_BaseEntity", "m_pGameSceneNode",
                                            resolved.scene_node, error) ||
            !required_field<vec3>(client, scene_node, "CGameSceneNode", "m_vecAbsOrigin", resolved.origin, error) ||
            !required_field<std::uintptr_t>(client, base_pawn, "C_BasePlayerPawn", "m_pWeaponServices",
                                            resolved.weapon_services, error) ||
            !required_field<std::uint32_t>(client, weapon_services, "CPlayer_WeaponServices", "m_hActiveWeapon",
                                           resolved.active_weapon, error)) {
            return false;
        }

        if (has_derived_controller) {
            optional_field<std::int32_t>(client, derived_controller, "m_iCompTeammateColor",
                                         resolved.competitive_color);
        }
        schema_class smoke_projectile;
        if (find_class(client, "C_SmokeGrenadeProjectile", smoke_projectile)) {
            optional_field<std::uint8_t>(client, smoke_projectile, "m_bDidSmokeEffect", resolved.smoke_active);
            optional_field<vec3>(client, smoke_projectile, "m_vSmokeDetonationPos", resolved.smoke_detonation_position);
        }
        schema_class molotov_projectile;
        if (find_class(client, "C_MolotovProjectile", molotov_projectile)) {
            optional_field<std::uint8_t>(client, molotov_projectile, "m_bIsIncGrenade", resolved.incendiary);
        }

        schema_class cs_pawn;
        if (find_class(client, "C_CSPlayerPawn", cs_pawn)) {
            optional_field<std::int32_t>(client, cs_pawn, "m_ArmorValue", resolved.armor);
            optional_field<vec3>(client, cs_pawn, "m_angEyeAngles", resolved.eye_angles);
            static_cast<void>(find_field(client, cs_pawn, "m_entitySpottedState", resolved.spotted_state));
        }
        if (resolved.spotted_state > 0) {
            schema_class spotted_state;
            bool ambiguous = false;
            const auto has_descriptor = find_class(client, "CEntitySpottedState", spotted_state, {}, &ambiguous);
            const auto result = has_descriptor ? find_field(client, spotted_state, "m_bSpotted", resolved.spotted, true)
                                               : field_result::missing;
            if (!ambiguous && result == field_result::missing) {
                find_adjacent_field(client, "m_bSpotted", "m_bSpottedByMask", resolved.spotted, true);
            }
            if (resolved.spotted < 0 || (has_descriptor && !field_fits(spotted_state, resolved.spotted, 1)) ||
                !field_fits(cs_pawn, resolved.spotted_state, static_cast<std::size_t>(resolved.spotted) + 1)) {
                resolved.spotted_state = -1;
                resolved.spotted = -1;
            }
        }

        const auto owner_field = find_field(client, base_entity, "m_hOwnerEntity", resolved.owner);
        if (owner_field == field_result::invalid ||
            (owner_field == field_result::missing &&
             !find_adjacent_field(client, "m_hOwnerEntity", "m_MoveCollide", resolved.owner)) ||
            !field_fits(base_entity, resolved.owner, sizeof(std::uint32_t), alignof(std::uint32_t))) {
            error =
                "Required field 'C_BaseEntity::m_hOwnerEntity' and unique "
                "'m_hOwnerEntity'/'m_MoveCollide' fallback are missing, ambiguous, or invalid";
            return false;
        }
        const auto designer_name_field = find_field(client, identity, "m_designerName", resolved.designer_name);
        if (designer_name_field == field_result::invalid ||
            (designer_name_field == field_result::missing &&
             !find_adjacent_field(client, "m_designerName", "m_flags", resolved.designer_name)) ||
            !field_fits(identity, resolved.designer_name, sizeof(void*), alignof(void*))) {
            error =
                "Required field 'CEntityIdentity::m_designerName' and unique "
                "'m_designerName'/'m_flags' fallback are missing, ambiguous, or invalid";
            return false;
        }

        const bool valid = resolved.entity_system % alignof(void*) == 0 &&
                           resolved.local_controller % alignof(void*) == 0 && resolved.entity_list >= 0 &&
                           resolved.entity_list % alignof(void*) == 0 && resolved.identity_size >= 64 &&
                           resolved.identity_size % alignof(void*) == 0;
        if (!valid) {
            error = "Resolved schema fields have invalid alignment or widths";
            return false;
        }

        output = resolved;
        error.clear();
        return true;
    } catch (const std::exception& exception) {
        error = std::string{"Schema resolution failed: "} + exception.what();
        return false;
    } catch (...) {
        error = "Schema resolution failed with an unknown error";
        return false;
    }
}

}  // namespace sladar
