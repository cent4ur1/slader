#include "schema.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <exception>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sladar {
namespace {

constexpr std::size_t identities_per_chunk = 512;
constexpr std::size_t chunk_count = 64;
constexpr std::size_t identity_limit = identities_per_chunk * chunk_count;
constexpr std::size_t player_slots = 64;
constexpr std::size_t identity_handle_offset = 2 * sizeof(void*);
constexpr std::uint32_t invalid_handle = 0xffffffffU;
constexpr std::uint32_t handle_mask = 0x7fffU;
constexpr std::int32_t competitive_color_count = 5;
constexpr float position_limit = 1000000.0F;
constexpr float angle_limit = 360.0F;

bool add_offset(std::uintptr_t base, std::ptrdiff_t offset, std::uintptr_t& output) noexcept {
    if (offset >= 0) {
        const auto amount = static_cast<std::uintptr_t>(offset);
        if (amount > std::numeric_limits<std::uintptr_t>::max() - base) {
            return false;
        }
        output = base + amount;
        return true;
    }
    const auto amount = static_cast<std::uintptr_t>(-(offset + 1)) + 1;
    if (amount > base) {
        return false;
    }
    output = base - amount;
    return true;
}

bool add_size(std::uintptr_t base, std::size_t amount, std::uintptr_t& output) noexcept {
    if (amount > std::numeric_limits<std::uintptr_t>::max() - base) {
        return false;
    }
    output = base + amount;
    return true;
}

std::uintptr_t field_address(std::uintptr_t base, std::ptrdiff_t offset) noexcept {
    std::uintptr_t result{};
    return add_offset(base, offset, result) ? result : 0;
}

std::uintptr_t identity_address(const process_memory& memory, const radar_bindings& bindings,
                                std::size_t index) noexcept {
    if (index >= identity_limit || bindings.identity_size <= 0) {
        return 0;
    }
    const auto entity_system = memory.value<std::uintptr_t>(bindings.entity_system);
    if (entity_system == 0) {
        return 0;
    }
    const auto list = field_address(entity_system, bindings.entity_list);
    std::uintptr_t chunk_slot{};
    if (list == 0 || !add_size(list, (index / identities_per_chunk) * sizeof(void*), chunk_slot)) {
        return 0;
    }
    const auto chunk = memory.value<std::uintptr_t>(chunk_slot);
    if (chunk == 0) {
        return 0;
    }
    const auto delta = (index % identities_per_chunk) * static_cast<std::size_t>(bindings.identity_size);
    std::uintptr_t identity{};
    return add_size(chunk, delta, identity) ? identity : 0;
}

struct entity_record {
    std::uintptr_t identity{};
    std::uintptr_t entity{};
    std::uint32_t handle{invalid_handle};
};

entity_record read_entity(const process_memory& memory, const radar_bindings& bindings, std::size_t index) noexcept {
    entity_record record;
    record.identity = identity_address(memory, bindings, index);
    if (record.identity == 0) {
        return {};
    }
    const auto handle_address = record.identity + identity_handle_offset;
    record.handle = memory.value<std::uint32_t>(handle_address);
    record.entity = memory.value<std::uintptr_t>(record.identity);
    if (record.entity == 0 || record.handle == invalid_handle || (record.handle & handle_mask) != index) {
        return {};
    }
    return record;
}

bool unchanged(const process_memory& memory, const entity_record& record) noexcept {
    return memory.value<std::uintptr_t>(record.identity) == record.entity &&
           memory.value<std::uint32_t>(record.identity + identity_handle_offset) == record.handle;
}

bool valid_position(const vec3& position) noexcept {
    return std::isfinite(position.x) && std::isfinite(position.y) && std::isfinite(position.z) &&
           std::abs(position.x) <= position_limit && std::abs(position.y) <= position_limit &&
           std::abs(position.z) <= position_limit;
}

using label_entry = std::pair<std::string_view, std::string_view>;
constexpr std::array weapon_labels{
    label_entry{"weapon_ak47", "AK-47"},
    label_entry{"weapon_aug", "AUG"},
    label_entry{"weapon_awp", "AWP"},
    label_entry{"weapon_bizon", "PP-Bizon"},
    label_entry{"weapon_cz75a", "CZ75-Auto"},
    label_entry{"weapon_deagle", "Desert Eagle"},
    label_entry{"weapon_elite", "Dual Berettas"},
    label_entry{"weapon_famas", "FAMAS"},
    label_entry{"weapon_fiveseven", "Five-SeveN"},
    label_entry{"weapon_g3sg1", "G3SG1"},
    label_entry{"weapon_galilar", "Galil AR"},
    label_entry{"weapon_glock", "Glock-18"},
    label_entry{"weapon_hkp2000", "P2000"},
    label_entry{"weapon_m249", "M249"},
    label_entry{"weapon_m4a1", "M4A4"},
    label_entry{"weapon_m4a1_silencer", "M4A1-S"},
    label_entry{"weapon_mac10", "MAC-10"},
    label_entry{"weapon_mag7", "MAG-7"},
    label_entry{"weapon_mp5sd", "MP5-SD"},
    label_entry{"weapon_mp7", "MP7"},
    label_entry{"weapon_mp9", "MP9"},
    label_entry{"weapon_negev", "Negev"},
    label_entry{"weapon_nova", "Nova"},
    label_entry{"weapon_p250", "P250"},
    label_entry{"weapon_p90", "P90"},
    label_entry{"weapon_revolver", "R8 Revolver"},
    label_entry{"weapon_sawedoff", "Sawed-Off"},
    label_entry{"weapon_scar20", "SCAR-20"},
    label_entry{"weapon_sg556", "SG 553"},
    label_entry{"weapon_ssg08", "SSG 08"},
    label_entry{"weapon_taser", "Zeus x27"},
    label_entry{"weapon_tec9", "Tec-9"},
    label_entry{"weapon_ump45", "UMP-45"},
    label_entry{"weapon_usp_silencer", "USP-S"},
    label_entry{"weapon_xm1014", "XM1014"},
    label_entry{"weapon_flashbang", "Flashbang"},
    label_entry{"weapon_hegrenade", "HE Grenade"},
    label_entry{"weapon_smokegrenade", "Smoke Grenade"},
    label_entry{"weapon_molotov", "Molotov"},
    label_entry{"weapon_incgrenade", "Incendiary Grenade"},
    label_entry{"weapon_decoy", "Decoy"},
    label_entry{"weapon_knife", "Knife"},
    label_entry{"weapon_knife_t", "Knife"},
    label_entry{"weapon_shield", "Shield"},
    label_entry{"weapon_c4", "C4"},
};

std::string_view weapon_label(std::string_view designer) noexcept {
    for (const auto& [name, label] : weapon_labels) {
        if (name == designer) {
            return label;
        }
    }
    return {};
}

std::string active_weapon(const process_memory& memory, const radar_bindings& bindings, std::uintptr_t pawn) {
    const auto services = memory.value<std::uintptr_t>(field_address(pawn, bindings.weapon_services));
    if (services == 0) {
        return {};
    }
    const auto active_address = field_address(services, bindings.active_weapon);
    const auto handle = memory.value<std::uint32_t>(active_address, invalid_handle);
    if (handle == invalid_handle) {
        return {};
    }
    const auto weapon = read_entity(memory, bindings, handle & handle_mask);
    if (weapon.entity == 0 || weapon.handle != handle) {
        return {};
    }
    const auto designer = memory.value<std::uintptr_t>(field_address(weapon.identity, bindings.designer_name));
    if (designer == 0) {
        return {};
    }
    const auto name = memory.string(designer, 48);
    if (!unchanged(memory, weapon) || memory.value<std::uint32_t>(active_address, invalid_handle) != handle ||
        memory.value<std::uintptr_t>(field_address(pawn, bindings.weapon_services)) != services) {
        return {};
    }
    return std::string{weapon_label(name)};
}

struct projectile_description {
    std::string_view designer;
    grenade_type type;
    std::string_view label;
};

constexpr std::string_view incendiary_label = "Incendiary Grenade";
constexpr std::string_view weapon_prefix = "weapon_";

bool describe_item(std::string_view designer, world_item_snapshot& item, std::string_view& label) noexcept {
    constexpr std::array grenades{
        projectile_description{"flashbang_projectile", grenade_type::flashbang, "Flashbang"},
        projectile_description{"hegrenade_projectile", grenade_type::he, "HE Grenade"},
        projectile_description{"smokegrenade_projectile", grenade_type::smoke, "Smoke Grenade"},
        projectile_description{"molotov_projectile", grenade_type::molotov, "Molotov"},
        projectile_description{"incendiarygrenade_projectile", grenade_type::incendiary, incendiary_label},
        projectile_description{"decoy_projectile", grenade_type::decoy, "Decoy"},
        projectile_description{"inferno", grenade_type::fire, "Fire"},
    };
    for (const auto& [name, type, display] : grenades) {
        if (name == designer) {
            item.kind = world_item_kind::grenade;
            item.grenade = type;
            label = display;
            return true;
        }
    }
    if (designer == "weapon_c4" || designer == "planted_c4") {
        item.kind = world_item_kind::bomb;
        label = designer == "planted_c4" ? "Planted C4" : "C4";
        return true;
    }
    constexpr std::array equipment{
        label_entry{"item_defuser", "Defuse Kit"},
        label_entry{"item_cutters", "Defuse Kit"},
        label_entry{"item_kevlar", "Kevlar"},
        label_entry{"item_assaultsuit", "Kevlar + Helmet"},
        label_entry{"item_heavyassaultsuit", "Heavy Assault Suit"},
    };
    for (const auto& [name, display] : equipment) {
        if (name == designer) {
            item.kind = world_item_kind::equipment;
            label = display;
            return true;
        }
    }
    if (designer.starts_with(weapon_prefix) && designer.size() > weapon_prefix.size()) {
        item.kind = world_item_kind::equipment;
        label = weapon_label(designer);
        return true;
    }
    return false;
}

bool unowned(const process_memory& memory, std::uintptr_t owner_address) noexcept {
    std::uint32_t owner{};
    return memory.read(owner_address, owner) && owner == invalid_handle;
}

bool read_grenade_state(const process_memory& memory, const radar_bindings& bindings, const entity_record& record,
                        world_item_snapshot& item) noexcept {
    if (item.grenade == grenade_type::smoke && bindings.smoke_active > 0) {
        std::uint8_t active{};
        if (memory.read(field_address(record.entity, bindings.smoke_active), active) && active <= 1) {
            item.smoke_active = active != 0;
        }
        if (item.smoke_active == true && bindings.smoke_detonation_position > 0) {
            vec3 detonation{};
            if (memory.read(field_address(record.entity, bindings.smoke_detonation_position), detonation) &&
                valid_position(detonation)) {
                item.position = detonation;
                return true;
            }
        }
    }
    if (item.grenade == grenade_type::molotov && bindings.incendiary > 0 &&
        memory.value<std::uint8_t>(field_address(record.entity, bindings.incendiary)) == 1) {
        item.grenade = grenade_type::incendiary;
    }
    return false;
}

bool valid_bindings(const radar_bindings& bindings) noexcept {
    if (bindings.entity_system == 0 || bindings.local_controller == 0 || bindings.entity_list < 0 ||
        bindings.entity_list > 0x100000 || bindings.identity_size < 64 || bindings.identity_size > 0x10000) {
        return false;
    }
    constexpr std::size_t required_count = 11;
    const std::array<std::ptrdiff_t, required_count> required{
        bindings.pawn_handle,   bindings.player_name, bindings.health,        bindings.life_state,
        bindings.team,          bindings.scene_node,  bindings.origin,        bindings.weapon_services,
        bindings.active_weapon, bindings.owner,       bindings.designer_name,
    };
    for (const auto offset : required) {
        if (offset <= 0 || offset > 0x100000) {
            return false;
        }
    }
    const std::array optional{bindings.armor,         bindings.eye_angles,
                              bindings.spotted_state, bindings.competitive_color,
                              bindings.smoke_active,  bindings.smoke_detonation_position,
                              bindings.incendiary};
    for (const auto offset : optional) {
        if (offset == 0 || offset < -1 || offset > 0x100000) {
            return false;
        }
    }
    if (bindings.spotted < -1 || bindings.spotted > 0x100000) {
        return false;
    }
    return bindings.designer_name <= bindings.identity_size - static_cast<std::ptrdiff_t>(sizeof(void*));
}

}  // namespace

