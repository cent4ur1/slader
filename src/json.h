#pragma once

#include "model.h"

#include <cstdint>
#include <string>

namespace sladar {

[[nodiscard]] std::string snapshot_json(const radar_snapshot& snapshot);
[[nodiscard]] std::string health_json(bool live, std::uint64_t sequence, const std::string& status, bool degraded,
                                      std::uint64_t snapshot_age_ms);
[[nodiscard]] std::string map_json(const map_calibration& map);

}  // namespace sladar
