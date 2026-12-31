#pragma once

#include "model.h"
#include "render_config.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <fcntl.h>
#include <mutex>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <optional>
#include <poll.h>
#include <string>
#include <string_view>
#include <sys/socket.h>
#include <sys/types.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace sladar::overlay {

struct http_endpoint {
    std::string host;
    std::uint16_t port{8380};
    std::string base_path{"/"};
};

// Parses plain http:// URLs into host, port, and normalized base path.
// Returns false for https:// or malformed URLs (callers fall back to WebKit for HTTPS).
inline bool parse_http_endpoint(std::string_view url, http_endpoint& out) {
    constexpr std::string_view prefix = "http://";
    if (!url.starts_with(prefix)) {
        return false;
    }
    std::string_view rest = url.substr(prefix.size());
    const std::size_t slash = rest.find('/');
    const std::size_t qmark = rest.find('?');
    const std::size_t auth_end = std::min(slash, qmark);
    const std::string_view authority = auth_end == std::string_view::npos ? rest : rest.substr(0, auth_end);
    if (authority.empty()) {
        return false;
    }

    std::string_view host_part;
    std::string_view port_part;
    if (authority.front() == '[') {
        const std::size_t close = authority.find(']');
        if (close == std::string_view::npos || close == 1) {
            return false;
        }
        host_part = authority.substr(1, close - 1);
        if (close + 1 < authority.size()) {
            if (authority[close + 1] != ':') {
                return false;
            }
            port_part = authority.substr(close + 2);
        }
    } else {
        const std::size_t colon = authority.rfind(':');
        if (colon != std::string_view::npos) {
            host_part = authority.substr(0, colon);
            port_part = authority.substr(colon + 1);
        } else {
            host_part = authority;
        }
    }
    if (host_part.empty() || host_part.size() > 253) {
        return false;
    }

    std::uint16_t port = 80;
    if (!port_part.empty()) {
        unsigned long parsed = 0;
        for (char ch : port_part) {
            if (ch < '0' || ch > '9') {
                return false;
            }
            parsed = parsed * 10UL + static_cast<unsigned long>(ch - '0');
            if (parsed > 65535UL) {
                return false;
            }
        }
        if (parsed == 0) {
            return false;
        }
        port = static_cast<std::uint16_t>(parsed);
    }

    std::string base_path = "/";
    if (slash != std::string_view::npos) {
        const std::size_t path_end = qmark == std::string_view::npos ? rest.size() : qmark;
        if (path_end > slash) {
            base_path.assign(rest.substr(slash, path_end - slash));
        }
    }
    if (base_path.empty() || base_path.back() != '/') {
        base_path.push_back('/');
    }

    out.host.assign(host_part);
    out.port = port;
    out.base_path = std::move(base_path);
    return true;
}

