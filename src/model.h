#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace sladar {

struct vec3 {
    float x{};
    float y{};
    float z{};
};

struct player_snapshot {
    std::uint32_t id{};
    std::string name;
    std::string weapon;
    vec3 position{};
    std::optional<float> yaw;
    std::optional<float> pitch;
    std::uint16_t health{};
    std::optional<std::uint16_t> armor;
    std::uint8_t team{};
    bool alive{};
    bool local{};
    std::optional<bool> spotted;
    std::optional<std::uint8_t> competitive_color;
};

enum class world_item_kind : std::uint8_t {
    grenade,
    bomb,
    equipment,
};

enum class grenade_type : std::uint8_t {
    none,
    smoke,
    flashbang,
    he,
    molotov,
    incendiary,
    decoy,
    fire,
};

struct world_item_snapshot {
    std::uint32_t id{};
    world_item_kind kind{};
    std::string name;
    vec3 position{};
    grenade_type grenade{};
    std::optional<bool> smoke_active;
};

enum class source_mode { waiting, live, demo };

struct radar_snapshot {
    std::uint64_t sequence{};
    source_mode source{source_mode::waiting};
    bool degraded{};
    std::uint8_t local_team{};
    std::string map;
    std::string diagnostic;
    std::vector<player_snapshot> players;
    std::vector<world_item_snapshot> items;
};

struct map_calibration {
    std::string name;
    std::string image;
    float position_x{};
    float position_y{};
    float scale{1.0F};
};

}  // namespace sladar
