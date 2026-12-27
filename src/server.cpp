#include "server.h"

#include "input_json.h"
#include "json.h"
#include "raster_image.h"
#include "server_funnel.h"
#include "web_assets.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <condition_variable>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <memory>
#include <mutex>
#include <optional>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

namespace sladar {
namespace {

constexpr std::size_t request_limit = 8192;
constexpr std::size_t metadata_limit = 65536;
constexpr std::size_t image_limit = 32U * 1024U * 1024U;
constexpr std::size_t client_limit = 8;
constexpr auto header_timeout = std::chrono::seconds{1};
constexpr auto gsi_timeout = std::chrono::seconds{15};
constexpr std::string_view no_store = "Cache-Control: no-store\r\n";

struct built_in_map {
    std::string_view key;
    std::string_view image;
    float position_x;
    float position_y;
    float scale;
};

constexpr std::array<built_in_map, 7> built_in_maps{{
    {"de_mirage", "maps/de_mirage.svg", -3230.0F, 1713.0F, 5.0F},
    {"de_dust2", "maps/de_dust2.svg", -2476.0F, 3239.0F, 4.4F},
    {"de_anubis", "maps/de_anubis.svg", -2796.0F, 3328.0F, 5.22F},
    {"de_inferno", "maps/de_inferno.svg", -2087.0F, 3870.0F, 4.9F},
    {"de_ancient", "maps/de_ancient.svg", -2953.0F, 2164.0F, 5.0F},
    {"de_nuke", "maps/de_nuke.svg", -3453.0F, 2887.0F, 7.0F},
    {"de_cache", "maps/de_cache.svg", -2000.0F, 3250.0F, 5.5F},
}};

std::string_view canonical_map_key(std::string_view key) {
    return key == "demo_mirage" ? std::string_view{"de_mirage"} : key;
}

const built_in_map* find_built_in_map(std::string_view key) {
    const auto found =
        std::find_if(built_in_maps.begin(), built_in_maps.end(), [&](const auto& map) { return map.key == key; });
    return found == built_in_maps.end() ? nullptr : &*found;
}

bool send_all(int fd, std::string_view data, int flags = 0) {
    std::size_t sent = 0;
    while (sent < data.size()) {
        const auto result = ::send(fd, data.data() + sent, data.size() - sent, MSG_NOSIGNAL | flags);
        if (result < 0 && errno == EINTR) {
            continue;
        }
        if (result <= 0) {
            return false;
        }
        sent += static_cast<std::size_t>(result);
    }
    return true;
}

std::string status_text(unsigned status) {
    switch (status) {
        case 200:
            return "OK";
        case 400:
            return "Bad Request";
        case 401:
            return "Unauthorized";
        case 403:
            return "Forbidden";
        case 404:
            return "Not Found";
        case 405:
            return "Method Not Allowed";
        case 409:
            return "Conflict";
        case 413:
            return "Payload Too Large";
        case 500:
            return "Internal Server Error";
        case 503:
            return "Service Unavailable";
        default:
            return "Error";
    }
}

void send_response(int fd, unsigned status, std::string_view mime, std::string_view body,
                   std::string_view extra_headers = {}, int send_flags = 0) {
    std::string headers =
        "HTTP/1.1 " + std::to_string(status) + " " + status_text(status) + "\r\nContent-Type: " + std::string{mime} +
        "\r\nContent-Length: " + std::to_string(body.size()) +
        "\r\nConnection: close\r\nX-Content-Type-Options: nosniff\r\n" + std::string{extra_headers} + "\r\n";
    if (send_all(fd, headers, send_flags)) {
        static_cast<void>(send_all(fd, body, send_flags));
    }
}

void send_error(int fd, unsigned status, int send_flags = 0) {
    const auto body = std::to_string(status) + " " + status_text(status);
    send_response(fd, status, "text/plain; charset=utf-8", body, no_store, send_flags);
}

class file_descriptor {
public:
    explicit file_descriptor(int fd) : fd_{fd} {
    }

    ~file_descriptor() {
        if (fd_ >= 0) {
            ::close(fd_);
        }
    }

    file_descriptor(const file_descriptor&) = delete;
    file_descriptor& operator=(const file_descriptor&) = delete;

