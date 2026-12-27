#pragma once

#include "memory.h"
#include "source.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

namespace sladar {

struct radar_bindings {
    std::uintptr_t entity_system{};
    std::uintptr_t local_controller{};
    std::ptrdiff_t entity_list{-1};
    std::ptrdiff_t identity_size{-1};
    std::ptrdiff_t pawn_handle{-1};
    std::ptrdiff_t player_name{-1};
    std::ptrdiff_t health{-1};
    std::ptrdiff_t life_state{-1};
    std::ptrdiff_t team{-1};
    std::ptrdiff_t armor{-1};
    std::ptrdiff_t scene_node{-1};
    std::ptrdiff_t origin{-1};
    std::ptrdiff_t eye_angles{-1};
    std::ptrdiff_t weapon_services{-1};
    std::ptrdiff_t active_weapon{-1};
    std::ptrdiff_t owner{-1};
    std::ptrdiff_t designer_name{-1};
    std::ptrdiff_t spotted_state{-1};
    std::ptrdiff_t spotted{-1};
    std::ptrdiff_t competitive_color{-1};
    std::ptrdiff_t smoke_active{-1};
    std::ptrdiff_t smoke_detonation_position{-1};
    std::ptrdiff_t incendiary{-1};
};

class schema_resolver {
public:
    schema_resolver(std::shared_ptr<const process_memory> memory, std::string client_path);
    [[nodiscard]] bool resolve(radar_bindings& output, std::string& error) const;

private:
    std::shared_ptr<const process_memory> memory_;
    std::string client_path_;
};

class live_source final : public snapshot_source {
public:
    live_source(std::shared_ptr<process_memory> memory, radar_bindings bindings, std::uint32_t pid);
    radar_snapshot capture(std::uint64_t sequence) override;
    [[nodiscard]] std::string status() const override;

private:
    std::shared_ptr<process_memory> memory_;
    radar_bindings bindings_;
    std::uint32_t pid_{};
};

}  // namespace sladar
