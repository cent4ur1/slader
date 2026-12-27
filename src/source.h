#pragma once

#include "model.h"

#include <cstdint>
#include <string>

namespace sladar {

class snapshot_source {
public:
    virtual ~snapshot_source() = default;
    virtual radar_snapshot capture(std::uint64_t sequence) = 0;
    [[nodiscard]] virtual std::string status() const = 0;
};

class demo_source final : public snapshot_source {
public:
    radar_snapshot capture(std::uint64_t sequence) override;
    [[nodiscard]] std::string status() const override;
};

}  // namespace sladar
