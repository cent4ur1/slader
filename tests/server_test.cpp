#include "server.h"
#include "source.h"

#include <arpa/inet.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <netinet/in.h>
#include <string>
#include <string_view>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << message << '\n';
        std::exit(1);
    }
}

int connect_client(std::uint16_t port) {
    const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    require(fd >= 0, "socket failed");
    timeval timeout{.tv_sec = 3, .tv_usec = 0};
    ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    require(::inet_pton(AF_INET, "127.0.0.1", &address.sin_addr) == 1, "address conversion failed");
    if (::connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0) {
        ::close(fd);
        return -1;
    }
    return fd;
}

std::string request(std::uint16_t port, const std::string& text, std::size_t limit = 65536) {
    const int fd = connect_client(port);
    require(fd >= 0, "server connection failed");
    require(::send(fd, text.data(), text.size(), 0) == static_cast<ssize_t>(text.size()), "request send failed");
    std::string response;
    char buffer[4096];
    while (response.size() < limit) {
        const auto count = ::recv(fd, buffer, std::min(sizeof(buffer), limit - response.size()), 0);
        if (count <= 0) {
            break;
        }
        response.append(buffer, static_cast<std::size_t>(count));
    }
    ::close(fd);
    return response;
}

void expect(const std::string& response, const std::string& status, const std::string& body) {
    require(response.starts_with("HTTP/1.1 " + status), "unexpected HTTP status");
    if (!body.empty()) {
        require(response.find(body) != std::string::npos, "expected HTTP content missing");
    }
}

}  // namespace

