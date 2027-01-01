// Thin read-only C ABI bridge exposing Sladar's production ../src/ memory/schema/collector
// implementation to the Rust overlay without modifying any file under /src/.
//
// Performance design:
// - Always runs bounded fast player capture at full poll rate (default 4 ms / 250 Hz).
// - When world items (grenades/C4/equipment) are requested, refreshes them at 10 Hz (100 ms)
//   instead of scanning 32,768 entities on every 4 ms tick.
// - Transfers a fixed-size, value-only C POD snapshot across FFI (zero JSON encode/decode,
//   zero native pointers exposed across the ABI).

#include "memory.h"
#include "model.h"
#include "schema.h"
#include "source.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <exception>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

extern "C" {

static constexpr std::size_t SLADAR_MAX_PLAYERS = 64;
static constexpr std::size_t SLADAR_MAX_ITEMS = 256;

struct sladar_pod_player {
    std::uint32_t id;
    float x;
    float y;
    float z;
    float yaw;
    float pitch;
    std::uint16_t health;
    std::uint16_t armor;
    std::uint8_t team;
    std::uint8_t alive;
    std::uint8_t local;
    std::uint8_t has_yaw;
    std::uint8_t has_pitch;
    std::uint8_t has_armor;
    std::int8_t spotted;           // -1 = unavailable, 0 = false, 1 = true
    std::int8_t competitive_color; // -1 = unavailable, 0..4 = color index
    char name[128];
    char weapon[48];
};

struct sladar_pod_item {
    std::uint32_t id;
    float x;
    float y;
    float z;
    std::uint8_t kind;        // 0 = grenade, 1 = bomb, 2 = equipment
    std::uint8_t grenade;     // 0..7 matching sladar::grenade_type
    std::int8_t smoke_active; // -1 = unavailable, 0 = false, 1 = true
    std::uint8_t pad_;
    char name[48];
};

struct sladar_pod_snapshot {
    std::uint64_t sequence;
    std::uint32_t player_count;
    std::uint32_t item_count;
    std::uint32_t capture_hz;
    std::uint8_t source;     // 0 = waiting, 1 = live, 2 = demo
    std::uint8_t degraded;
    std::uint8_t local_team;
    std::uint8_t pad_;
    char map[64];
    char diagnostic[256];
    char status[256];
    sladar_pod_player players[SLADAR_MAX_PLAYERS];
    sladar_pod_item items[SLADAR_MAX_ITEMS];
};

}  // extern "C"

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

template <std::size_t N>
void copy_cstr(char (&dst)[N], std::string_view src) noexcept {
    const std::size_t n = std::min(N - 1, src.size());
    if (n > 0) {
        std::memcpy(dst, src.data(), n);
    }
    dst[n] = '\0';
}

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

