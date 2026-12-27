#include "memory.h"
#include "schema.h"
#include "server.h"
#include "source.h"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>

namespace {

volatile std::sig_atomic_t stop_requested = 0;

void request_stop(int) {
    stop_requested = 1;
}

struct configuration {
    bool demo{};
    sladar::server_options server;
    int interval_ms{50};
};

void usage() {
    std::cout << "sladar — read-only external CS2 radar\n\n"
                 "usage: sladar [--demo] [options]\n\n"
                 "  --demo           use deterministic synthetic players on calibrated Mirage artwork\n"
                 "  --port PORT      HTTP port (default: 8380)\n"
                 "  --interval-ms N  snapshot interval, clamped to 25..1000 (default: 50)\n"
                 "  --maps DIR       local map pack containing overview.json and artwork\n"
                 "  --gsi-token-file PATH  read a matching GSI token from a local file\n"
                 "  --gsi-token TOKEN  enable local CS2 map detection with a matching GSI token\n"
                 "  --help           show this help\n\n"
                 "Use Settings > Network sharing on the local page to share the radar while it runs.\n"
                 "Without --demo, sladar automatically discovers and attaches to the exact cs2 process.\n";
}

bool number(std::string_view text, std::uint32_t& output) {
    if (text.empty()) {
        return false;
    }
    const auto result = std::from_chars(text.data(), text.data() + text.size(), output);
    return result.ec == std::errc{} && result.ptr == text.data() + text.size();
}

bool parse_arguments(int argc, char** argv, configuration& output, std::string& error, bool& help) {
    for (int index = 1; index < argc; ++index) {
        const std::string_view argument{argv[index]};
        if (argument == "--help" || argument == "-h") {
            help = true;
            return true;
        }
        if (argument == "--demo") {
            output.demo = true;
            continue;
        }
        if (argument == "--port" || argument == "--interval-ms" || argument == "--maps" || argument == "--gsi-token" ||
            argument == "--gsi-token-file") {
            if (++index >= argc) {
                error = std::string{argument} + " requires a value";
                return false;
            }
            const std::string_view value{argv[index]};
            if (argument == "--port") {
                std::uint32_t port{};
                if (!number(value, port) || port == 0 || port > 65535) {
                    error = "--port must be between 1 and 65535";
                    return false;
                }
                output.server.port = static_cast<std::uint16_t>(port);
            } else if (argument == "--interval-ms") {
                std::uint32_t interval{};
                if (!number(value, interval) || interval == 0) {
                    error = "--interval-ms must be a positive integer";
                    return false;
                }
                output.interval_ms = static_cast<int>(std::clamp<std::uint32_t>(interval, 25, 1000));
            } else if (argument == "--gsi-token-file") {
                output.server.gsi_token_file = std::string{value};
            } else if (argument == "--gsi-token") {
                constexpr std::string_view allowed = "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_-";
                if (value.size() < 16 || value.size() > 128 || value.find_first_not_of(allowed) != value.npos) {
                    error = "--gsi-token must be 16–128 letters, digits, underscores, or hyphens";
                    return false;
                }
                output.server.gsi_token = value;
            } else {
                output.server.map_directory = std::string{value};
            }
            continue;
        }
        error = "Unknown argument: " + std::string{argument};
        return false;
    }
    if (!output.server.gsi_token.empty() && !output.server.gsi_token_file.empty()) {
        error = "Use only one of --gsi-token and --gsi-token-file";
        return false;
    }
    return true;
}

class failed_source final : public sladar::snapshot_source {
public:
    explicit failed_source(std::string error) : error_{std::move(error)} {
    }

    sladar::radar_snapshot capture(std::uint64_t sequence) override {
        sladar::radar_snapshot snapshot;
        snapshot.sequence = sequence;
        snapshot.diagnostic = error_;
        return snapshot;
    }