live_source::live_source(std::shared_ptr<process_memory> memory, radar_bindings bindings, std::uint32_t pid)
    : memory_{std::move(memory)}, bindings_{bindings}, pid_{pid} {
}

radar_snapshot live_source::capture(std::uint64_t sequence) {
    radar_snapshot snapshot;
    snapshot.sequence = sequence;
    if (memory_ == nullptr || pid_ == 0 || !valid_bindings(bindings_)) {
        snapshot.diagnostic = "Live capture has invalid process or schema bindings";
        return snapshot;
    }

    try {
        std::uintptr_t entity_system{};
        if (!memory_->read(bindings_.entity_system, entity_system) || entity_system == 0) {
            snapshot.diagnostic = "Could not read an initialized entity system";
            return snapshot;
        }
        std::uintptr_t local_controller{};
        if (!memory_->read(bindings_.local_controller, local_controller)) {
            snapshot.diagnostic = "Could not read the local controller";
            return snapshot;
        }
        snapshot.source = source_mode::live;

        snapshot.players.reserve(player_slots);
        snapshot.items.reserve(32);
        for (std::size_t slot = 1; slot <= player_slots; ++slot) {
            const auto controller_record = read_entity(*memory_, bindings_, slot);
            const auto controller = controller_record.entity;
            if (controller == 0) {
                continue;
            }
            std::uint32_t pawn_handle{};
            if (!memory_->read(field_address(controller, bindings_.pawn_handle), pawn_handle) ||
                pawn_handle == invalid_handle) {
                continue;
            }
            const auto pawn_record = read_entity(*memory_, bindings_, pawn_handle & handle_mask);
            const auto pawn = pawn_record.entity;
            if (pawn == 0 || pawn_record.handle != pawn_handle) {
                continue;
            }

            const auto node = memory_->value<std::uintptr_t>(field_address(pawn, bindings_.scene_node));
            if (node == 0) {
                continue;
            }
            vec3 position{};
            if (!memory_->read(field_address(node, bindings_.origin), position) || !valid_position(position)) {
                continue;
            }

            std::int32_t raw_health{};
            std::uint8_t raw_team{};
            std::uint8_t life_state{};
            if (!memory_->read(field_address(pawn, bindings_.health), raw_health) ||
                !memory_->read(field_address(pawn, bindings_.team), raw_team) ||
                !memory_->read(field_address(pawn, bindings_.life_state), life_state) ||
                (raw_team != 2 && raw_team != 3)) {
                continue;
            }

            player_snapshot player;
            player.id = static_cast<std::uint32_t>(slot);
            player.position = position;
            player.health = static_cast<std::uint16_t>(std::clamp(raw_health, 0, 65535));
            player.team = raw_team;
            player.alive = life_state == 0 && raw_health > 0;
            player.local = controller == local_controller && local_controller != 0;
            if (bindings_.competitive_color > 0) {
                std::int32_t color{};
                if (memory_->read(field_address(controller, bindings_.competitive_color), color) && color >= 0 &&
                    color < competitive_color_count) {
                    player.competitive_color = static_cast<std::uint8_t>(color);
                }
            }

            if (bindings_.armor > 0) {
                std::int32_t armor{};
                if (memory_->read(field_address(pawn, bindings_.armor), armor)) {
                    player.armor = static_cast<std::uint16_t>(std::clamp(armor, 0, 100));
                }
            }
            if (bindings_.eye_angles > 0) {
                vec3 angles{};
                if (memory_->read(field_address(pawn, bindings_.eye_angles), angles) && std::isfinite(angles.x) &&
                    std::isfinite(angles.y) && std::abs(angles.x) <= angle_limit && std::abs(angles.y) <= angle_limit) {
                    player.pitch = angles.x;
                    player.yaw = angles.y;
                }
            }
            if (bindings_.spotted_state > 0 && bindings_.spotted >= 0) {
                const auto state = field_address(pawn, bindings_.spotted_state);
                std::uint8_t spotted{};
                if (memory_->read(field_address(state, bindings_.spotted), spotted) && spotted <= 1) {
                    player.spotted = spotted != 0;
                }
            }

            player.name = memory_->string(field_address(controller, bindings_.player_name), 128);
            player.weapon = active_weapon(*memory_, bindings_, pawn);

            // Confirm the controller still owns the same pawn after copying all fields.
            std::uint32_t current_pawn{};
            if (!memory_->read(field_address(controller, bindings_.pawn_handle), current_pawn) ||
                current_pawn != pawn_handle || !unchanged(*memory_, controller_record) ||
                !unchanged(*memory_, pawn_record)) {
                continue;
            }
            if (player.local && (player.team == 2 || player.team == 3)) {
                snapshot.local_team = player.team;
            }
            snapshot.players.push_back(std::move(player));
        }

        const auto identity_bytes = identities_per_chunk * static_cast<std::size_t>(bindings_.identity_size);
        const auto list = field_address(entity_system, bindings_.entity_list);
        if (list == 0) {
            snapshot.degraded = true;
            snapshot.diagnostic = "Entity-list address overflowed";
            return snapshot;
        }
        for (std::size_t chunk_index = 0; chunk_index < chunk_count; ++chunk_index) {
            std::uintptr_t chunk_slot{};
            if (!add_size(list, chunk_index * sizeof(void*), chunk_slot)) {
                continue;
            }
            std::uintptr_t chunk{};
            if (!memory_->read(chunk_slot, chunk)) {
                snapshot.degraded = true;
                snapshot.diagnostic = "Could not read entity chunk slot " + std::to_string(chunk_index);
                continue;
            }
            if (chunk == 0) {
                continue;
            }
            // One bounded read per non-null chunk; records and game pointers are
            // inspected only within this capture and the buffer is then discarded.
            const auto identities = memory_->bytes(chunk, identity_bytes);
            if (identities.empty()) {
                snapshot.degraded = true;
                snapshot.diagnostic = "Could not copy entity identity chunk " + std::to_string(chunk_index);
                continue;
            }
            for (std::size_t within = 0; within < identities_per_chunk; ++within) {
                const auto index = chunk_index * identities_per_chunk + within;
                if (index == 0) {
                    continue;
                }
                const auto offset = within * static_cast<std::size_t>(bindings_.identity_size);
                entity_record record;
                record.identity = chunk + offset;
                std::memcpy(&record.entity, identities.data() + offset, sizeof(record.entity));
                std::memcpy(&record.handle, identities.data() + offset + identity_handle_offset, sizeof(record.handle));
                if (record.entity == 0 || record.handle == invalid_handle || (record.handle & handle_mask) != index) {
                    continue;
                }
                const auto designer_address =
                    memory_->value<std::uintptr_t>(field_address(record.identity, bindings_.designer_name));
                if (designer_address == 0) {
                    continue;
                }
                const auto designer = memory_->string(designer_address, 48);
                world_item_snapshot item;
                std::string_view label;
                if (!describe_item(designer, item, label)) {
                    continue;
                }
                const bool is_pickup = item.kind == world_item_kind::equipment || designer == "weapon_c4";
                const auto owner_address = field_address(record.entity, bindings_.owner);
                if (is_pickup && !unowned(*memory_, owner_address)) {
                    continue;
                }

                const auto node = memory_->value<std::uintptr_t>(field_address(record.entity, bindings_.scene_node));
                const bool has_origin = node != 0 &&
                                        memory_->read(field_address(node, bindings_.origin), item.position) &&
                                        valid_position(item.position);
                const bool has_detonation = read_grenade_state(*memory_, bindings_, record, item);
                if (!has_detonation && !has_origin) {
                    continue;
                }
                if ((is_pickup && !unowned(*memory_, owner_address)) || !unchanged(*memory_, record)) {
                    continue;
                }
                item.id = static_cast<std::uint32_t>(index);
                item.name = item.grenade == grenade_type::incendiary ? incendiary_label : label;
                if (item.name.empty()) {
                    item.name = designer.substr(weapon_prefix.size());
                    std::replace(item.name.begin(), item.name.end(), '_', ' ');
                }
                snapshot.items.push_back(std::move(item));
            }
        }
        return snapshot;
    } catch (const std::exception& exception) {
        snapshot.players.clear();
        snapshot.items.clear();
        snapshot.source = source_mode::waiting;
        snapshot.diagnostic = std::string{"Live capture failed: "} + exception.what();
        return snapshot;
    } catch (...) {
        snapshot.players.clear();
        snapshot.items.clear();
        snapshot.source = source_mode::waiting;
        snapshot.diagnostic = "Live capture failed with an unknown error";
        return snapshot;
    }
}

std::string live_source::status() const {
    return "Attached read-only to PID " + std::to_string(pid_) + " via process_vm_readv";
}

}  // namespace sladar
