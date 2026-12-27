#pragma once

#include <array>
#include <chrono>
#include <cstdint>
#include <string>
#include <sys/types.h>

namespace sladar {

// Driven by the server accept thread. The foreground CLI session owns the Funnel.
class funnel_session {
public:
    enum class state { off, queued, checking, checking_port, starting, active };

    [[nodiscard]] static std::string find_cli();
    void queue(std::uint16_t port);
    void advance();
    void stop();

    [[nodiscard]] state status() const {
        return state_;
    }

    [[nodiscard]] const std::string& host() const {
        return host_;
    }

    [[nodiscard]] const std::string& error() const {
        return error_;
    }

private:
    void launch(state next, const std::array<const char*, 3>& args);
    void finish_check(bool success);
    void fail(std::string error);

    state state_{state::off};
    pid_t child_{-1};
    int output_fd_{-1};
    std::chrono::steady_clock::time_point deadline_;
    std::uint16_t port_{};
    std::string output_;
    std::string host_;
    std::string error_;
};

}  // namespace sladar