    [[nodiscard]] int get() const {
        return fd_;
    }

private:
    int fd_;
};

std::optional<std::string> read_file(int directory, const char* name, std::size_t limit) {
    const file_descriptor file{::openat(directory, name, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK)};
    struct stat metadata{};
    if (file.get() < 0 || ::fstat(file.get(), &metadata) != 0 || !S_ISREG(metadata.st_mode) || metadata.st_size < 0 ||
        static_cast<std::uint64_t>(metadata.st_size) > limit) {
        return std::nullopt;
    }

    std::string output(static_cast<std::size_t>(metadata.st_size), '\0');
    std::size_t copied = 0;
    while (copied < output.size()) {
        const auto count = ::read(file.get(), output.data() + copied, output.size() - copied);
        if (count < 0 && errno == EINTR) {
            continue;
        }
        if (count <= 0) {
            return std::nullopt;
        }
        copied += static_cast<std::size_t>(count);
    }
    return output;
}

bool valid_map_key(std::string_view key) {
    constexpr std::string_view allowed = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-";
    return !key.empty() && key.size() <= 128 && key.find_first_not_of(allowed) == std::string_view::npos;
}

bool ascii_equal_ignore_case(std::string_view left, std::string_view right) {
    const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c; };
    return std::ranges::equal(left, right, [&](char a, char b) { return lower(a) == lower(b); });
}

bool valid_request_host(std::string_view headers, std::string_view local_host, std::string_view listen_port,
                        bool local_loopback, std::string_view public_host = {}) {
    bool found = false;
    while (!headers.empty()) {
        const auto line_end = headers.find("\r\n");
        if (line_end == std::string_view::npos) {
            return false;
        }
        if (line_end == 0) {
            return found;
        }
        const auto line = headers.substr(0, line_end);
        headers.remove_prefix(line_end + 2);
        const auto colon = line.find(':');
        const auto name = line.substr(0, colon);
        if (colon == std::string_view::npos || name.empty() || name.find_first_of(" \t") != std::string_view::npos) {
            return false;
        }
        if (!ascii_equal_ignore_case(name, "Host")) {
            continue;
        }
        if (found) {
            return false;
        }
        found = true;
        const auto value = line.substr(colon + 1);
        const auto first = value.find_first_not_of(" \t");
        if (first == std::string_view::npos) {
            return false;
        }
        const auto authority = value.substr(first, value.find_last_not_of(" \t") - first + 1);
        const auto port_separator = authority.find(':');
        const auto host = authority.substr(0, port_separator);
        if (!public_host.empty() && ascii_equal_ignore_case(host, public_host)) {
            if (port_separator != std::string_view::npos && authority.substr(port_separator + 1) != "443")
                return false;
            continue;
        }
        if ((host != local_host && !(local_loopback && ascii_equal_ignore_case(host, "localhost"))) ||
            (port_separator != std::string_view::npos && authority.substr(port_separator + 1) != listen_port)) {
            return false;
        }
    }
    return false;
}

bool is_loopback(in_addr address) {
    return (ntohl(address.s_addr) >> 24U) == 127U;
}

std::string base64(std::string_view input) {
    constexpr std::string_view digits = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string output;
    for (std::size_t offset = 0; offset < input.size(); offset += 3) {
        const auto count = input.size() - offset;
        const auto a = static_cast<unsigned char>(input[offset]);
        const auto b = count >= 2 ? static_cast<unsigned char>(input[offset + 1]) : 0U;
        const auto c = count >= 3 ? static_cast<unsigned char>(input[offset + 2]) : 0U;
        output.push_back(digits[a >> 2U]);
        output.push_back(digits[((a & 3U) << 4U) | (b >> 4U)]);
        output.push_back(count >= 2 ? digits[((b & 15U) << 2U) | (c >> 6U)] : '=');
        output.push_back(count >= 3 ? digits[c & 63U] : '=');
    }
    return output;
}

bool equal_credentials(std::string_view supplied, std::string_view expected) {
    if (supplied.size() != expected.size())
        return false;
    unsigned difference = 0;
    for (std::size_t i = 0; i < expected.size(); ++i) {
        difference |= static_cast<unsigned char>(supplied[i]) ^ static_cast<unsigned char>(expected[i]);
    }
    return difference == 0;
}

std::optional<std::string_view> request_header(std::string_view headers, std::string_view key) {
    std::optional<std::string_view> result;
    while (!headers.empty()) {
        const auto end = headers.find("\r\n");
        if (end == 0 || end == headers.npos)
            break;
        const auto line = headers.substr(0, end);
        headers.remove_prefix(end + 2);
        const auto colon = line.find(':');
        if (!ascii_equal_ignore_case(line.substr(0, colon), key))
            continue;
        if (result)
            return std::string_view{};  // Duplicate headers are invalid.
        const auto value = line.substr(colon + 1);
        const auto first = value.find_first_not_of(" \t");
        result =
            first == value.npos ? std::string_view{} : value.substr(first, value.find_last_not_of(" \t") - first + 1);
    }
    return result;
}

std::ptrdiff_t read_request_part(int fd, char* buffer, std::size_t size,
                                 std::chrono::steady_clock::time_point deadline) {
    while (true) {
        const auto remaining =
            std::chrono::ceil<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now());
        if (remaining.count() <= 0)
            return -1;
        pollfd descriptor{.fd = fd, .events = POLLIN, .revents = 0};
        const auto ready = ::poll(&descriptor, 1, static_cast<int>(remaining.count()));
        if (ready < 0 && errno == EINTR)
            continue;
        if (ready <= 0 || std::chrono::steady_clock::now() >= deadline)
            return -1;
        const auto received = ::recv(fd, buffer, size, MSG_DONTWAIT);
        if (received < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK))
            continue;
        return received;
    }
}

std::optional<std::string> read_body(int fd, std::string_view headers, std::string_view initial_body,
                                     std::chrono::steady_clock::time_point deadline, std::size_t limit) {
    const auto length = request_header(headers, "Content-Length").value_or("");
    if (request_header(headers, "Transfer-Encoding") || length.empty()) {
        send_error(fd, 400);
        return std::nullopt;
    }
    std::size_t size{};
    const auto parsed = std::from_chars(length.data(), length.data() + length.size(), size);
    if (parsed.ec != std::errc{} || parsed.ptr != length.data() + length.size() || size < initial_body.size()) {
        send_error(fd, 400);
        return std::nullopt;
    }
    if (size > limit) {
        send_error(fd, 413);
        return std::nullopt;
    }
    std::string body(initial_body);
    body.resize(size);
    auto received = initial_body.size();
    while (received < size) {
        const auto part = read_request_part(fd, body.data() + received, size - received, deadline);
        if (part <= 0)
            return std::nullopt;
        received += static_cast<std::size_t>(part);
    }
    return body;
}