namespace web_json_detail {

inline bool parse_player_object(std::string_view obj, player_snapshot& out) {
    out = player_snapshot{};
    if (const auto v = detail::find_object_member(obj, "id")) {
        if (const auto n = detail::parse_json_number(*v); n && *n >= 0.0 && *n <= 65535.0) {
            out.id = static_cast<std::uint32_t>(std::lround(*n));
        }
    }
    if (const auto v = detail::find_object_member(obj, "name")) {
        if (const auto s = detail::parse_json_string_slice(*v)) {
            out.name = *s;
        }
    }
    if (const auto v = detail::find_object_member(obj, "team")) {
        if (const auto n = detail::parse_json_number(*v); n && *n >= 0.0 && *n <= 255.0) {
            out.team = static_cast<std::uint8_t>(std::lround(*n));
        }
    }
    if (const auto v = detail::find_object_member(obj, "competitiveColor")) {
        if (*v != "null") {
            if (const auto n = detail::parse_json_number(*v); n && *n >= 0.0 && *n <= 255.0) {
                out.competitive_color = static_cast<std::uint8_t>(std::lround(*n));
            }
        }
    }
    if (const auto v = detail::find_object_member(obj, "health")) {
        if (const auto n = detail::parse_json_number(*v); n && *n >= 0.0 && *n <= 1000.0) {
            out.health = static_cast<std::uint16_t>(std::lround(*n));
        }
    }
    if (const auto v = detail::find_object_member(obj, "armor")) {
        if (*v != "null") {
            if (const auto n = detail::parse_json_number(*v); n && *n >= 0.0 && *n <= 1000.0) {
                out.armor = static_cast<std::uint16_t>(std::lround(*n));
            }
        }
    }
    if (const auto v = detail::find_object_member(obj, "alive")) {
        if (const auto b = detail::parse_json_bool(*v)) {
            out.alive = *b;
        }
    }
    if (const auto v = detail::find_object_member(obj, "local")) {
        if (const auto b = detail::parse_json_bool(*v)) {
            out.local = *b;
        }
    }
    if (const auto v = detail::find_object_member(obj, "spotted")) {
        if (*v != "null") {
            if (const auto b = detail::parse_json_bool(*v)) {
                out.spotted = *b;
            }
        }
    }
    if (const auto v = detail::find_object_member(obj, "weapon")) {
        if (const auto s = detail::parse_json_string_slice(*v)) {
            out.weapon = *s;
        }
    }
    if (const auto pos_obj = detail::find_object_member(obj, "position")) {
        if (const auto x = detail::find_object_member(*pos_obj, "x")) {
            if (const auto n = detail::parse_json_number(*x)) out.position.x = static_cast<float>(*n);
        }
        if (const auto y = detail::find_object_member(*pos_obj, "y")) {
            if (const auto n = detail::parse_json_number(*y)) out.position.y = static_cast<float>(*n);
        }
        if (const auto z = detail::find_object_member(*pos_obj, "z")) {
            if (const auto n = detail::parse_json_number(*z)) out.position.z = static_cast<float>(*n);
        }
    }
    if (const auto v = detail::find_object_member(obj, "yaw")) {
        if (*v != "null") {
            if (const auto n = detail::parse_json_number(*v); n && std::isfinite(*n)) {
                out.yaw = static_cast<float>(*n);
            }
        }
    }
    if (const auto v = detail::find_object_member(obj, "pitch")) {
        if (*v != "null") {
            if (const auto n = detail::parse_json_number(*v); n && std::isfinite(*n)) {
                out.pitch = static_cast<float>(*n);
            }
        }
    }
    return true;
}

}  // namespace web_json_detail

// Parses a Sladar /api/stream `radar` event JSON object into a value-only radar_snapshot.
// Bounded to 64 players; ignores invalid or truncated frames cleanly.
inline bool parse_radar_snapshot_json(std::string_view json, radar_snapshot& out) {
    out = radar_snapshot{};
    const auto players_slice = detail::find_object_member(json, "players");
    if (!players_slice || players_slice->empty() || players_slice->front() != '[') {
        return false;
    }

    if (const auto v = detail::find_object_member(json, "sequence")) {
        if (const auto n = detail::parse_json_number(*v); n && *n >= 0.0) {
            out.sequence = static_cast<std::uint64_t>(*n);
        }
    }
    if (const auto v = detail::find_object_member(json, "source")) {
        if (const auto s = detail::parse_json_string_slice(*v)) {
            if (*s == "live") {
                out.source = source_mode::live;
            } else if (*s == "demo") {
                out.source = source_mode::demo;
            } else {
                out.source = source_mode::waiting;
            }
        }
    }
    if (const auto v = detail::find_object_member(json, "degraded")) {
        if (const auto b = detail::parse_json_bool(*v)) {
            out.degraded = *b;
        }
    }
    if (const auto v = detail::find_object_member(json, "map")) {
        if (const auto s = detail::parse_json_string_slice(*v)) {
            out.map = *s;
        }
    }
    if (const auto v = detail::find_object_member(json, "localTeam")) {
        if (const auto n = detail::parse_json_number(*v); n && *n >= 0.0 && *n <= 255.0) {
            out.local_team = static_cast<std::uint8_t>(std::lround(*n));
        }
    }
    if (const auto v = detail::find_object_member(json, "diagnostic")) {
        if (const auto s = detail::parse_json_string_slice(*v)) {
            out.diagnostic = *s;
        }
    }

    std::size_t pos = 1;  // skip '['
    constexpr std::size_t max_players = 64;
    out.players.reserve(16);
    while (pos < players_slice->size() && out.players.size() < max_players) {
        detail::skip_json_ws(*players_slice, pos);
        if (pos >= players_slice->size() || (*players_slice)[pos] == ']') {
            break;
        }
        const std::size_t elem_start = pos;
        if (!detail::skip_json_value(*players_slice, pos)) {
            return false;
        }
        const std::string_view elem = players_slice->substr(elem_start, pos - elem_start);
        if (!elem.empty() && elem.front() == '{') {
            player_snapshot player;
            if (web_json_detail::parse_player_object(elem, player)) {
                out.players.push_back(std::move(player));
            }
        }
        detail::skip_json_ws(*players_slice, pos);
        if (pos < players_slice->size() && (*players_slice)[pos] == ',') {
            ++pos;
        }
    }
    return true;
}

