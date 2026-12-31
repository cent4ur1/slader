#pragma once

#include "memory.h"
#include "model.h"
#include "options.h"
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
#include <functional>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace sladar::overlay {

namespace direct_detail {

inline constexpr std::size_t identities_per_chunk = 512;
inline constexpr std::size_t chunk_count = 64;
inline constexpr std::size_t identity_limit = identities_per_chunk * chunk_count;
inline constexpr std::size_t player_slots = 64;
inline constexpr std::size_t identity_handle_offset = 2 * sizeof(void*);
inline constexpr std::uint32_t invalid_handle = 0xffffffffU;
inline constexpr std::uint32_t handle_mask = 0x7fffU;
inline constexpr std::int32_t competitive_color_count = 5;
inline constexpr float position_limit = 1000000.0F;
inline constexpr float angle_limit = 360.0F;

inline bool add_offset(std::uintptr_t base, std::ptrdiff_t offset, std::uintptr_t& output) noexcept {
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

inline bool add_size(std::uintptr_t base, std::size_t amount, std::uintptr_t& output) noexcept {
    if (amount > std::numeric_limits<std::uintptr_t>::max() - base) {
        return false;
    }
    output = base + amount;
    return true;
}

inline std::uintptr_t field_address(std::uintptr_t base, std::ptrdiff_t offset) noexcept {
    std::uintptr_t result{};
    return add_offset(base, offset, result) ? result : 0;
}

inline std::uintptr_t identity_address(const process_memory& memory, const radar_bindings& bindings,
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

inline entity_record read_entity(const process_memory& memory, const radar_bindings& bindings,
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

inline bool unchanged(const process_memory& memory, const entity_record& record) noexcept {
    return memory.value<std::uintptr_t>(record.identity) == record.entity &&
           memory.value<std::uint32_t>(record.identity + identity_handle_offset) == record.handle;
}

inline bool valid_position(const vec3& position) noexcept {
    return std::isfinite(position.x) && std::isfinite(position.y) && std::isfinite(position.z) &&
           std::abs(position.x) <= position_limit && std::abs(position.y) <= position_limit &&
           std::abs(position.z) <= position_limit;
}

using label_entry = std::pair<std::string_view, std::string_view>;
inline constexpr std::array weapon_labels{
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

inline std::string_view weapon_label(std::string_view designer) noexcept {
    for (const auto& [name, label] : weapon_labels) {
        if (name == designer) {
            return label;
        }
    }
    return {};
}

inline std::string active_weapon(const process_memory& memory, const radar_bindings& bindings,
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

inline bool valid_bindings(const radar_bindings& bindings) noexcept {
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

}  // namespace direct_detail

// Fast bounded players-only read-only capture for Enemy Box View.
// Uses the exact radar_bindings resolved by sladar::schema_resolver and the exact
// same handle/serial re-verification and bounds checks as sladar::live_source,
// skipping only the 64-chunk world-item scan (grenades/dropped weapons) that boxes do not render.
inline radar_snapshot capture_players_fast(const process_memory& memory, const radar_bindings& bindings,
                                           std::uint64_t sequence,
                                           std::vector<std::uint8_t>* chunk0_scratch = nullptr) {
    using namespace direct_detail;
    radar_snapshot snapshot;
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
        snapshot.source = source_mode::live;

        const auto list = field_address(entity_system, bindings.entity_list);
        if (list == 0) {
            snapshot.degraded = true;
            snapshot.diagnostic = "Entity-list address overflowed";
            return snapshot;
        }

        // Player controllers always occupy slots 1..64 in entity chunk 0.
        // One bounded bulk copy into a reusable buffer avoids ~256 syscalls over empty slots
        // while still verifying every occupied entity live against process memory after reading.
        std::uintptr_t chunk0{};
        if (!memory.read(list, chunk0) || chunk0 == 0) {
            return snapshot;
        }
        const auto id_stride = static_cast<std::size_t>(bindings.identity_size);
        const std::size_t needed_bytes = (player_slots + 1U) * id_stride;
        std::vector<std::uint8_t> local_buf;
        std::vector<std::uint8_t>& chunk0_bytes = chunk0_scratch ? *chunk0_scratch : local_buf;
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
            vec3 position{};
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

            player_snapshot player;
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
                vec3 angles{};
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

            // Re-verify controller ownership and both entity identities after copying all fields.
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

// Background direct-memory capture runner replicating src/main.cpp's read-only CS2 discovery,
// schema resolution, and bounded capture loop without modifying /src/.
class direct_memory_runner {
public:
    using notify_fn = void (*)(void*);

    struct attached_session {
        process_identity identity{};
        std::shared_ptr<process_memory> memory;
        radar_bindings bindings{};
        std::shared_ptr<live_source> full_source;
    };

    using discover_fn = std::function<std::optional<attached_session>(std::string&)>;
    using alive_fn = std::function<bool(const process_identity&)>;
    using heartbeat_fn = std::function<void(unsigned int capture_hz, std::uint64_t seq)>;

    direct_memory_runner() = default;
    direct_memory_runner(discover_fn custom_discover, alive_fn custom_alive)
        : custom_discover_{std::move(custom_discover)}, custom_alive_{std::move(custom_alive)} {
    }
    ~direct_memory_runner() {
        stop();
    }

    void set_heartbeat(heartbeat_fn cb) {
        std::lock_guard lock{data_mutex_};
        heartbeat_ = std::move(cb);
    }

    direct_memory_runner(const direct_memory_runner&) = delete;
    direct_memory_runner& operator=(const direct_memory_runner&) = delete;

    void start(notify_fn on_update, void* user_data, unsigned int poll_ms, bool players_only) {
        if (running_.load()) {
            set_poll_ms(poll_ms);
            set_players_only(players_only);
            return;
        }
        on_update_ = on_update;
        user_data_ = user_data;
        poll_ms_.store(std::clamp(poll_ms, min_poll_ms, max_poll_ms));
        players_only_.store(players_only);
        stop_requested_.store(false);
        notify_queued_.store(false);
        running_.store(true);
        worker_ = std::thread([this] { run_loop(); });
    }

    void stop() {
        if (!running_.load()) {
            return;
        }
        {
            std::lock_guard lock{sleep_mutex_};
            stop_requested_.store(true);
        }
        sleep_cv_.notify_all();
        if (worker_.joinable()) {
            worker_.join();
        }
        running_.store(false);
        notify_queued_.store(false);
    }

    [[nodiscard]] bool is_running() const noexcept {
        return running_.load();
    }

    void set_poll_ms(unsigned int poll_ms) {
        poll_ms_.store(std::clamp(poll_ms, min_poll_ms, max_poll_ms));
        sleep_cv_.notify_all();
    }

    void set_players_only(bool players_only) {
        players_only_.store(players_only);
        sleep_cv_.notify_all();
    }

    // Called by the UI thread right before consuming latest() when using callback wakeups.
    void clear_notify_flag() noexcept {
        notify_queued_.store(false);
    }

    // Lock-free monotonically increasing snapshot revision counter for GTK frame-clock polling.
    [[nodiscard]] std::uint64_t version() const noexcept {
        return version_.load(std::memory_order_acquire);
    }

    void latest(radar_snapshot& out_snapshot, std::string& out_status, unsigned int& out_hz) const {
        std::lock_guard lock{data_mutex_};
        out_snapshot = latest_snapshot_;
        out_status = latest_status_;
        out_hz = latest_hz_;
    }

private:
#if defined(__linux__)
    static std::optional<attached_session> attach_pid(std::uint32_t pid, std::string& diagnostic) {
        if (pid == 0) {
            diagnostic = "CS2 process not found: cs2; retrying automatic discovery every 2 seconds";
            return std::nullopt;
        }
        std::string error;
        auto attached = attach_process(pid, error);
        if (!attached) {
            diagnostic = error + "; retrying automatic CS2 attachment every 2 seconds";
            return std::nullopt;
        }
        std::shared_ptr<process_memory> memory = std::move(attached);
        std::string client_path;
        for (const auto& region : memory->regions()) {
            if (region.path.ends_with("/libclient.so")) {
                if (!client_path.empty() && client_path != region.path) {
                    diagnostic = "Multiple libclient.so mappings require manual inspection; retrying every 2 seconds";
                    return std::nullopt;
                }
                client_path = region.path;
            }
        }
        if (client_path.empty()) {
            diagnostic = "libclient.so is not mapped in CS2; retrying automatic attachment every 2 seconds";
            return std::nullopt;
        }
        radar_bindings bindings;
        schema_resolver resolver(memory, client_path);
        if (!resolver.resolve(bindings, error)) {
            diagnostic = error + "; retrying automatic CS2 schema resolution every 2 seconds";
            return std::nullopt;
        }
        diagnostic.clear();
        attached_session session;
        session.memory = memory;
        session.bindings = bindings;
        session.full_source = std::make_shared<live_source>(memory, bindings, pid);
        return session;
    }
#endif

    static std::optional<attached_session> discover_cs2(std::string& diagnostic) {
#if !defined(__linux__)
        diagnostic = "Direct CS2 memory attachment is supported only on Linux";
        return std::nullopt;
#else
        const auto processes = find_processes("cs2");
        diagnostic = "CS2 process not found: cs2; retrying automatic discovery every 2 seconds";
        std::optional<attached_session> selected;
        for (const auto& identity : processes) {
            std::string candidate_error;
            auto candidate = attach_pid(identity.pid, candidate_error);
            if (!candidate || identify_process(identity.pid, "cs2") != identity) {
                if (!selected) {
                    diagnostic = candidate_error.empty() ? "CS2 exited during attachment; retrying every 2 seconds"
                                                         : std::move(candidate_error);
                }
                continue;
            }
            if (selected) {
                diagnostic = "Multiple eligible CS2 processes; close extra sessions to select one automatically";
                return std::nullopt;
            }
            candidate->identity = identity;
            selected = std::move(candidate);
        }
        return selected;
#endif
    }

    void publish(radar_snapshot snapshot, std::string status, unsigned int hz) {
        {
            std::lock_guard lock{data_mutex_};
            latest_snapshot_ = std::move(snapshot);
            latest_status_ = std::move(status);
            latest_hz_ = hz;
        }
        version_.fetch_add(1, std::memory_order_release);
        if (on_update_ && !stop_requested_.load() && !notify_queued_.exchange(true)) {
            on_update_(user_data_);
        }
    }

    void run_loop() {
        constexpr auto retry_interval = std::chrono::seconds{2};
        constexpr auto identity_check_interval = std::chrono::milliseconds{250};
        constexpr auto items_refresh_interval = std::chrono::milliseconds{100};

        std::optional<attached_session> session;
        std::string diagnostic;
        std::uint64_t sequence = 1;
        std::vector<std::uint8_t> chunk0_scratch;
        std::vector<world_item_snapshot> cached_items;
        bool prev_fast_players = true;

        unsigned int capture_frames = 0;
        unsigned int current_hz = 0;
        int missed_identity_checks = 0;
        auto hz_since = std::chrono::steady_clock::now();
        auto last_heartbeat = hz_since;
        auto next_identity_check = std::chrono::steady_clock::time_point::min();
        auto next_items_refresh = std::chrono::steady_clock::time_point::min();

        while (!stop_requested_.load()) {
            const auto started = std::chrono::steady_clock::now();
            if (started - last_heartbeat >= std::chrono::seconds{2}) {
                last_heartbeat = started;
                heartbeat_fn hb;
                {
                    std::lock_guard lock{data_mutex_};
                    hb = heartbeat_;
                }
                if (hb) {
                    hb(current_hz, sequence);
                }
            }

            if (session && started >= next_identity_check) {
                next_identity_check = started + identity_check_interval;
                const bool still_alive = custom_alive_
                                             ? custom_alive_(session->identity)
                                             : (identify_process(session->identity.pid, "cs2") == session->identity);
                if (still_alive) {
                    missed_identity_checks = 0;
                } else if (++missed_identity_checks >= 2) {
                    session.reset();
                    cached_items.clear();
                    next_items_refresh = std::chrono::steady_clock::time_point::min();
                    missed_identity_checks = 0;
                    current_hz = 0;
                    capture_frames = 0;
                }
            }

            if (!session) {
                session = custom_discover_ ? custom_discover_(diagnostic) : discover_cs2(diagnostic);
                if (!session) {
                    radar_snapshot waiting;
                    waiting.sequence = sequence++;
                    waiting.source = source_mode::waiting;
                    waiting.diagnostic = diagnostic;
                    publish(std::move(waiting), diagnostic, 0);

                    std::unique_lock lock{sleep_mutex_};
                    sleep_cv_.wait_until(lock, started + retry_interval, [this] { return stop_requested_.load(); });
                    continue;
                }
                hz_since = std::chrono::steady_clock::now();
                next_identity_check = hz_since + identity_check_interval;
                missed_identity_checks = 0;
                capture_frames = 0;
            }

            const bool fast_players = players_only_.load();
            if (prev_fast_players && !fast_players) {
                next_items_refresh = std::chrono::steady_clock::time_point::min();
            }
            prev_fast_players = fast_players;

            radar_snapshot next;
            if (fast_players) {
                cached_items.clear();
                next = capture_players_fast(*session->memory, session->bindings, sequence++, &chunk0_scratch);
            } else if (started >= next_items_refresh) {
                next = session->full_source->capture(sequence++);
                cached_items = next.items;
                next_items_refresh = started + items_refresh_interval;
            } else {
                // Keep player positions and local camera angles updating at full poll_ms cadence
                // even when 2D Radar is enabled, reusing recently scanned world items (C4/grenades).
                next = capture_players_fast(*session->memory, session->bindings, sequence++, &chunk0_scratch);
                next.items = cached_items;
            }

            if (next.source == source_mode::waiting) {
                // Capture read failed — force immediate process-identity check on next tick.
                cached_items.clear();
                next_items_refresh = std::chrono::steady_clock::time_point::min();
                next_identity_check = std::chrono::steady_clock::time_point::min();
            }

            ++capture_frames;
            const auto now = std::chrono::steady_clock::now();
            const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - hz_since).count();
            if (elapsed_ms >= 500) {
                current_hz = static_cast<unsigned int>(
                    std::lround(static_cast<double>(capture_frames) * 1000.0 / static_cast<double>(elapsed_ms)));
                capture_frames = 0;
                hz_since = now;
            }

            std::string status = next.diagnostic.empty() ? session->full_source->status() : next.diagnostic;
            publish(std::move(next), std::move(status), current_hz);

            const auto interval = std::chrono::milliseconds{poll_ms_.load()};
            const auto min_wake = std::chrono::steady_clock::now() + std::chrono::milliseconds{1};
            const auto wake_at = std::max(started + interval, min_wake);
            std::unique_lock lock{sleep_mutex_};
            sleep_cv_.wait_until(lock, wake_at, [this] { return stop_requested_.load(); });
        }
    }

    notify_fn on_update_{nullptr};
    void* user_data_{nullptr};
    discover_fn custom_discover_;
    alive_fn custom_alive_;
    heartbeat_fn heartbeat_;

    std::atomic<bool> running_{false};
    std::atomic<bool> stop_requested_{false};
    std::atomic<bool> notify_queued_{false};
    std::atomic<std::uint64_t> version_{0};
    std::atomic<unsigned int> poll_ms_{default_poll_ms};
    std::atomic<bool> players_only_{true};

    mutable std::mutex data_mutex_;
    radar_snapshot latest_snapshot_;
    std::string latest_status_;
    unsigned int latest_hz_{0};

    std::mutex sleep_mutex_;
    std::condition_variable sleep_cv_;
    std::thread worker_;
};

}  // namespace sladar::overlay
