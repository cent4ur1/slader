#include "source.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

namespace sladar {
namespace {

constexpr float full_turn = 6.2831853071795864769F;

float wave(float phase) {
    return std::sin(phase);
}

}  // namespace

radar_snapshot demo_source::capture(std::uint64_t sequence) {
    static constexpr std::array<std::string_view, 8> names{
        "Demo Atlas", "Demo Beacon", "Demo Cipher",  "Demo Drift",
        "Demo Ember", "Demo Flux",   "Demo Glacier", "Demo Havoc",
    };
    static constexpr std::array<std::string_view, 8> weapons{
        "AK-47", "M4A1-S", "AWP", "Desert Eagle", "MP9", "USP-S", "FAMAS", "Galil AR",
    };

    struct demo_grenade {
        grenade_type type;
        std::string_view name;
        vec3 position;
        std::optional<bool> smoke_active{};
    };

    static constexpr std::array grenades{
        demo_grenade{grenade_type::smoke, "Smoke", {-1420.0F, -1250.0F, 0.0F}, true},
        demo_grenade{grenade_type::smoke, "Smoke grenade", {-1120.0F, -1720.0F, 0.0F}, false},
        demo_grenade{grenade_type::flashbang, "Flashbang", {-2120.0F, -260.0F, 0.0F}},
        demo_grenade{grenade_type::he, "HE grenade", {140.0F, -660.0F, 0.0F}},
        demo_grenade{grenade_type::molotov, "Molotov", {-2270.0F, -1630.0F, 0.0F}},
        demo_grenade{grenade_type::incendiary, "Incendiary grenade", {-1030.0F, -2070.0F, 0.0F}},
        demo_grenade{grenade_type::decoy, "Decoy", {-500.0F, -1170.0F, 0.0F}},
        demo_grenade{grenade_type::fire, "Fire", {-1030.0F, -810.0F, 0.0F}},
    };

    static constexpr std::array<vec3, 8> player_locations{{
        {1200.0F, -100.0F, 0.0F},
        {0.0F, -1000.0F, 0.0F},
        {-2000.0F, -2100.0F, 0.0F},
        {-2200.0F, 250.0F, 0.0F},
        {-1750.0F, -1900.0F, 0.0F},
        {-1830.0F, -2020.0F, 0.0F},
        {-2050.0F, 320.0F, 0.0F},
        {180.0F, -920.0F, 0.0F},
    }};
    radar_snapshot snapshot;
    snapshot.sequence = sequence;
    snapshot.source = source_mode::demo;
    snapshot.map = "demo_mirage";
    snapshot.local_team = 2;
    snapshot.diagnostic =
        "Deterministic synthetic players and items on calibrated Mirage artwork; not live CS2 telemetry.";
    snapshot.players.reserve(names.size());
    snapshot.items.reserve(grenades.size() + 4U);

    const float phase = static_cast<float>(sequence % 100000U) * 0.0175F;
    for (std::size_t index = 0; index < names.size(); ++index) {
        const float offset = static_cast<float>(index) * (full_turn / static_cast<float>(names.size()));
        const float radius = 25.0F + static_cast<float>(index % 3U) * 10.0F;
        const auto& location = player_locations[index];

        player_snapshot player;
        player.id = static_cast<std::uint32_t>(index + 1U);
        player.name = names[index];
        player.team = static_cast<std::uint8_t>(index < 4U ? 2U : 3U);
        player.local = index == 0U;
        if (index < 4U) {
            player.competitive_color = static_cast<std::uint8_t>(index);
        }
        player.alive = ((index + sequence / 12U) % 9U) != 0U;
        player.health = player.alive ? static_cast<std::uint16_t>(25U + ((index * 19U + sequence / 3U) % 76U)) : 0U;
        player.armor = static_cast<std::uint16_t>((index * 23U + sequence / 5U) % 101U);
        player.spotted = player.local || ((index + sequence / 8U) % 3U) == 0U;
        player.weapon = weapons[index];
        player.position.x = location.x + wave(phase + offset) * radius;
        player.position.y = location.y + wave(phase * 0.73F + offset + full_turn * 0.25F) * (25.0F + radius);
        player.position.z = location.z;
        player.yaw = std::fmod((phase + offset) * 57.2957795F + 360.0F, 360.0F);
        player.pitch = wave(phase * 0.4F + offset) * 35.0F;
        snapshot.players.push_back(std::move(player));
    }

    for (std::size_t index = 0; index < grenades.size(); ++index) {
        const auto& sample = grenades[index];
        world_item_snapshot grenade;
        grenade.id = static_cast<std::uint32_t>(100U + index);
        grenade.kind = world_item_kind::grenade;
        grenade.name = sample.name;
        grenade.position = sample.position;
        grenade.grenade = sample.type;
        grenade.smoke_active = sample.smoke_active;
        if (sample.smoke_active != true && sample.type != grenade_type::fire) {
            const float grenade_phase = phase * 1.3F + static_cast<float>(index) * 1.7F;
            grenade.position.x += wave(grenade_phase) * 30.0F;
            grenade.position.y += wave(grenade_phase + full_turn * 0.25F) * 30.0F;
            grenade.position.z = std::fabs(wave(grenade_phase * 1.8F)) * 35.0F;
        }
        snapshot.items.push_back(std::move(grenade));
    }

    world_item_snapshot bomb;
    bomb.id = 200U;
    bomb.kind = world_item_kind::bomb;
    bomb.name = "Demo C4 bomb";
    bomb.position.x = -2200.0F + wave(phase * 0.5F) * 8.0F;
    bomb.position.y = 250.0F + wave(phase * 0.5F + full_turn * 0.25F) * 8.0F;
    bomb.position.z = 0.0F;
    snapshot.items.push_back(std::move(bomb));
    snapshot.items.push_back({201U, world_item_kind::equipment, "AK-47", {-1370.0F, -2180.0F, 0.0F}, {}, {}});
    snapshot.items.push_back({202U, world_item_kind::equipment, "Defuse Kit", {-850.0F, -540.0F, 0.0F}, {}, {}});
    snapshot.items.push_back({203U, world_item_kind::equipment, "Smoke Grenade", {-495.0F, -1560.0F, 0.0F}, {}, {}});
    return snapshot;
}

std::string demo_source::status() const {
    return "Demo mode: deterministic synthetic players and items on calibrated Mirage artwork (demo_mirage); "
           "not live CS2 telemetry.";
}

}  // namespace sladar