// Lightweight native C++ HTTP/SSE client for Sladar's /api/stream endpoint.
// Drains TCP buffers eagerly and publishes ONLY the newest snapshot so Web-mode native
// Cairo Enemy Boxes never suffer WebKit software painting backpressure or SSE lag.
class web_sse_runner {
public:
    web_sse_runner() = default;
    ~web_sse_runner() {
        stop();
    }

    web_sse_runner(const web_sse_runner&) = delete;
    web_sse_runner& operator=(const web_sse_runner&) = delete;

    bool start(std::string url) {
        http_endpoint parsed;
        if (!parse_http_endpoint(url, parsed)) {
            return false;
        }
        if (running_.load()) {
            return true;
        }
        endpoint_ = std::move(parsed);
        stop_requested_.store(false);
        if (::pipe(wake_pipe_) == 0) {
            set_nonblocking(wake_pipe_[0]);
            set_nonblocking(wake_pipe_[1]);
        } else {
            wake_pipe_[0] = -1;
            wake_pipe_[1] = -1;
        }
        running_.store(true);
        worker_ = std::thread([this] { run_loop(); });
        return true;
    }

    void stop() {
        stop_requested_.store(true);
        signal_wake();
        if (worker_.joinable()) {
            worker_.join();
        }
        running_.store(false);
        close_pipe();
    }

    [[nodiscard]] bool is_running() const noexcept {
        return running_.load();
    }

    [[nodiscard]] std::uint64_t version() const noexcept {
        return version_.load(std::memory_order_acquire);
    }

    void latest(radar_snapshot& out_snapshot, std::string& out_status, unsigned int& out_hz, bool& out_connected,
                bool& out_attempted, std::string& out_map_report) const {
        std::lock_guard lock{data_mutex_};
        out_snapshot = latest_snapshot_;
        out_status = latest_status_;
        out_hz = latest_hz_;
        out_connected = connected_;
        out_attempted = attempted_;
        out_map_report = map_report_;
    }

private:
    static constexpr std::size_t max_header_bytes = 16U * 1024U;
    static constexpr std::size_t max_sse_buffer_bytes = 256U * 1024U;

    static void set_nonblocking(int fd) noexcept {
        if (fd < 0) {
            return;
        }
        const int flags = ::fcntl(fd, F_GETFL, 0);
        if (flags >= 0) {
            (void)::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
        }
    }

    void signal_wake() noexcept {
        if (wake_pipe_[1] >= 0) {
            const char byte = 1;
            (void)::write(wake_pipe_[1], &byte, 1);
        }
    }

    void close_pipe() noexcept {
        for (int& fd : wake_pipe_) {
            if (fd >= 0) {
                ::close(fd);
                fd = -1;
            }
        }
    }