    [[nodiscard]] std::string status() const override {
        return error_;
    }

private:
    std::string error_;
};

std::shared_ptr<sladar::snapshot_source> create_live_source(std::uint32_t pid, std::string& diagnostic) {
    if (pid == 0) {
        diagnostic = "CS2 process not found: cs2; retrying automatic discovery every 2 seconds";
        return {};
    }
    std::string error;
    auto attached = sladar::attach_process(pid, error);
    if (!attached) {
        diagnostic = error + "; retrying automatic CS2 attachment every 2 seconds";
        return {};
    }
    std::shared_ptr<sladar::process_memory> memory = std::move(attached);
    std::string client_path;
    for (const auto& region : memory->regions()) {
        if (region.path.ends_with("/libclient.so")) {
            if (!client_path.empty() && client_path != region.path) {
                diagnostic = "Multiple libclient.so mappings require manual inspection; retrying every 2 seconds";
                return {};
            }
            client_path = region.path;
        }
    }
    if (client_path.empty()) {
        diagnostic = "libclient.so is not mapped in CS2; retrying automatic attachment every 2 seconds";
        return {};
    }
    sladar::radar_bindings bindings;
    sladar::schema_resolver resolver(memory, client_path);
    if (!resolver.resolve(bindings, error)) {
        diagnostic = error + "; retrying automatic CS2 schema resolution every 2 seconds";
        return {};
    }
    diagnostic.clear();
    return std::make_shared<sladar::live_source>(std::move(memory), bindings, pid);
}

std::shared_ptr<sladar::snapshot_source> discover_source(std::optional<sladar::process_identity>& attached,
                                                         std::string& diagnostic) {
    const auto processes = sladar::find_processes("cs2");
    diagnostic = "CS2 process not found: cs2; retrying automatic discovery every 2 seconds";
    std::shared_ptr<sladar::snapshot_source> selected;
    attached.reset();
    for (const auto& identity : processes) {
        std::string candidate_error;
        auto candidate = create_live_source(identity.pid, candidate_error);
        if (!candidate || sladar::identify_process(identity.pid, "cs2") != identity) {
            if (!selected) {
                diagnostic = candidate_error.empty() ? "CS2 exited during attachment; retrying every 2 seconds"
                                                     : std::move(candidate_error);
            }
            continue;
        }
        if (selected) {
            diagnostic = "Multiple eligible CS2 processes; close extra sessions to select one automatically";
            attached.reset();
            return std::make_shared<failed_source>(diagnostic);
        }
        selected = std::move(candidate);
        attached = identity;
    }
    return selected ? std::move(selected) : std::make_shared<failed_source>(diagnostic);
}

}  // namespace

int main(int argc, char** argv) {
    configuration configuration;
    std::string error;
    bool help = false;
    if (!parse_arguments(argc, argv, configuration, error, help)) {
        std::cerr << error << "\nUse --help for usage.\n";
        return 2;
    }
    if (help) {
        usage();
        return 0;
    }

    const bool use_gsi = !configuration.demo &&
                         (!configuration.server.gsi_token.empty() || !configuration.server.gsi_token_file.empty());
    if (configuration.demo) {
        configuration.server.gsi_token.clear();
        configuration.server.gsi_token_file.clear();
    }
    sladar::radar_server server(configuration.server);
    if (!server.start(error)) {
        std::cerr << error << '\n';
        return 1;
    }
    std::atomic<bool> done{false};
    std::thread collector([&] {
        constexpr auto retry_interval = std::chrono::seconds{2};
        auto next_check = std::chrono::steady_clock::time_point::min();
        std::optional<sladar::process_identity> attached;
        std::shared_ptr<sladar::snapshot_source> source;
        std::string diagnostic;
        if (configuration.demo) {
            source = std::make_shared<sladar::demo_source>();
        }
        std::uint64_t sequence = 1;
        std::string last_status;
        while (!done.load()) {
            const auto started = std::chrono::steady_clock::now();
            if (!configuration.demo && attached && sladar::identify_process(attached->pid, "cs2") != attached) {
                attached.reset();
                next_check = started;
            }
            if (!configuration.demo && !attached && started >= next_check) {
                source = discover_source(attached, diagnostic);
                next_check = std::chrono::steady_clock::now() + retry_interval;
            }
            auto next = source->capture(sequence++);
            if (use_gsi) {
                next.map = server.current_map();
            }
            auto status = next.diagnostic.empty() ? source->status() : next.diagnostic;
            if (status != last_status) {
                std::cout << status << '\n';
                last_status = status;
            }
            server.publish(next, std::move(status));
            std::this_thread::sleep_until(started + std::chrono::milliseconds{configuration.interval_ms});
        }
    });

    std::cout << "Radar: http://127.0.0.1:" << server.port() << '\n';

    std::signal(SIGINT, request_stop);
    std::signal(SIGTERM, request_stop);
    while (!stop_requested) {
        std::this_thread::sleep_for(std::chrono::milliseconds{100});
    }
    done.store(true);
    collector.join();
    server.stop();
    return 0;
}
