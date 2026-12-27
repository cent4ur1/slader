#pragma once

#include "model.h"

#include <cstdint>
#include <filesystem>
#include <string>

namespace sladar {

struct server_options {
    std::uint16_t port{8380};
    std::filesystem::path map_directory;
    std::string gsi_token{};
    std::filesystem::path gsi_token_file{};
};

class radar_server {
public:
    explicit radar_server(server_options options);
    ~radar_server();
    radar_server(const radar_server&) = delete;
    radar_server& operator=(const radar_server&) = delete;

    [[nodiscard]] bool start(std::string& error);
    void stop();
    void publish(const radar_snapshot& snapshot, std::string status);
    [[nodiscard]] std::uint16_t port() const;
    [[nodiscard]] std::string current_map() const;

private:
    struct implementation;
    implementation* implementation_;
};

}  // namespace sladar