std::uintptr_t identity_address(const sladar::process_memory& memory, const sladar::radar_bindings& bindings,
                                std::uintptr_t entity_system, std::size_t index) noexcept {
    if (entity_system == 0 || index >= identity_limit || bindings.identity_size <= 0) {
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

entity_record read_entity(const sladar::process_memory& memory, const sladar::radar_bindings& bindings,
                          std::uintptr_t entity_system, std::size_t index) noexcept {
    entity_record record;
    record.identity = identity_address(memory, bindings, entity_system, index);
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

bool unchanged(const sladar::process_memory& memory, const entity_record& record) noexcept {
    return memory.value<std::uintptr_t>(record.identity) == record.entity &&
           memory.value<std::uint32_t>(record.identity + identity_handle_offset) == record.handle;
}

bool valid_position(const sladar::vec3& position) noexcept {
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

std::string active_weapon(const sladar::process_memory& memory, const sladar::radar_bindings& bindings,
                          std::uintptr_t entity_system, std::uintptr_t pawn) {
    const auto services = memory.value<std::uintptr_t>(field_address(pawn, bindings.weapon_services));
    if (services == 0) {
        return {};
    }
    const auto active_address = field_address(services, bindings.active_weapon);
    const auto handle = memory.value<std::uint32_t>(active_address, invalid_handle);
    if (handle == invalid_handle) {
        return {};
    }
    const auto weapon = read_entity(memory, bindings, entity_system, handle & handle_mask);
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

bool valid_bindings(const sladar::radar_bindings& bindings) noexcept {
    if (bindings.entity_system == 0 || bindings.local_controller == 0 || bindings.entity_list < 0 ||
        bindings.entity_list > 0x100000 || bindings.identity_size < 64 || bindings.identity_size > 0x10000) {
        return false;
    }
    const std::array<std::ptrdiff_t, 11> required{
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

void fill_pod_snapshot(const sladar::radar_snapshot& src, std::string_view status, unsigned int hz,
                       sladar_pod_snapshot& dst) noexcept {
    std::memset(&dst, 0, sizeof(dst));
    dst.sequence = src.sequence;
    dst.capture_hz = hz;
    dst.source = src.source == sladar::source_mode::live   ? 1U
                 : src.source == sladar::source_mode::demo ? 2U
                                                           : 0U;
    dst.degraded = src.degraded ? 1U : 0U;
    dst.local_team = src.local_team;
    copy_cstr(dst.map, src.map);
    copy_cstr(dst.diagnostic, src.diagnostic);
    copy_cstr(dst.status, status);

    const std::size_t pcount = std::min(SLADAR_MAX_PLAYERS, src.players.size());
    dst.player_count = static_cast<std::uint32_t>(pcount);
    for (std::size_t i = 0; i < pcount; ++i) {
        const auto& p = src.players[i];
        auto& out = dst.players[i];
        out.id = p.id;
        out.x = p.position.x;
        out.y = p.position.y;
        out.z = p.position.z;
        if (p.yaw) {
            out.has_yaw = 1U;
            out.yaw = *p.yaw;
        }
        if (p.pitch) {
            out.has_pitch = 1U;
            out.pitch = *p.pitch;
        }
        out.health = p.health;
        if (p.armor) {
            out.has_armor = 1U;
            out.armor = *p.armor;
        }
        out.team = p.team;
        out.alive = p.alive ? 1U : 0U;
        out.local = p.local ? 1U : 0U;
        out.spotted = p.spotted ? (*p.spotted ? 1 : 0) : -1;
        out.competitive_color = p.competitive_color ? static_cast<std::int8_t>(*p.competitive_color) : -1;
        copy_cstr(out.name, p.name);
        copy_cstr(out.weapon, p.weapon);
    }

    const std::size_t icount = std::min(SLADAR_MAX_ITEMS, src.items.size());
    dst.item_count = static_cast<std::uint32_t>(icount);
    for (std::size_t i = 0; i < icount; ++i) {
        const auto& it = src.items[i];
        auto& out = dst.items[i];
        out.id = it.id;
        out.x = it.position.x;
        out.y = it.position.y;
        out.z = it.position.z;
        out.kind = static_cast<std::uint8_t>(it.kind);
        out.grenade = static_cast<std::uint8_t>(it.grenade);
        out.smoke_active = it.smoke_active ? (*it.smoke_active ? 1 : 0) : -1;
        copy_cstr(out.name, it.name);
    }
}

sladar::radar_snapshot capture_players_fast(const sladar::process_memory& memory,
                                            const sladar::radar_bindings& bindings, std::uint64_t sequence,
                                            std::vector<std::uint8_t>& chunk0_bytes) {
    sladar::radar_snapshot snapshot;
    snapshot.sequence = sequence;
    if (!valid_bindings(bindings)) {
        snapshot.diagnostic = "Live capture has invalid process or schema bindings";
        return snapshot;
    }
    try {
        std::uintptr_t entity_system{};
        if (!memory.read(bindings.entity_system, entity_system) || entity_system == 0) {
            snapshot.diagnostic = "Could not read an initialized entity system";
            return snapshot;
        }
        std::uintptr_t local_controller{};
        if (!memory.read(bindings.local_controller, local_controller)) {
            snapshot.diagnostic = "Could not read the local controller";
            return snapshot;
        }
        snapshot.source = sladar::source_mode::live;

        const auto list = field_address(entity_system, bindings.entity_list);
        if (list == 0) {
            snapshot.degraded = true;
            snapshot.diagnostic = "Entity-list address overflowed";
            return snapshot;
        }
        std::uintptr_t chunk0{};
        if (!memory.read(list, chunk0) || chunk0 == 0) {
            return snapshot;
        }
        const auto id_stride = static_cast<std::size_t>(bindings.identity_size);
        const std::size_t needed_bytes = (player_slots + 1U) * id_stride;
        if (chunk0_bytes.size() != needed_bytes) {
            chunk0_bytes.resize(needed_bytes);
        }
        if (!memory.read(chunk0, chunk0_bytes.data(), needed_bytes)) {
            return snapshot;
        }

        snapshot.players.reserve(player_slots);
        for (std::size_t slot = 1; slot <= player_slots; ++slot) {
            const auto offset = slot * id_stride;
            entity_record controller_record;
            controller_record.identity = chunk0 + offset;
            std::memcpy(&controller_record.entity, chunk0_bytes.data() + offset, sizeof(controller_record.entity));
            std::memcpy(&controller_record.handle, chunk0_bytes.data() + offset + identity_handle_offset,
                        sizeof(controller_record.handle));
            const auto controller = controller_record.entity;
            if (controller == 0 || controller_record.handle == invalid_handle ||
                (controller_record.handle & handle_mask) != slot) {
                continue;
            }
            std::uint32_t pawn_handle{};
            if (!memory.read(field_address(controller, bindings.pawn_handle), pawn_handle) ||
                pawn_handle == invalid_handle) {
                continue;
            }
            const auto pawn_record = read_entity(memory, bindings, entity_system, pawn_handle & handle_mask);
            const auto pawn = pawn_record.entity;
            if (pawn == 0 || pawn_record.handle != pawn_handle) {
                continue;
            }
            const auto node = memory.value<std::uintptr_t>(field_address(pawn, bindings.scene_node));
            if (node == 0) {
                continue;
            }
            sladar::vec3 position{};
            if (!memory.read(field_address(node, bindings.origin), position) || !valid_position(position)) {
                continue;
            }
            std::int32_t raw_health{};
            std::uint8_t raw_team{};
            std::uint8_t life_state{};
            if (!memory.read(field_address(pawn, bindings.health), raw_health) ||
                !memory.read(field_address(pawn, bindings.team), raw_team) ||
                !memory.read(field_address(pawn, bindings.life_state), life_state) ||
                (raw_team != 2 && raw_team != 3)) {
                continue;
            }

            sladar::player_snapshot player;
            player.id = static_cast<std::uint32_t>(slot);
            player.position = position;
            player.health = static_cast<std::uint16_t>(std::clamp(raw_health, 0, 65535));
            player.team = raw_team;
            player.alive = life_state == 0 && raw_health > 0;
            player.local = controller == local_controller && local_controller != 0;

            if (bindings.competitive_color > 0) {
                std::int32_t color{};
                if (memory.read(field_address(controller, bindings.competitive_color), color) && color >= 0 &&
                    color < competitive_color_count) {
                    player.competitive_color = static_cast<std::uint8_t>(color);
                }
            }
            if (bindings.armor > 0) {
                std::int32_t armor{};
                if (memory.read(field_address(pawn, bindings.armor), armor)) {
                    player.armor = static_cast<std::uint16_t>(std::clamp(armor, 0, 100));
                }
            }
            if (bindings.eye_angles > 0) {
                sladar::vec3 angles{};
                if (memory.read(field_address(pawn, bindings.eye_angles), angles) && std::isfinite(angles.x) &&
                    std::isfinite(angles.y) && std::abs(angles.x) <= angle_limit &&
                    std::abs(angles.y) <= angle_limit) {
                    player.pitch = angles.x;
                    player.yaw = angles.y;
                }
            }
            if (bindings.spotted_state > 0 && bindings.spotted >= 0) {
                const auto state = field_address(pawn, bindings.spotted_state);
                std::uint8_t spotted{};
                if (memory.read(field_address(state, bindings.spotted), spotted) && spotted <= 1) {
                    player.spotted = spotted != 0;
                }
            }
            player.name = memory.string(field_address(controller, bindings.player_name), 128);
            player.weapon = active_weapon(memory, bindings, entity_system, pawn);

            std::uint32_t current_pawn{};
            if (!memory.read(field_address(controller, bindings.pawn_handle), current_pawn) ||
                current_pawn != pawn_handle || !unchanged(memory, controller_record) ||
                !unchanged(memory, pawn_record)) {
                continue;
            }
            if (player.local && (player.team == 2 || player.team == 3)) {
                snapshot.local_team = player.team;
            }
            snapshot.players.push_back(std::move(player));
        }
        return snapshot;
    } catch (const std::exception& ex) {
        snapshot.players.clear();
        snapshot.items.clear();
        snapshot.source = sladar::source_mode::waiting;
        snapshot.diagnostic = std::string{"Live capture failed: "} + ex.what();
        return snapshot;
    }
}

struct direct_bridge_runner {
    struct session {
        sladar::process_identity identity;
        std::shared_ptr<sladar::process_memory> memory;
        sladar::radar_bindings bindings;
        std::shared_ptr<sladar::live_source> full_source;
    };

    std::atomic<bool> running{false};
    std::atomic<bool> stop_requested{false};
    std::atomic<unsigned int> poll_ms{4};
    std::atomic<bool> want_items{false};
    std::atomic<std::uint64_t> version{0};

    std::mutex sleep_mutex;
    std::condition_variable sleep_cv;

    mutable std::mutex data_mutex;
    sladar_pod_snapshot latest_pod{};
    bool has_pod{false};

    std::thread worker;

    direct_bridge_runner() {
        std::memset(&latest_pod, 0, sizeof(latest_pod));
        copy_cstr(latest_pod.status, "Waiting for CS2");
    }

    ~direct_bridge_runner() {
        stop();
    }

    void start(unsigned int poll, bool collect_items) {
        poll_ms.store(std::clamp(poll, 2U, 50U), std::memory_order_relaxed);
        want_items.store(collect_items, std::memory_order_relaxed);
        if (running.load()) {
            sleep_cv.notify_all();
            return;
        }
        stop_requested.store(false);
        running.store(true);
        worker = std::thread([this] { run_loop(); });
    }

    void stop() {
        {
            std::lock_guard lock{sleep_mutex};
            stop_requested.store(true);
        }
        sleep_cv.notify_all();
        if (worker.joinable()) {
            worker.join();
        }
        running.store(false);
    }

    void publish(const sladar::radar_snapshot& snap, std::string_view status, unsigned int hz) {
        {
            std::lock_guard lock{data_mutex};
            fill_pod_snapshot(snap, status, hz, latest_pod);
            has_pod = true;
        }
        version.fetch_add(1, std::memory_order_release);
    }

    void wait_ms(unsigned int ms) {
        std::unique_lock lock{sleep_mutex};
        sleep_cv.wait_for(lock, std::chrono::milliseconds{ms}, [this] { return stop_requested.load(); });
    }

    static std::optional<session> attach_pid(std::uint32_t pid, std::string& diag) {
#if !defined(__linux__)
        (void)pid;
        diag = "Direct CS2 memory attachment is supported only on Linux";
        return std::nullopt;
#else
        if (pid == 0) {
            diag = "CS2 process not found: cs2; retrying automatic discovery every 2 seconds";
            return std::nullopt;
        }
        std::string error;
        auto attached = sladar::attach_process(pid, error);
        if (!attached) {
            diag = error + "; retrying automatic CS2 attachment every 2 seconds";
            return std::nullopt;
        }
        std::shared_ptr<sladar::process_memory> memory = std::move(attached);
        std::string client_path;
        for (const auto& region : memory->regions()) {
            if (region.path.ends_with("/libclient.so")) {
                if (!client_path.empty() && client_path != region.path) {
                    diag = "Multiple libclient.so mappings require manual inspection; retrying every 2 seconds";
                    return std::nullopt;
                }
                client_path = region.path;
            }
        }
        if (client_path.empty()) {
            diag = "libclient.so is not mapped in CS2; retrying automatic attachment every 2 seconds";
            return std::nullopt;
        }
        sladar::radar_bindings bindings;
        sladar::schema_resolver resolver(memory, client_path);
        if (!resolver.resolve(bindings, error)) {
            diag = error + "; retrying automatic CS2 schema resolution every 2 seconds";
            return std::nullopt;
        }
        diag.clear();
        session s;
        s.memory = memory;
        s.bindings = bindings;
        s.full_source = std::make_shared<sladar::live_source>(memory, bindings, pid);
        return s;
#endif
    }

    std::optional<session> discover(std::string& diag) {
#if !defined(__linux__)
        diag = "Direct CS2 memory attachment is supported only on Linux";
        return std::nullopt;
#else
        try {
            const auto processes = sladar::find_processes("cs2");
            diag = "CS2 process not found: cs2; retrying automatic discovery every 2 seconds";
            std::optional<session> selected;
            for (const auto& identity : processes) {
                std::string candidate_error;
                auto candidate = attach_pid(identity.pid, candidate_error);
                if (!candidate || sladar::identify_process(identity.pid, "cs2") != identity) {
                    if (!selected) {
                        diag = candidate_error.empty()
                                   ? "CS2 exited during attachment; retrying every 2 seconds"
                                   : std::move(candidate_error);
                    }
                    continue;
                }
                if (selected) {
                    diag = "Multiple eligible CS2 processes; close extra sessions to select one automatically";
                    return std::nullopt;
                }
                candidate->identity = identity;
                selected = std::move(candidate);
            }
            return selected;
        } catch (const std::exception& ex) {
            diag = std::string{"Direct discovery failed: "} + ex.what();
            return std::nullopt;
        }
#endif
    }

    static bool identity_alive(const sladar::process_identity& id) {
#if defined(__linux__)
        return sladar::identify_process(id.pid, "cs2") == id;
#else
        (void)id;
        return false;
#endif
    }

    void run_loop() {
        constexpr auto items_refresh_interval = std::chrono::milliseconds{100};

        std::optional<session> active;
        std::vector<std::uint8_t> chunk0_scratch;
        std::vector<sladar::world_item_snapshot> cached_items;
        std::uint64_t seq = 0;
        unsigned int frames_in_window = 0;
        unsigned int measured_hz = 0;
        int identity_miss_streak = 0;
        auto hz_window_start = std::chrono::steady_clock::now();
        auto last_alive_check = std::chrono::steady_clock::time_point::min();
        auto last_items_refresh = std::chrono::steady_clock::time_point::min();

        while (!stop_requested.load()) {
            if (!active) {
                std::string diag;
                active = discover(diag);
                if (!active) {
                    sladar::radar_snapshot waiting;
                    waiting.sequence = ++seq;
                    waiting.source = sladar::source_mode::waiting;
                    waiting.diagnostic = diag;
                    measured_hz = 0;
                    frames_in_window = 0;
                    cached_items.clear();
                    publish(waiting, diag, 0U);
                    wait_ms(2000);
                    continue;
                }
                hz_window_start = std::chrono::steady_clock::now();
                last_alive_check = hz_window_start;
                last_items_refresh = std::chrono::steady_clock::time_point::min();
                frames_in_window = 0;
                measured_hz = 0;
                identity_miss_streak = 0;
                chunk0_scratch.clear();
                cached_items.clear();
            }

            const auto now = std::chrono::steady_clock::now();
            if (now - last_alive_check >= std::chrono::milliseconds{250}) {
                last_alive_check = now;
                if (!identity_alive(active->identity)) {
                    ++identity_miss_streak;
                    if (identity_miss_streak >= 2) {
                        active.reset();
                        cached_items.clear();
                        sladar::radar_snapshot waiting;
                        waiting.sequence = ++seq;
                        waiting.source = sladar::source_mode::waiting;
                        waiting.diagnostic = "CS2 exited; retrying automatic discovery every 2 seconds";
                        publish(waiting, waiting.diagnostic, 0U);
                        wait_ms(500);
                        continue;
                    }
                } else {
                    identity_miss_streak = 0;
                }
            }

            // Always capture players at full poll rate (4 ms / 250 Hz); only scan the 64-chunk
            // world-item list every 100 ms when world items are enabled for the 2D radar.
            const bool collect_items = want_items.load(std::memory_order_relaxed);
            sladar::radar_snapshot snap;
            if (collect_items && (now - last_items_refresh) >= items_refresh_interval) {
                last_items_refresh = now;
                snap = active->full_source->capture(++seq);
                if (snap.source == sladar::source_mode::live) {
                    cached_items = snap.items;
                } else if (!identity_alive(active->identity)) {
                    active.reset();
                    cached_items.clear();
                    publish(snap, snap.diagnostic, 0U);
                    wait_ms(500);
                    continue;
                }
            } else {
                snap = capture_players_fast(*active->memory, active->bindings, ++seq, chunk0_scratch);
                if (collect_items && snap.source == sladar::source_mode::live) {
                    snap.items = cached_items;
                }
            }

            ++frames_in_window;
            const auto elapsed_ms =
                std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - hz_window_start)
                    .count();
            if (elapsed_ms >= 500) {
                measured_hz =
                    static_cast<unsigned int>((frames_in_window * 1000LL) / std::max<long long>(1LL, elapsed_ms));
                frames_in_window = 0;
                hz_window_start = std::chrono::steady_clock::now();
            }

            const std::string status =
                snap.diagnostic.empty()
                    ? ("Direct read-only attached to CS2 pid " + std::to_string(active->identity.pid))
                    : snap.diagnostic;
            publish(snap, status, measured_hz);

            const unsigned int interval = std::clamp(poll_ms.load(std::memory_order_relaxed), 2U, 50U);
            wait_ms(interval);
        }
    }
};

}  // namespace

extern "C" {

void* sladar_direct_create() {
    return new (std::nothrow) direct_bridge_runner();
}

void sladar_direct_destroy(void* handle) {
    delete static_cast<direct_bridge_runner*>(handle);
}

void sladar_direct_start(void* handle, unsigned int poll_ms, int want_items) {
    if (auto* runner = static_cast<direct_bridge_runner*>(handle)) {
        runner->start(poll_ms, want_items != 0);
    }
}

void sladar_direct_set_poll_ms(void* handle, unsigned int poll_ms) {
    if (auto* runner = static_cast<direct_bridge_runner*>(handle)) {
        runner->poll_ms.store(std::clamp(poll_ms, 2U, 50U), std::memory_order_relaxed);
    }
}

void sladar_direct_set_want_items(void* handle, int want_items) {
    if (auto* runner = static_cast<direct_bridge_runner*>(handle)) {
        runner->want_items.store(want_items != 0, std::memory_order_relaxed);
    }
}

void sladar_direct_stop(void* handle) {
    if (auto* runner = static_cast<direct_bridge_runner*>(handle)) {
        runner->stop();
    }
}

std::uint64_t sladar_direct_version(void* handle) {
    if (const auto* runner = static_cast<const direct_bridge_runner*>(handle)) {
        return runner->version.load(std::memory_order_acquire);
    }
    return 0;
}

std::size_t sladar_direct_pod_size() {
    return sizeof(sladar_pod_snapshot);
}

int sladar_direct_latest_pod(void* handle, sladar_pod_snapshot* out) {
    const auto* runner = static_cast<const direct_bridge_runner*>(handle);
    if (!runner || !out) {
        return 0;
    }
    std::lock_guard lock{runner->data_mutex};
    if (!runner->has_pod) {
        return 0;
    }
    std::memcpy(out, &runner->latest_pod, sizeof(sladar_pod_snapshot));
    return 1;
}

}  // extern "C"