bool valid_lan_password(std::string_view password) {
    return password.size() >= 16 && password.size() <= 128 &&
           std::ranges::all_of(password, [](unsigned char c) { return c >= 33 && c <= 126; });
}

std::string generate_lan_password() {
    std::array<unsigned char, 16> bytes{};
    if (::getrandom(bytes.data(), bytes.size(), GRND_NONBLOCK) != static_cast<ssize_t>(bytes.size())) {
        return {};
    }
    constexpr std::string_view hex = "0123456789abcdef";
    std::string password;
    password.reserve(2 * bytes.size());
    for (const auto byte : bytes) {
        password.push_back(hex[byte >> 4U]);
        password.push_back(hex[byte & 15U]);
    }
    return password;
}

std::optional<std::vector<std::string>> network_addresses() {
    ifaddrs* interfaces = nullptr;
    if (::getifaddrs(&interfaces) != 0)
        return std::nullopt;
    const std::unique_ptr<ifaddrs, decltype(&::freeifaddrs)> list{interfaces, ::freeifaddrs};
    std::vector<std::string> addresses;
    for (auto* item = list.get(); item; item = item->ifa_next) {
        if (!item->ifa_addr || item->ifa_addr->sa_family != AF_INET || !(item->ifa_flags & IFF_UP) ||
            (item->ifa_flags & IFF_LOOPBACK))
            continue;
        const auto address = reinterpret_cast<const sockaddr_in*>(item->ifa_addr)->sin_addr;
        std::array<char, INET_ADDRSTRLEN> host{};
        if (address.s_addr != htonl(INADDR_ANY) && !is_loopback(address) &&
            ::inet_ntop(AF_INET, &address, host.data(), host.size())) {
            addresses.emplace_back(host.data());
        }
    }
    std::ranges::sort(addresses);
    addresses.erase(std::unique(addresses.begin(), addresses.end()), addresses.end());
    return addresses;
}

std::unique_ptr<file_descriptor> open_listener(std::string_view host, in_addr address, std::uint16_t port,
                                               std::string& error) {
    auto listener = std::make_unique<file_descriptor>(::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0));
    const auto fd = listener->get();
    if (fd < 0) {
        error = "Could not create HTTP listener";
        return {};
    }
    constexpr int enabled = 1;
    ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &enabled, sizeof(enabled));
    sockaddr_in socket_address{};
    socket_address.sin_family = AF_INET;
    socket_address.sin_port = htons(port);
    socket_address.sin_addr = address;
    if (::bind(fd, reinterpret_cast<const sockaddr*>(&socket_address), sizeof(socket_address)) != 0 ||
        ::listen(fd, static_cast<int>(client_limit)) != 0) {
        const auto detail = std::generic_category().message(errno);
        error = "Could not listen on " + std::string{host} + ":" + std::to_string(port) + ". " + detail;
        return {};
    }
    return listener;
}

std::string image_mime(const std::filesystem::path& path) {
    const auto extension = path.extension().string();
    if (extension == ".png") {
        return "image/png";
    }
    if (extension == ".jpg" || extension == ".jpeg") {
        return "image/jpeg";
    }
    if (extension == ".webp") {
        return "image/webp";
    }
    return {};
}

}  // namespace

struct radar_server::implementation {
    struct client_state {
        std::thread worker;
        std::atomic<bool> done{false};
        int fd{-1};
        bool shared_over_network{};
        bool shared_over_funnel{};
    };

    struct network_listener {
        std::string host;
        std::unique_ptr<file_descriptor> socket;
    };

    struct network_sharing {
        std::vector<network_listener> listeners;
        std::string credentials;
        std::string generated_password;
    };

    struct published_frame {
        source_mode source;
        bool degraded;
        std::uint64_t sequence;
        std::string status;
        std::string event;
        std::chrono::steady_clock::time_point captured;

        [[nodiscard]] std::uint64_t age_ms() const {
            const auto age =
                std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - captured);
            return static_cast<std::uint64_t>(age.count());
        }

