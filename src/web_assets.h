#pragma once

#include <span>
#include <string_view>

namespace sladar {

struct web_asset {
    std::string_view path;
    std::string_view mime;
    std::string_view content;
};

[[nodiscard]] std::span<const web_asset> embedded_web_assets();

}  // namespace sladar