int main() {
    using namespace sladar;
    demo_source demo;
    radar_snapshot latest = demo.capture(7);
    radar_server server(server_options{.port = 0, .map_directory = {}, .gsi_token = "test-map-token-12345"});
    server.publish(latest, "demo ready");
    std::string error;
    require(server.start(error), error.c_str());
    auto port = server.port();

    constexpr std::string_view network_header = "X-Sladar-Settings: 1\r\n";
    const auto network_get = "GET /api/lan HTTP/1.1\r\nHost: localhost:" + std::to_string(port) + "\r\n";
    expect(request(port, network_get + "\r\n"), "403", "");
    expect(request(port, network_get + std::string{network_header} + "\r\n"), "200",
           R"({"enabled":false,"urls":[],"generatedPassword":""})");
    const auto change_network = [&](std::string_view origin, std::string_view body) {
        return request(port, "POST /api/lan HTTP/1.1\r\nHost: localhost:" + std::to_string(port) + "\r\n" +
                                 std::string{network_header} + std::string{origin} +
                                 "Content-Type: application/json\r\nContent-Length: " + std::to_string(body.size()) +
                                 "\r\n\r\n" + std::string{body});
    };
    expect(change_network("", R"({"action":"enable"})"), "403", "");
    expect(change_network("Origin: http://example.invalid\r\n", R"({"action":"enable"})"), "403", "");
    const auto local_origin = "Origin: http://localhost:" + std::to_string(port) + "\r\n";
    expect(change_network(local_origin, R"({"action":"enable","password":"short"})"), "400", "");
    expect(change_network(local_origin, std::string(1025, 'x')), "413", "");
    expect(change_network(local_origin, R"({"action":"disable"})"), "200", R"("enabled":false)");

    const auto post_map = [&](std::string_view body, std::string_view fields = "") {
        return request(port,
                       "POST /api/gsi HTTP/1.1\r\nHost: localhost\r\nContent-Length: " + std::to_string(body.size()) +
                           "\r\n" + std::string{fields} + "\r\n" + std::string{body});
    };
    constexpr std::string_view map_payload =
        R"({"previously":{"map":{"name":"de_nuke"}},"auth":{"token":"test-map-token-12345"},"map":{"name":"de_dust2"}})";
    expect(post_map(map_payload), "200", "");
    require(server.current_map() == "de_dust2", "GSI must use the current top-level map");
    expect(post_map(map_payload, "Origin: http://localhost\r\n"), "400", "");
    expect(post_map(R"({"auth":{"token":"wrong"},"map":{"name":"de_nuke"}})"), "403", "");
    for (const std::string_view suffix :
         {R"(,"map":null})", R"(,"map":42})", R"(,"map":{"name":false}})", R"(,"map":{"name":""}})",
          R"(,"map":{"name":"workshop/123/"}})", R"(,"map":{},"map":{"name":"de_nuke"}})",
          R"(,"map":{"name":"de_nuke"})", R"(}junk)", R"(,"unused":[1,]})", R"(,"unused":01})",
          R"(,"unused":"\uD800"})"}) {
        expect(post_map(std::string{R"({"auth":{"token":"test-map-token-12345"})"} + std::string{suffix}), "400", "");
        require(server.current_map() == "de_dust2", "malformed GSI must preserve the last valid map");
    }
    expect(post_map(R"({"auth":{"to\u006ben":"test-map-token-12345"},"map":{"name":"de_\u006euke"}})"), "200", "");
    require(server.current_map() == "de_nuke", "JSON Unicode escapes must resolve in keys and values");
    expect(post_map(map_payload), "200", "");
    require(server.current_map() == "de_dust2", "invalid updates must leave the detected map alone");
    expect(post_map(R"({"auth":{"token":"test-map-token-12345"},"previously":{"map":{"name":"de_dust2"}}})"), "200",
           "");
    require(server.current_map().empty(), "GSI menu payload must clear the old map");

    const auto health = request(port, "GET /api/health HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n");
    expect(health, "200", R"("live":false,"sequence":7,"status":"demo ready","degraded":false,"snapshotAgeMs":)");
    expect(health, "200", "Cache-Control: no-store");
    const auto snapshot = request(port, "GET /api/snapshot HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n");
    expect(snapshot, "200", "\"sequence\":7");
    expect(snapshot, "200", "Cache-Control: no-store");
    const auto catalog =
        request(port, "GET /api/maps HTTP/1.1\r\nhOsT: 127.0.0.1:" + std::to_string(port) + "\r\n\r\n");
    expect(catalog, "200", R"(["de_mirage","de_dust2")");
    expect(catalog, "200", "Cache-Control: no-store");
    expect(request(port, "GET / HTTP/1.1\r\nHost: example.invalid\r\n\r\n"), "400", "");
    expect(request(port, "GET / HTTP/1.1\r\nHost: localhost:1\r\n\r\n"), "400", "");
    expect(request(port, "GET / HTTP/1.1\r\nHost: localhost\r\nHost: 127.0.0.1\r\n\r\n"), "400", "");
    expect(request(port, "GET / HTTP/1.1\r\nConnection: close\r\n\r\n"), "400", "");
    expect(request(port, "GET / HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n"), "200", "");
    expect(request(port, "GET /styles.css HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n"), "200", "");
    expect(request(port, "GET /app.js HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n"), "200", "");
    expect(request(port, "GET /api/map HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n"), "404", "");
    expect(request(port, "GET /api/map/image HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n"), "404", "");

    const auto mirage_metadata =
        request(port, "GET /api/map?map=de_mirage HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n");
    expect(mirage_metadata, "200", "\"name\":\"de_mirage\"");
    expect(mirage_metadata, "200", "\"image\":\"maps/de_mirage.svg\"");
    expect(mirage_metadata, "200", "\"positionX\":-3230");
    expect(mirage_metadata, "200", "\"positionY\":1713");
    expect(mirage_metadata, "200", "\"scale\":5");
    const auto mirage_image =
        request(port, "GET /api/map/image?map=de_mirage HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n");
    expect(mirage_image, "200", "<svg");
    require(mirage_image.find("Content-Type: image/svg+xml") != std::string::npos, "built-in SVG MIME type missing");
    expect(mirage_image, "200", "Cache-Control: no-store");

    const auto nuke_metadata =
        request(port, "GET /api/map?map=de_nuke HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n");
    expect(nuke_metadata, "200", "\"positionX\":-3453,\"positionY\":2887,\"scale\":7");

    const auto demo_metadata =
        request(port, "GET /api/map?map=demo_mirage HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n");
    expect(demo_metadata, "200", "\"name\":\"de_mirage\"");
    expect(demo_metadata, "200", "\"positionX\":-3230");
    const auto demo_image =
        request(port, "GET /api/map/image?map=demo_mirage HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n");
    expect(demo_image, "200", "Content-Type: image/svg+xml");
    expect(request(port, "GET /api/map?map=de_unsupported HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n"),
           "404", "");
    expect(
        request(port, "GET /api/map/image?map=de_unsupported HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n"),
        "404", "");
    expect(request(port, "GET /api/map?map=../de_mirage HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n"),
           "404", "");
    expect(request(port,
                   "GET /api/map?map=https://example.invalid/de_mirage HTTP/1.1\r\nHost: localhost\r\n"
                   "Connection: close\r\n\r\n"),
           "404", "");
    expect(request(port, "GET /missing HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n"), "404", "");
    expect(request(port, "POST /api/snapshot HTTP/1.1\r\nHost: localhost\r\nContent-Length: 0\r\n\r\n"), "405", "");
    expect(request(port, "BROKEN\r\n\r\n"), "400", "");
    expect(request(port, "GET / HTTP/1.1\r\nX-Fill: " + std::string(9000, 'x') + "\r\n\r\n"), "413", "");

    const auto stream_fd = connect_client(port);
    require(stream_fd >= 0, "stream connection failed");
    constexpr std::string_view stream_get = "GET /api/stream HTTP/1.1\r\nHost: localhost\r\n\r\n";
    require(::send(stream_fd, stream_get.data(), stream_get.size(), 0) == static_cast<ssize_t>(stream_get.size()),
            "stream request failed");
    const auto read_event = [stream_fd](std::string_view expected) {
        std::string response;
        std::array<char, 4096> buffer{};
        while (response.size() < 16384 && response.find(expected) == std::string::npos) {
            const auto size = ::recv(stream_fd, buffer.data(), buffer.size(), 0);
            require(size > 0, "expected complete SSE event");
            response.append(buffer.data(), static_cast<std::size_t>(size));
        }
        require(response.find(expected) != std::string::npos, "expected SSE event exceeded receive bound");
        return response;
    };
    const auto snapshot_body = snapshot.substr(snapshot.find("\r\n\r\n") + 4);
    const auto stream = read_event("event: radar\ndata: " + snapshot_body + "\n\n");
    expect(stream, "200", "Cache-Control: no-store");
    require(stream.find("text/event-stream") != std::string::npos, "SSE MIME type missing");
    require(stream.find("event: snapshot-age") != std::string::npos, "initial SSE frame age missing");
    require(stream.find("event: map-source\ndata: menu\n\n") != std::string::npos, "initial map report missing");
    expect(post_map(map_payload), "200", "");
    read_event("event: map-source\ndata: map de_dust2\n\n");
    expect(post_map(R"({"auth":{"token":"test-map-token-12345"}})"), "200", "");
    read_event("event: map-source\ndata: menu\n\n");

    auto update = latest;
    update.sequence = 9;
    server.publish(update, "new demo snapshot");
    const auto latest_body = request(port, "GET /api/snapshot HTTP/1.1\r\nHost: localhost\r\n\r\n");
    const auto next_json = latest_body.substr(latest_body.find("\r\n\r\n") + 4);
    read_event("event: radar\ndata: " + next_json + "\n\n");
    ::close(stream_fd);

    radar_snapshot degraded = latest;
    degraded.sequence = 10;
    degraded.source = source_mode::live;
    degraded.degraded = true;
    server.publish(degraded, "partial scan");
    expect(request(port, "GET /api/health HTTP/1.1\r\nHost: localhost\r\n\r\n"), "200",
           R"("live":false,"sequence":10,"status":"partial scan","degraded":true)");

    const auto pending_header = connect_client(port);
    require(pending_header >= 0, "could not start header deadline check");
    constexpr std::string_view partial_request = "GET / HTTP/1.1\r\nHost: localhost\r\n";
    require(::send(pending_header, partial_request.data(), partial_request.size(), 0) ==
                static_cast<ssize_t>(partial_request.size()),
            "could not send partial request");
    char marker{};
    require(::recv(pending_header, &marker, 1, 0) == 0, "incomplete request did not reach the header deadline");
    ::close(pending_header);

    const auto pending_response = connect_client(port);
    require(pending_response >= 0, "could not start shutdown check");
    require(::send(pending_response, partial_request.data(), partial_request.size(), 0) ==
                static_cast<ssize_t>(partial_request.size()),
            "could not start request before shutdown");
    const auto shutdown_start = std::chrono::steady_clock::now();
    server.stop();
    require(std::chrono::steady_clock::now() - shutdown_start < std::chrono::seconds{1},
            "shutdown was delayed by an incomplete request");
    ::close(pending_response);
    require(connect_client(port) < 0, "listener remained open after stop");

    const auto directory = std::filesystem::temp_directory_path() / ("sladar-map-test-" + std::to_string(::getpid()));
    std::filesystem::create_directories(directory);
    const auto fixtures = std::filesystem::path{__FILE__}.parent_path() / "fixtures";
    const auto write_overview = [&](std::string_view file, std::string_view trailing = "") {
        std::ofstream metadata(directory / "overview.json");
        metadata << R"({"name":"de_synthetic","image":")" << file
                 << R"(","positionX":-100.5,"positionY":250,"scale":5.5})" << trailing;
    };
    write_overview("radar.png");
    std::filesystem::copy_file(fixtures / "radar.png", directory / "radar.png");
    radar_server map_server(server_options{.port = 0, .map_directory = directory});
    require(map_server.start(error), error.c_str());
    const auto map_port = map_server.port();
    expect(request(map_port, "GET /api/maps HTTP/1.1\r\nHost: localhost\r\n\r\n"), "200", "\"de_synthetic\"");
    expect(request(map_port, "GET /api/map?map=de_synthetic HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n"),
           "200", "\"positionX\":-100.5");
    const auto image = request(
        map_port, "GET /api/map/image?map=de_synthetic HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n");
    require(image.find("Content-Type: image/png") != std::string::npos, "map image MIME type missing");
    expect(request(map_port, "GET /api/map?map=de_other HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n"),
           "404", "");
    map_server.stop();
    for (const auto filename : {"radar.jpg", "radar.webp"}) {
        write_overview(filename);
        std::filesystem::copy_file(fixtures / filename, directory / filename);
        require(map_server.start(error), error.c_str());
        map_server.stop();
    }
    write_overview("radar.png", "trailing");
    require(!map_server.start(error), "map pack accepted trailing non-JSON data");
    write_overview("radar.png");
    std::filesystem::copy_file(fixtures / "radar.jpg", directory / "radar.png",
                               std::filesystem::copy_options::overwrite_existing);
    require(!map_server.start(error), "PNG pack accepted a JPEG");
    std::filesystem::copy_file(fixtures / "wide.png", directory / "radar.png",
                               std::filesystem::copy_options::overwrite_existing);
    require(!map_server.start(error), "map pack accepted a raster wider than the pixel bound");
    {
        std::ofstream truncated(directory / "radar.png", std::ios::binary);
        truncated.write("\x89PNG\r\n\x1a\n", 8);
    }
    require(!map_server.start(error), "map pack accepted an eight-byte signature as artwork");
    std::filesystem::rename(directory / "radar.png", directory / "artwork.png");
    std::filesystem::create_symlink("artwork.png", directory / "radar.png");
    require(!map_server.start(error) && error == "Cannot read calibrated map image", "symlink map image was opened");

    const auto token_file = directory / "gsi-token";
    {
        std::ofstream token(token_file);
        token << "test-map-token-12345\n";
    }
    radar_server token_server(server_options{.port = 0, .map_directory = {}, .gsi_token_file = token_file});
    token_server.publish(latest, "demo ready");
    require(token_server.start(error), error.c_str());
    port = token_server.port();
    const std::string stream_request = "GET /api/stream HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n";
    std::array<int, 6> open_streams{};
    for (auto& fd : open_streams) {
        fd = connect_client(port);
        require(fd >= 0 && ::send(fd, stream_request.data(), stream_request.size(), 0) ==
                               static_cast<ssize_t>(stream_request.size()),
                "could not start reserved stream");
        std::array<char, 12> status{};
        require(::recv(fd, status.data(), status.size(), MSG_WAITALL) == static_cast<ssize_t>(status.size()) &&
                    std::string_view{status.data(), status.size()} == "HTTP/1.1 200",
                "expected active stream");
    }
    expect(request(port, stream_request), "503", "");
    expect(request(port, "GET /api/health HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n"), "200", "demo ready");
    for (const auto fd : open_streams) {
        ::close(fd);
    }
    expect(post_map(map_payload), "200", "");
    token_server.stop();
    std::filesystem::remove_all(directory);
    std::cout << "server tests passed\n";
}