    bool sleep_interruptible_ms(int ms) {
        if (stop_requested_.load()) {
            return false;
        }
        if (wake_pipe_[0] >= 0) {
            pollfd pfd{.fd = wake_pipe_[0], .events = POLLIN, .revents = 0};
            (void)::poll(&pfd, 1, ms);
            return !stop_requested_.load();
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{ms});
        return !stop_requested_.load();
    }

    int connect_endpoint(std::string& error_out) {
        addrinfo hints{};
        hints.ai_family = AF_UNSPEC;
        hints.ai_socktype = SOCK_STREAM;
        addrinfo* res = nullptr;
        const std::string port_str = std::to_string(endpoint_.port);
        if (::getaddrinfo(endpoint_.host.c_str(), port_str.c_str(), &hints, &res) != 0 || !res) {
            error_out = "Could not resolve " + endpoint_.host;
            return -1;
        }

        int sock = -1;
        for (addrinfo* cur = res; cur && !stop_requested_.load(); cur = cur->ai_next) {
            int fd = ::socket(cur->ai_family, cur->ai_socktype | SOCK_NONBLOCK | SOCK_CLOEXEC, cur->ai_protocol);
            if (fd < 0) {
                continue;
            }
            int one = 1;
            (void)::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));

            const int rc = ::connect(fd, cur->ai_addr, cur->ai_addrlen);
            if (rc == 0) {
                sock = fd;
                break;
            }
            if (errno == EINPROGRESS) {
                pollfd fds[2]{
                    {.fd = fd, .events = POLLOUT, .revents = 0},
                    {.fd = wake_pipe_[0], .events = POLLIN, .revents = 0},
                };
                const nfds_t nfds = wake_pipe_[0] >= 0 ? 2 : 1;
                const int prc = ::poll(fds, nfds, 1500);
                if (prc > 0 && (fds[0].revents & POLLOUT) != 0 && !stop_requested_.load()) {
                    int so_err = 0;
                    socklen_t len = sizeof(so_err);
                    if (::getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_err, &len) == 0 && so_err == 0) {
                        sock = fd;
                        break;
                    }
                }
            }
            ::close(fd);
        }
        ::freeaddrinfo(res);
        if (sock < 0) {
            error_out = "Waiting for Sladar at http://" + endpoint_.host + ":" + port_str + "/";
        }
        return sock;
    }

    bool send_all_nb(int fd, std::string_view data) {
        std::size_t sent = 0;
        while (sent < data.size() && !stop_requested_.load()) {
            const ssize_t n = ::send(fd, data.data() + sent, data.size() - sent, MSG_NOSIGNAL);
            if (n > 0) {
                sent += static_cast<std::size_t>(n);
                continue;
            }
            if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
                pollfd fds[2]{
                    {.fd = fd, .events = POLLOUT, .revents = 0},
                    {.fd = wake_pipe_[0], .events = POLLIN, .revents = 0},
                };
                const nfds_t nfds = wake_pipe_[0] >= 0 ? 2 : 1;
                if (::poll(fds, nfds, 1000) <= 0 || (fds[0].revents & (POLLERR | POLLHUP)) != 0) {
                    return false;
                }
                continue;
            }
            return false;
        }
        return sent == data.size();
    }

    void publish_state(radar_snapshot snapshot, std::string status, unsigned int hz, bool connected, bool attempted) {
        {
            std::lock_guard lock{data_mutex_};
            latest_snapshot_ = std::move(snapshot);
            latest_status_ = std::move(status);
            latest_hz_ = hz;
            connected_ = connected;
            attempted_ = attempted;
        }
        version_.fetch_add(1, std::memory_order_release);
    }

    void publish_disconnect(const std::string& status) {
        {
            std::lock_guard lock{data_mutex_};
            latest_snapshot_ = radar_snapshot{};
            latest_status_ = status;
            latest_hz_ = 0;
            connected_ = false;
            attempted_ = true;
            map_report_.clear();
        }
        version_.fetch_add(1, std::memory_order_release);
    }

    void set_map_report(std::string report) {
        {
            std::lock_guard lock{data_mutex_};
            map_report_ = std::move(report);
        }
        version_.fetch_add(1, std::memory_order_release);
    }

    void run_loop() {
        std::string buffer;
        buffer.reserve(32U * 1024U);
        char chunk[16384];

        while (!stop_requested_.load()) {
            std::string conn_err;
            const int fd = connect_endpoint(conn_err);
            if (fd < 0) {
                publish_disconnect(conn_err);
                sleep_interruptible_ms(1500);
                continue;
            }

            std::string stream_path = endpoint_.base_path + "api/stream";
            std::string req = "GET " + stream_path + " HTTP/1.1\r\nHost: " + endpoint_.host + ":" +
                              std::to_string(endpoint_.port) +
                              "\r\nAccept: text/event-stream\r\nCache-Control: no-cache\r\nConnection: keep-alive\r\n\r\n";
            if (!send_all_nb(fd, req)) {
                ::close(fd);
                publish_disconnect("Failed to send SSE request to Sladar");
                sleep_interruptible_ms(1500);
                continue;
            }

            buffer.clear();
            bool headers_done = false;
            bool status_ok = false;
            std::uint64_t last_seq = 0;
            bool have_seq = false;
            unsigned int frames_in_window = 0;
            unsigned int current_hz = 0;
            auto hz_since = std::chrono::steady_clock::now();

            while (!stop_requested_.load()) {
                pollfd fds[2]{
                    {.fd = fd, .events = POLLIN, .revents = 0},
                    {.fd = wake_pipe_[0], .events = POLLIN, .revents = 0},
                };
                const nfds_t nfds = wake_pipe_[0] >= 0 ? 2 : 1;
                const int prc = ::poll(fds, nfds, 1000);
                if (stop_requested_.load()) {
                    break;
                }
                if (prc < 0) {
                    if (errno == EINTR) {
                        continue;
                    }
                    break;
                }
                if (prc == 0) {
                    continue;
                }
                if ((fds[0].revents & (POLLERR | POLLHUP | POLLNVAL)) != 0 && (fds[0].revents & POLLIN) == 0) {
                    break;
                }

                // Drain all immediately available bytes from the socket so we always parse
                // the freshest snapshot and never fall behind a burst of SSE events.
                bool eof_or_err = false;
                for (int reads = 0; reads < 16 && buffer.size() < max_sse_buffer_bytes; ++reads) {
                    const ssize_t n = ::recv(fd, chunk, sizeof(chunk), 0);
                    if (n > 0) {
                        const std::size_t to_add =
                            std::min<std::size_t>(static_cast<std::size_t>(n), max_sse_buffer_bytes - buffer.size());
                        buffer.append(chunk, to_add);
                        if (static_cast<std::size_t>(n) < sizeof(chunk)) {
                            break;
                        }
                        continue;
                    }
                    if (n == 0) {
                        eof_or_err = true;
                        break;
                    }
                    if (errno == EAGAIN || errno == EWOULDBLOCK) {
                        break;
                    }
                    if (errno == EINTR) {
                        continue;
                    }
                    eof_or_err = true;
                    break;
                }

                if (!headers_done) {
                    const std::size_t hdr_end = buffer.find("\r\n\r\n");
                    if (hdr_end == std::string::npos) {
                        if (buffer.size() > max_header_bytes) {
                            break;
                        }
                        if (eof_or_err) {
                            break;
                        }
                        continue;
                    }
                    const std::string_view hdrs{buffer.data(), hdr_end};
                    status_ok = hdrs.starts_with("HTTP/1.1 200") || hdrs.starts_with("HTTP/1.0 200");
                    buffer.erase(0, hdr_end + 4);
                    headers_done = true;
                    if (!status_ok) {
                        break;
                    }
                    {
                        std::lock_guard lock{data_mutex_};
                        connected_ = true;
                        attempted_ = true;
                    }
                    version_.fetch_add(1, std::memory_order_release);
                }

                // Scan every complete SSE block delimited by "\n\n" (normalizing "\r\n\r\n" if present).
                // Keep only the LAST radar payload in this batch so stale buffered events are dropped.
                std::string latest_radar_payload;
                std::size_t consumed = 0;
                while (true) {
                    const std::size_t sep_lf = buffer.find("\n\n", consumed);
                    const std::size_t sep_crlf = buffer.find("\r\n\r\n", consumed);
                    std::size_t sep = std::string::npos;
                    std::size_t sep_len = 0;
                    if (sep_lf != std::string::npos && (sep_crlf == std::string::npos || sep_lf < sep_crlf)) {
                        sep = sep_lf;
                        sep_len = 2;
                    } else if (sep_crlf != std::string::npos) {
                        sep = sep_crlf;
                        sep_len = 4;
                    } else {
                        break;
                    }
                    const std::string_view block{buffer.data() + consumed, sep - consumed};
                    consumed = sep + sep_len;

                    std::string_view event_type;
                    std::string_view data_line;
                    std::size_t lp = 0;
                    while (lp < block.size()) {
                        std::size_t nl = block.find('\n', lp);
                        std::string_view line = nl == std::string::npos ? block.substr(lp) : block.substr(lp, nl - lp);
                        if (!line.empty() && line.back() == '\r') {
                            line.remove_suffix(1);
                        }
                        if (line.starts_with("event:")) {
                            event_type = line.substr(6);
                            if (!event_type.empty() && event_type.front() == ' ') {
                                event_type.remove_prefix(1);
                            }
                        } else if (line.starts_with("data:")) {
                            data_line = line.substr(5);
                            if (!data_line.empty() && data_line.front() == ' ') {
                                data_line.remove_prefix(1);
                            }
                        }
                        if (nl == std::string::npos) {
                            break;
                        }
                        lp = nl + 1;
                    }
                    if (event_type == "radar" && !data_line.empty()) {
                        latest_radar_payload.assign(data_line);
                    } else if (event_type == "map-source") {
                        set_map_report(std::string{data_line});
                    }
                }
                if (consumed > 0) {
                    buffer.erase(0, consumed);
                } else if (buffer.size() >= max_sse_buffer_bytes) {
                    // Drop pathological oversized line instead of wedging.
                    buffer.clear();
                }

                if (!latest_radar_payload.empty()) {
                    radar_snapshot snap;
                    if (parse_radar_snapshot_json(latest_radar_payload, snap)) {
                        if (!have_seq || snap.sequence > last_seq) {
                            last_seq = snap.sequence;
                            have_seq = true;
                            ++frames_in_window;
                            const auto now = std::chrono::steady_clock::now();
                            const auto elapsed_ms =
                                std::chrono::duration_cast<std::chrono::milliseconds>(now - hz_since).count();
                            if (elapsed_ms >= 500) {
                                current_hz = static_cast<unsigned int>(std::lround(
                                    static_cast<double>(frames_in_window) * 1000.0 / static_cast<double>(elapsed_ms)));
                                frames_in_window = 0;
                                hz_since = now;
                            }
                            std::string status = snap.diagnostic;
                            publish_state(std::move(snap), std::move(status), current_hz, true, true);
                        }
                    }
                }

                if (eof_or_err) {
                    break;
                }
            }

            ::close(fd);
            if (!stop_requested_.load()) {
                publish_disconnect("Disconnected from Sladar; reconnecting");
                sleep_interruptible_ms(1500);
            }
        }
    }

    http_endpoint endpoint_;
    int wake_pipe_[2]{-1, -1};
    std::atomic<bool> running_{false};
    std::atomic<bool> stop_requested_{false};
    std::atomic<std::uint64_t> version_{0};

    mutable std::mutex data_mutex_;
    radar_snapshot latest_snapshot_;
    std::string latest_status_;
    unsigned int latest_hz_{0};
    bool connected_{false};
    bool attempted_{false};
    std::string map_report_;

    std::thread worker_;
};

}  // namespace sladar::overlay