        [[nodiscard]] std::string_view json() const {
            constexpr std::string_view prefix = "event: radar\ndata: ";
            return std::string_view{event}.substr(prefix.size(), event.size() - prefix.size() - 2);
        }
    };

    explicit implementation(server_options options_) : options{std::move(options_)} {
        publish({}, "Waiting for the first snapshot");
    }

    void publish(const radar_snapshot& snapshot, std::string status) {
        auto frame = std::make_shared<published_frame>(published_frame{
            snapshot.source, snapshot.degraded, snapshot.sequence, std::move(status),
            "event: radar\ndata: " + snapshot_json(snapshot) + "\n\n", std::chrono::steady_clock::now()});
        {
            std::scoped_lock lock{publication_mutex};
            latest = std::move(frame);
        }
        publication_ready.notify_all();
    }

    [[nodiscard]] std::shared_ptr<const published_frame> current_frame() {
        std::scoped_lock lock{publication_mutex};
        return latest;
    }

    void serve_map_catalog(int fd) {
        std::string keys{"["};
        for (const auto& map : built_in_maps) {
            if (keys.size() > 1) {
                keys += ',';
            }
            keys += '"';
            keys += map.key;
            keys += '"';
        }
        if (map_metadata && !find_built_in_map(map_metadata->name)) {
            keys += ",\"" + map_metadata->name + '"';
        }
        keys += ']';
        send_response(fd, 200, "application/json; charset=utf-8", keys, no_store);
    }

    void serve_map_metadata(int fd, std::string_view requested_key) {
        const auto key = canonical_map_key(requested_key);
        if (requested_key != "demo_mirage" && map_metadata && map_metadata->name == key) {
            send_response(fd, 200, "application/json; charset=utf-8", map_json(*map_metadata), no_store);
            return;
        }
        const auto* map = find_built_in_map(key);
        if (!map) {
            send_error(fd, 404);
            return;
        }
        const map_calibration metadata{std::string{map->key}, std::string{map->image}, map->position_x, map->position_y,
                                       map->scale};
        send_response(fd, 200, "application/json; charset=utf-8", map_json(metadata), no_store);
    }

    void serve_map_image(int fd, std::string_view requested_key) {
        const auto key = canonical_map_key(requested_key);
        if (requested_key != "demo_mirage" && map_metadata && map_metadata->name == key) {
            if (!map_image.empty()) {
                send_response(fd, 200, map_mime, map_image, no_store);
            } else {
                send_error(fd, 404);
            }
            return;
        }
        const auto* map = find_built_in_map(key);
        if (!map) {
            send_error(fd, 404);
            return;
        }
        for (const auto& asset : embedded_web_assets()) {
            if (asset.path != map->image) {
                continue;
            }
            send_response(fd, 200, asset.mime, asset.content, no_store);
            return;
        }
        send_error(fd, 404);
    }

    void serve_asset(int fd, std::string_view path) {
        if (path == "/") {
            path = "/index.html";
        }
        const auto name = path.substr(1);
        for (const auto& asset : embedded_web_assets()) {
            if (asset.path != name) {
                continue;
            }
            const auto security = asset.path == "index.html"
                                      ? std::string_view{
                                            "Content-Security-Policy: default-src 'self'; script-src 'self'; "
                                            "style-src 'self'; img-src 'self' data:; connect-src 'self'; "
                                            "object-src 'none'; base-uri 'none'; frame-ancestors 'none'\r\n"}
                                      : std::string_view{};
            send_response(fd, 200, asset.mime, asset.content, std::string{no_store} + std::string{security});
            return;
        }
        send_error(fd, 404);
    }

    void serve_stream(int fd) {
        constexpr int enabled = 1;
        ::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &enabled, sizeof(enabled));
        constexpr std::string_view headers =
            "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream; charset=utf-8\r\n"
            "Cache-Control: no-store\r\nConnection: keep-alive\r\nX-Content-Type-Options: nosniff\r\n\r\n"
            "retry: 2000\n\n";
        if (!send_all(fd, headers)) {
            return;
        }
        std::shared_ptr<const published_frame> sent;
        std::string sent_report;
        auto last_write = std::chrono::steady_clock::now();
        while (running.load()) {
            std::shared_ptr<const published_frame> current;
            bool report_changed = false;
            {
                std::unique_lock lock{publication_mutex};
                publication_ready.wait_for(lock, std::chrono::seconds{1}, [&] {
                    return !running.load() || latest != sent || map_report() != sent_report;
                });
                current = latest;
                const auto report = map_report();
                if (report != sent_report) {
                    sent_report = report;
                    report_changed = true;
                }
            }
            pollfd connection{.fd = fd, .events = POLLRDHUP, .revents = 0};
            if (!running.load() || ::poll(&connection, 1, 0) > 0) {
                return;
            }
            if (report_changed) {
                if (!send_all(fd, "event: map-source\ndata: " + sent_report + "\n\n")) {
                    return;
                }
                last_write = std::chrono::steady_clock::now();
            }
            if (current != sent) {
                if (!sent &&
                    !send_all(fd, "event: snapshot-age\ndata: " + std::to_string(current->age_ms()) + "\n\n")) {
                    return;
                }
                if (!send_all(fd, current->event)) {
                    return;
                }
                sent = std::move(current);
                last_write = std::chrono::steady_clock::now();
            } else if (std::chrono::steady_clock::now() - last_write >= std::chrono::seconds{15}) {
                if (!send_all(fd, ": keepalive\n\n")) {
                    return;
                }
                last_write = std::chrono::steady_clock::now();
            }
        }
    }

    void receive_gsi(int fd, std::string_view headers, std::string_view initial_body,
                     std::chrono::steady_clock::time_point deadline) {
        if (options.gsi_token.empty()) {
            send_error(fd, 404);
            return;
        }
        if (request_header(headers, "Origin")) {
            send_error(fd, 400);
            return;
        }
        const auto body = read_body(fd, headers, initial_body, deadline, 16384);
        if (!body)
            return;
        const auto payload = input_json::reader{*body}.object();
        if (!payload) {
            send_error(fd, 400);
            return;
        }
        const auto* auth = payload->member("auth");
        const auto* token = auth ? auth->string("token") : nullptr;
        if (!token || !equal_credentials(*token, options.gsi_token)) {
            send_error(fd, 403);
            return;
        }
        std::string name;
        if (const auto* map = payload->member("map")) {
            const auto* key = map->string("name");
            if (!key || key->empty()) {
                send_error(fd, 400);
                return;
            }
            name = *key;
        }
        if (name.starts_with("workshop/"))
            name.erase(0, name.rfind('/') + 1);
        if (payload->member("map") && (!valid_map_key(name) || name == "demo_mirage")) {
            send_error(fd, 400);
            return;
        }
        {
            std::scoped_lock lock{publication_mutex};
            gsi_report = name.empty() ? "menu" : "map " + name;
            gsi_received = std::chrono::steady_clock::now();
        }
        publication_ready.notify_all();
        send_response(fd, 200, "text/plain", "", no_store);
    }

    // Call with publication_mutex held. Map keys are validated before entering the report.
    [[nodiscard]] std::string_view map_report() const {
        if (options.gsi_token.empty()) {
            return "disabled";
        }
        if (gsi_report.empty()) {
            return "waiting";
        }
        return std::chrono::steady_clock::now() - gsi_received < gsi_timeout ? std::string_view{gsi_report} : "expired";
    }

    [[nodiscard]] std::string current_map() {
        std::scoped_lock lock{publication_mutex};
        const auto report = map_report();
        return report.starts_with("map ") ? std::string{report.substr(4)} : std::string{};
    }

    // Call with network_mutex held.
    void close_sharing(std::shared_ptr<const network_sharing>& share, bool public_sharing) {
        if (!share)
            return;
        for (const auto& listener : share->listeners) {
            // The accept thread can still hold the descriptor while polling.
            ::shutdown(listener.socket->get(), SHUT_RDWR);
        }
        share.reset();
        for (const auto& client : clients) {
            if (public_sharing ? client->shared_over_funnel
                               : (client->shared_over_network && !client->shared_over_funnel))
                ::shutdown(client->fd, SHUT_RDWR);
        }
    }

    void serve_network_settings(int fd, std::string_view method, std::string_view headers,
                                std::string_view initial_body, std::chrono::steady_clock::time_point deadline,
                                bool public_sharing) {
        const auto host = request_header(headers, "Host").value_or("");
        const auto origin = request_header(headers, "Origin");
        const auto expected_origin = "http://" + std::string{host};
        if (request_header(headers, "X-Sladar-Settings") != "1" ||
            (origin && !ascii_equal_ignore_case(*origin, expected_origin)) || (method == "POST" && !origin)) {
            send_error(fd, 403);
            return;
        }
        if (method != "GET" && method != "POST") {
            send_error(fd, 405);
            return;
        }

        std::optional<std::string> password;
        if (method == "POST") {
            if (request_header(headers, "Content-Type") != "application/json") {
                send_error(fd, 400);
                return;
            }
            const auto request_body = read_body(fd, headers, initial_body, deadline, 1024);
            if (!request_body)
                return;
            const auto payload = input_json::reader{*request_body}.object();
            const auto* action = payload ? payload->string("action") : nullptr;
            if (!action || (*action != "enable" && *action != "disable")) {
                send_error(fd, 400);
                return;
            }
            if (*action == "enable") {
                const auto* custom = payload->string("password");
                if ((payload->member("password") && !custom) ||
                    (custom && !custom->empty() && !valid_lan_password(*custom))) {
                    send_response(fd, 400, "text/plain; charset=utf-8",
                                  "Use a blank password or 16–128 printable ASCII characters without spaces.",
                                  no_store);
                    return;
                }
                password = custom ? *custom : std::string{};
            }
        }

        std::string body;
        std::string error;
        unsigned status = 200;
        {
            std::scoped_lock lock{network_mutex};
            auto& share = public_sharing ? funnel_sharing : sharing;
            if (method == "POST") {
                if (!running.load()) {
                    status = 403;
                } else if (!password) {
                    close_sharing(share, public_sharing);
                    if (public_sharing)
                        funnel.stop();
                } else if (share) {
                    status = 409;
                    error = "Sharing is already on or starting. Stop it to change the password.";
                } else if (!(public_sharing ? enable_funnel(*password, error) : enable_network(*password, error))) {
                    status = 503;
                }
            }
            if (status == 200) {
                const bool enabled = share && (!public_sharing || funnel.status() == funnel_session::state::active);
                body = std::string{R"({"enabled":)"} + (enabled ? "true" : "false") + R"(,"urls":[)";
                if (enabled && public_sharing) {
                    body += "\"https://" + funnel.host() + "\"";
                } else if (enabled) {
                    for (const auto& listener : share->listeners) {
                        if (body.back() != '[')
                            body += ',';
                        body += "\"http://" + listener.host + ":" + listen_port + "\"";
                    }
                }
                body += R"(],"generatedPassword":")";
                if (enabled)
                    body += share->generated_password;
                body += '"';
                if (public_sharing) {
                    const bool available = share || !funnel_session::find_cli().empty();
                    body += std::string{R"(,"available":)"} + (available ? "true" : "false");
                    body += std::string{R"(,"starting":)"} + (share && !enabled ? "true" : "false");
                    const auto message =
                        available ? funnel.error() : "Tailscale was not found. Install it and start tailscaled.";
                    body += R"(,"error":")" + message + '"';
                }
                body += '}';
            }
        }
        if (status == 200) {
            send_response(fd, status, "application/json; charset=utf-8", body, no_store);
        } else if (!error.empty()) {
            send_response(fd, status, "text/plain; charset=utf-8", error, no_store);
        } else {
            send_error(fd, status);
        }
    }

    std::shared_ptr<network_sharing> make_share(std::string_view password, std::string& error) {
        auto next = std::make_shared<network_sharing>();
        if (password.empty()) {
            next->generated_password = generate_lan_password();
            if (next->generated_password.empty()) {
                error = "Could not generate a network password. Try again or enter a password.";
                return {};
            }
            password = next->generated_password;
        }
        next->credentials = base64("sladar:" + std::string{password});
        return next;
    }

    // Call with network_mutex held.
    bool enable_funnel(std::string_view password, std::string& error) {
        if (funnel_session::find_cli().empty()) {
            error = "Tailscale was not found. Install it and start tailscaled.";
            return false;
        }
        auto next = make_share(password, error);
        if (!next)
            return false;
        auto listener = open_listener("127.0.0.1", in_addr{htonl(INADDR_LOOPBACK)}, 0, error);
        if (!listener)
            return false;
        sockaddr_in address{};
        socklen_t length = sizeof(address);
        if (::getsockname(listener->get(), reinterpret_cast<sockaddr*>(&address), &length) != 0) {
            error = "Could not determine the Funnel listener port.";
            return false;
        }
        const auto port = ntohs(address.sin_port);
        next->listeners.push_back({std::to_string(port), std::move(listener)});
        funnel.queue(port);
        funnel_sharing = std::move(next);
        return true;
    }

    // Call with network_mutex held. Publish the listeners together after all binds succeed.
    bool enable_network(std::string_view password, std::string& error) {
        auto hosts = network_addresses();
        if (!hosts || hosts->empty()) {
            error = hosts ? "No active network IPv4 address was found." : "Could not list network IPv4 addresses.";
            return false;
        }
        auto next = make_share(password, error);
        if (!next)
            return false;
        for (auto& host : *hosts) {
            in_addr address{};
            ::inet_pton(AF_INET, host.c_str(), &address);
            auto listener = open_listener(host, address, bound_port, error);
            if (!listener)
                return false;
            next->listeners.push_back({std::move(host), std::move(listener)});
        }
        sharing = std::move(next);
        return true;
    }

    void serve_client(int fd, sockaddr_in peer, std::string_view credentials, std::string_view public_host,
                      std::string_view port) {
        timeval timeout{.tv_sec = 1, .tv_usec = 0};
        ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));

        std::string request;
        request.reserve(1024);
        std::array<char, 1024> buffer{};
        const auto deadline = std::chrono::steady_clock::now() + header_timeout;
        while (request.size() < request_limit && request.find("\r\n\r\n") == std::string::npos) {
            const auto received =
                read_request_part(fd, buffer.data(), std::min(buffer.size(), request_limit - request.size()), deadline);
            if (received <= 0) {
                return;
            }
            request.append(buffer.data(), static_cast<std::size_t>(received));
        }
        if (request.find("\r\n\r\n") == std::string::npos) {
            send_error(fd, 413);
            return;
        }
        const auto line_end = request.find("\r\n");
        const auto first_space = request.find(' ');
        const auto second_space =
            first_space == std::string::npos ? std::string::npos : request.find(' ', first_space + 1);
        if (line_end == std::string::npos || first_space == std::string::npos || second_space == std::string::npos ||
            second_space > line_end || request.substr(second_space, line_end - second_space) != " HTTP/1.1") {
            send_error(fd, 400);
            return;
        }
        const auto method = std::string_view{request}.substr(0, first_space);
        const auto path = std::string_view{request}.substr(first_space + 1, second_space - first_space - 1);
        const auto headers = std::string_view{request}.substr(line_end + 2);
        sockaddr_in local{};
        socklen_t local_size = sizeof(local);
        std::array<char, INET_ADDRSTRLEN> local_host{};
        if (::getsockname(fd, reinterpret_cast<sockaddr*>(&local), &local_size) != 0 ||
            ::inet_ntop(AF_INET, &local.sin_addr, local_host.data(), local_host.size()) == nullptr ||
            !valid_request_host(headers, local_host.data(), port, is_loopback(local.sin_addr), public_host)) {
            send_error(fd, 400);
            return;
        }
        if (method == "POST" && path == "/api/gsi") {
            if (!public_host.empty() || !is_loopback(peer.sin_addr) || !is_loopback(local.sin_addr)) {
                send_error(fd, 403);
                return;
            }
            receive_gsi(fd, headers, std::string_view{request}.substr(request.find("\r\n\r\n") + 4), deadline);
            return;
        }
        if (!credentials.empty()) {
            const auto auth = request_header(headers, "Authorization").value_or("");
            constexpr std::string_view scheme = "Basic ";
            if (auth.size() < scheme.size() || !ascii_equal_ignore_case(auth.substr(0, scheme.size()), scheme) ||
                !equal_credentials(auth.substr(scheme.size()), credentials)) {
                send_response(fd, 401, "text/plain; charset=utf-8", "Authentication required",
                              "Cache-Control: no-store\r\nWWW-Authenticate: Basic realm=\"Sladar\"\r\n");
                return;
            }
        }
        if (path == "/api/lan" || path == "/api/funnel") {
            if (!public_host.empty() || !is_loopback(peer.sin_addr) || !is_loopback(local.sin_addr)) {
                send_error(fd, 403);
                return;
            }
            serve_network_settings(fd, method, headers, std::string_view{request}.substr(request.find("\r\n\r\n") + 4),
                                   deadline, path == "/api/funnel");
            return;
        }
        if (method != "GET") {
            send_error(fd, 405);
            return;
        }
        if (path == "/api/health") {
            const auto current = current_frame();
            const auto age = current->age_ms();
            const bool live = current->source == source_mode::live && !current->degraded && age < 3000;
            send_response(fd, 200, "application/json; charset=utf-8",
                          health_json(live, current->sequence, current->status, current->degraded, age), no_store);
        } else if (path == "/api/snapshot") {
            const auto current = current_frame();
            send_response(fd, 200, "application/json; charset=utf-8", current->json(), no_store);
        } else if (path == "/api/stream") {
            if (active_streams.fetch_add(1) < client_limit - 2) {
                serve_stream(fd);
            } else {
                send_error(fd, 503);
            }
            active_streams.fetch_sub(1);
        } else if (path == "/api/maps") {
            serve_map_catalog(fd);
        } else if (path.starts_with("/api/map?map=")) {
            serve_map_metadata(fd, path.substr(std::string_view{"/api/map?map="}.size()));
        } else if (path.starts_with("/api/map/image?map=")) {
            serve_map_image(fd, path.substr(std::string_view{"/api/map/image?map="}.size()));
        } else if (path == "/" || path == "/index.html" || path == "/styles.css" || path == "/app.js") {
            serve_asset(fd, path);
        } else {
            send_error(fd, 404);
        }
    }

    // Call with network_mutex held. A listener snapshot taken before a toggle may be stale.
    void accept_client(int listener, const network_sharing* network, const std::string& port,
                       std::string_view public_host = {}) {
        sockaddr_in peer{};
        socklen_t peer_size = sizeof(peer);
        const int fd = ::accept4(listener, reinterpret_cast<sockaddr*>(&peer), &peer_size, SOCK_CLOEXEC);
        if (fd < 0)
            return;
        std::erase_if(clients, [](auto& client) {
            if (!client->done.load())
                return false;
            client->worker.join();
            ::close(client->fd);
            return true;
        });
        const auto network_clients =
            std::ranges::count_if(clients, [](const auto& client) { return client->shared_over_network; });
        if (clients.size() >= client_limit ||
            (network && static_cast<std::size_t>(network_clients) >= client_limit - 2)) {
            send_error(fd, 503, MSG_DONTWAIT);
            ::close(fd);
            return;
        }
        auto client = std::make_shared<client_state>();
        client->fd = fd;
        client->shared_over_network = network != nullptr;
        client->shared_over_funnel = !public_host.empty();
        client->worker =
            std::thread([this, client, fd, peer, credentials = network ? network->credentials : std::string{},
                         host = std::string{public_host}, port] {
                serve_client(fd, peer, credentials, host, port);
                ::shutdown(fd, SHUT_RDWR);
                client->done.store(true);
            });
        clients.push_back(std::move(client));
    }

    void accept_clients() {
        std::vector<pollfd> descriptors;
        while (running.load()) {
            std::shared_ptr<const network_sharing> network;
            std::shared_ptr<const network_sharing> public_network;
            {
                std::scoped_lock lock{network_mutex};
                funnel.advance();
                if (funnel.status() == funnel_session::state::off)
                    close_sharing(funnel_sharing, true);
                if (funnel.status() == funnel_session::state::active)
                    public_network = funnel_sharing;
                network = sharing;
            }
            descriptors.clear();
            descriptors.push_back({.fd = listen_fd->get(), .events = POLLIN, .revents = 0});
            if (network) {
                for (const auto& listener : network->listeners)
                    descriptors.push_back({.fd = listener.socket->get(), .events = POLLIN, .revents = 0});
            }
            if (public_network)
                descriptors.push_back(
                    {.fd = public_network->listeners.front().socket->get(), .events = POLLIN, .revents = 0});

            const auto ready = ::poll(descriptors.data(), descriptors.size(), 100);
            if (ready < 0 && errno != EINTR)
                break;
            if (ready <= 0 || !running.load())
                continue;
            std::scoped_lock lock{network_mutex};
            if (descriptors.front().revents & POLLIN)
                accept_client(descriptors.front().fd, nullptr, listen_port);
            if (network && network == sharing) {
                for (std::size_t i = 1; i <= network->listeners.size(); ++i) {
                    if (descriptors[i].revents & POLLIN)
                        accept_client(descriptors[i].fd, network.get(), listen_port);
                }
            }
            if (public_network && public_network == funnel_sharing && (descriptors.back().revents & POLLIN)) {
                accept_client(descriptors.back().fd, public_network.get(), public_network->listeners.front().host,
                              funnel.host());
            }
        }
        std::scoped_lock lock{network_mutex};
        close_sharing(funnel_sharing, true);
        funnel.stop();
    }

    bool load_map(std::string& error) {
        if (options.map_directory.empty()) {
            return true;
        }
        const file_descriptor directory{
            ::open(options.map_directory.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW)};
        if (directory.get() < 0) {
            error = "Cannot open map pack directory";
            return false;
        }
        const auto metadata_text = read_file(directory.get(), "overview.json", metadata_limit);
        if (!metadata_text) {
            error = "Cannot read map overview.json";
            return false;
        }
        const auto overview = input_json::reader{*metadata_text}.object();
        if (!overview) {
            error = "Map overview.json must contain one valid JSON object";
            return false;
        }
        const auto* name = overview->string("name");
        const auto* image = overview->string("image");
        const auto x = overview->number("positionX");
        const auto y = overview->number("positionY");
        const auto scale = overview->number("scale");
        if (!name || !image || !x || !y || !scale || *scale <= 0 || !valid_map_key(*name) || *name == "demo_mirage" ||
            image->empty() || image->find('\0') != std::string::npos ||
            std::filesystem::path{*image}.has_parent_path() || *image == "." || *image == "..") {
            error = "Map overview.json has missing or invalid calibration";
            return false;
        }
        map_mime = image_mime(*image);
        if (map_mime.empty()) {
            error = "Map image must be PNG, JPEG, or WebP";
            return false;
        }
        auto bytes = read_file(directory.get(), image->c_str(), image_limit);
        if (!bytes || bytes->empty()) {
            error = "Cannot read calibrated map image";
            return false;
        }
        if (!raster_image::validate(*bytes, map_mime)) {
            error = "Map image has invalid or unsupported raster data or dimensions (maximum 4096 x 4096)";
            return false;
        }
        map_metadata = map_calibration{*name, *image, *x, *y, *scale};
        map_image = std::move(*bytes);
        error.clear();
        return true;
    }

    bool start(std::string& error) {
        if (!options.gsi_token_file.empty()) {
            auto token = read_file(AT_FDCWD, options.gsi_token_file.c_str(), 130);
            if (token && token->ends_with('\n')) {
                token->pop_back();
                if (token->ends_with('\r')) {
                    token->pop_back();
                }
            }
            constexpr std::string_view allowed = "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_-";
            if (!token || token->size() < 16 || token->size() > 128 ||
                token->find_first_not_of(allowed) != std::string::npos) {
                error = "GSI token file must contain one 16–128 character token using letters, digits, _ or -";
                return false;
            }
            options.gsi_token = std::move(*token);
        }
        if (!load_map(error)) {
            return false;
        }
        listen_fd = open_listener("127.0.0.1", in_addr{htonl(INADDR_LOOPBACK)}, options.port, error);
        if (!listen_fd)
            return false;
        sockaddr_in socket_address{};
        socklen_t address_size = sizeof(socket_address);
        if (::getsockname(listen_fd->get(), reinterpret_cast<sockaddr*>(&socket_address), &address_size) != 0) {
            error = "Could not determine bound HTTP port";
            listen_fd.reset();
            return false;
        }
        bound_port = ntohs(socket_address.sin_port);
        listen_port = std::to_string(bound_port);
        running.store(true);
        accept_thread = std::thread([this] { accept_clients(); });
        error.clear();
        return true;
    }

    void stop() {
        {
            std::scoped_lock lock{publication_mutex};
            if (!running.exchange(false)) {
                return;
            }
        }
        publication_ready.notify_all();
        ::shutdown(listen_fd->get(), SHUT_RDWR);
        if (accept_thread.joinable()) {
            accept_thread.join();
        }
        listen_fd.reset();
        {
            std::scoped_lock lock{network_mutex};
            close_sharing(sharing, false);
            close_sharing(funnel_sharing, true);
            funnel.stop();
            for (const auto& client : clients) {
                ::shutdown(client->fd, SHUT_RDWR);
            }
        }
        for (const auto& client : clients) {
            client->worker.join();
            ::close(client->fd);
        }
        clients.clear();
    }

    server_options options;
    std::mutex publication_mutex;
    std::condition_variable publication_ready;
    std::shared_ptr<const published_frame> latest;
    std::uint16_t bound_port{};
    std::string listen_port;
    std::atomic<std::size_t> active_streams{0};
    std::atomic<bool> running{false};
    std::unique_ptr<file_descriptor> listen_fd;
    std::mutex network_mutex;
    std::shared_ptr<const network_sharing> sharing;
    std::shared_ptr<const network_sharing> funnel_sharing;
    funnel_session funnel;
    std::thread accept_thread;
    std::vector<std::shared_ptr<client_state>> clients;
    std::optional<map_calibration> map_metadata;
    std::string map_image;
    std::string map_mime;
    std::string gsi_report;
    std::chrono::steady_clock::time_point gsi_received{};
};

radar_server::radar_server(server_options options) : implementation_{new implementation{std::move(options)}} {
}

radar_server::~radar_server() {
    stop();
    delete implementation_;
}

bool radar_server::start(std::string& error) {
    return implementation_->start(error);
}

void radar_server::stop() {
    implementation_->stop();
}

void radar_server::publish(const radar_snapshot& snapshot, std::string status) {
    implementation_->publish(snapshot, std::move(status));
}

std::uint16_t radar_server::port() const {
    return implementation_->bound_port;
}

std::string radar_server::current_map() const {
    return implementation_->current_map();
}

}  // namespace sladar
