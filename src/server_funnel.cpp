#include "server_funnel.h"

#include "input_json.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <fcntl.h>
#include <string_view>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

namespace sladar {
namespace {

constexpr std::size_t output_limit = 65536;

bool uses_https_port(const input_json::value& config) {
    const auto* tcp = config.member("TCP");
    if (tcp && tcp->member("443"))
        return true;
    for (const auto field : {"Web", "AllowFunnel"}) {
        const auto* ports = config.member(field);
        if (ports &&
            std::ranges::any_of(ports->members, [](const auto& entry) { return entry.first.ends_with(":443"); }))
            return true;
    }
    return false;
}

std::string ready_host(std::string_view output) {
    constexpr std::string_view banner = "Available on the internet:";
    const auto ready = output.find(banner);
    if (ready == output.npos)
        return {};
    output.remove_prefix(ready + banner.size());
    const auto first = output.find_first_not_of(" \r\n\t");
    if (first == output.npos)
        return {};
    output.remove_prefix(first);
    const auto end = output.find_first_of("\r\n");
    if (end == output.npos || !output.starts_with("https://"))
        return {};
    auto host = output.substr(8, end - 8);
    if (host.ends_with('/'))
        host.remove_suffix(1);
    if (host.empty() || host.size() > 253 || !host.ends_with(".ts.net") ||
        host.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-.") != host.npos)
        return {};
    return std::string{host};
}

std::string launch_error(std::string_view output) {
    const auto has = [output](std::string_view value) { return output.find(value) != output.npos; };
    if (has("Access denied") || has("access denied") || has("--operator") || has("permission denied"))
        return "Tailscale must allow this Linux user to manage Funnel. Set the Tailscale operator, then retry.";
    if (has("not logged in") || has("not running") || has("is stopped") || has("tailscaled.sock") ||
        has("local tailscaled") || has("NeedsLogin"))
        return "Tailscale is disconnected. Start tailscaled and sign in on this computer.";
    if (has("funnel") || has("Funnel") || has("HTTPS"))
        return "Tailscale could not start Funnel. Enable HTTPS and Funnel for this device in your tailnet settings.";
    return "Tailscale could not start Funnel. Check the Tailscale service and CLI version, then retry.";
}

}  // namespace

std::string funnel_session::find_cli() {
    const char* path = std::getenv("PATH");
    std::string_view remaining = path ? path : "";
    while (!remaining.empty()) {
        const auto separator = remaining.find(':');
        const auto directory = remaining.substr(0, separator);
        if (directory.starts_with('/')) {
            const auto candidate = std::string{directory} + "/tailscale";
            struct stat info{};
            if (::stat(candidate.c_str(), &info) == 0 && S_ISREG(info.st_mode) &&
                ::access(candidate.c_str(), X_OK) == 0)
                return candidate;
        }
        if (separator == remaining.npos)
            break;
        remaining.remove_prefix(separator + 1);
    }
    return {};
}

void funnel_session::queue(std::uint16_t port) {
    port_ = port;
    error_.clear();
    state_ = state::queued;
}

void funnel_session::launch(state next, const std::array<const char*, 3>& args) {
    const auto binary = find_cli();
    if (binary.empty()) {
        fail("Tailscale was not found. Install it and start tailscaled to use Funnel.");
        return;
    }
    const int input = ::open("/dev/null", O_RDONLY | O_CLOEXEC);
    int output[2];
    if (input < 0 || ::pipe2(output, O_CLOEXEC) != 0) {
        if (input >= 0)
            ::close(input);
        fail("Could not create the Tailscale process pipes.");
        return;
    }
    std::array<char*, 5> argv{};
    argv[0] = const_cast<char*>(binary.c_str());
    std::transform(args.begin(), args.end(), argv.begin() + 1, [](const char* arg) { return const_cast<char*>(arg); });
    const auto parent = ::getpid();
    child_ = ::fork();
    if (child_ == 0) {
        // Terminating the Sladar process also closes the daemon's foreground session.
        if (::prctl(PR_SET_PDEATHSIG, SIGKILL, 0L, 0L, 0L) != 0 || ::getppid() != parent ||
            ::dup2(input, STDIN_FILENO) < 0 || ::dup2(output[1], STDOUT_FILENO) < 0 ||
            ::dup2(output[1], STDERR_FILENO) < 0 || ::fcntl(STDIN_FILENO, F_SETFD, 0) < 0 ||
            ::fcntl(STDOUT_FILENO, F_SETFD, 0) < 0 || ::fcntl(STDERR_FILENO, F_SETFD, 0) < 0)
            ::_exit(126);
        ::execve(binary.c_str(), argv.data(), environ);
        ::_exit(126);
    }
    ::close(input);
    ::close(output[1]);
    output_fd_ = output[0];
    if (child_ < 0 || ::fcntl(output_fd_, F_SETFL, O_NONBLOCK) < 0) {
        fail("Could not launch the Tailscale CLI.");
        return;
    }
    output_.clear();
    state_ = next;
    deadline_ = std::chrono::steady_clock::now() + std::chrono::seconds{12};
}

void funnel_session::stop() {
    if (child_ > 0) {
        ::kill(child_, SIGKILL);
        while (::waitpid(child_, nullptr, 0) < 0 && errno == EINTR) {
        }
        child_ = -1;
    }
    if (output_fd_ >= 0) {
        ::close(output_fd_);
        output_fd_ = -1;
    }
    state_ = state::off;
    output_.clear();
    host_.clear();
    error_.clear();
}

void funnel_session::fail(std::string error) {
    stop();
    error_ = std::move(error);
}

void funnel_session::finish_check(bool success) {
    if (!success) {
        fail(launch_error(output_));
        return;
    }
    const std::string_view output{output_};
    const auto first = output.find_first_not_of(" \r\n\t");
    const auto last = output.find_last_not_of(" \r\n\t");
    const bool empty_serve_config =
        state_ == state::checking_port && first != output.npos && output.substr(first, last - first + 1) == "null";
    const auto config = input_json::reader{empty_serve_config ? std::string_view{"{}"} : output}.object();
    if (!config) {
        fail("Could not read Tailscale configuration. Update Tailscale and try again.");
        return;
    }
    if (state_ == state::checking) {
        const auto* backend = config->string("BackendState");
        if (backend && *backend == "NeedsMachineAuth") {
            fail("Approve this device in the Tailscale admin console, then retry.");
            return;
        }
        if (!backend || *backend != "Running") {
            fail("Tailscale is disconnected. Start tailscaled and sign in on this computer.");
            return;
        }
        // Require these capabilities before invoking the CLI's interactive setup flow.
        const auto* self = config->member("Self");
        const auto* capabilities = self ? self->member("CapMap") : nullptr;
        if (!capabilities || !capabilities->member("https")) {
            fail("Enable HTTPS certificates in your Tailscale DNS settings, then retry.");
            return;
        }
        if (!capabilities->member("funnel")) {
            fail("Enable Funnel for this device in your Tailscale access controls, then retry.");
            return;
        }
        launch(state::checking_port, {"serve", "status", "--json"});
        return;
    }
    const auto* foreground = config->member("Foreground");
    if (uses_https_port(*config) || (foreground && std::ranges::any_of(foreground->members, [](const auto& entry) {
                                         return uses_https_port(entry.second);
                                     }))) {
        fail(
            "Tailscale Serve or Funnel already uses HTTPS port 443. Stop that sharing session before starting Sladar.");
        return;
    }
    const auto target = "http://127.0.0.1:" + std::to_string(port_);
    launch(state::starting, {"funnel", "--bg=false", target.c_str()});
}

void funnel_session::advance() {
    if (state_ == state::off)
        return;
    if (state_ == state::queued) {
        launch(state::checking, {"status", "--json", "--peers=false"});
        return;
    }

    std::array<char, 4096> buffer;
    bool output_closed = false;
    for (std::size_t total = 0; total < output_limit;) {
        const auto size = ::read(output_fd_, buffer.data(), buffer.size());
        if (size <= 0) {
            output_closed = size == 0;
            break;
        }
        total += static_cast<std::size_t>(size);
        if (state_ == state::active)
            continue;
        if (output_.size() + size > output_limit) {
            fail("Tailscale produced too much output. Check its configuration and retry.");
            return;
        }
        output_.append(buffer.data(), static_cast<std::size_t>(size));
    }

    int status{};
    // Read through EOF before reaping, including bytes written just before exit.
    const auto exited = output_closed ? ::waitpid(child_, &status, WNOHANG) : 0;
    if (exited == child_ || (exited < 0 && errno != EINTR)) {
        child_ = -1;
        ::close(output_fd_);
        output_fd_ = -1;
        if (state_ == state::checking || state_ == state::checking_port)
            finish_check(exited > 0 && WIFEXITED(status) && WEXITSTATUS(status) == 0);
        else if (state_ == state::active)
            fail("The Tailscale Funnel session ended. Check Tailscale and try again.");
        else
            fail(launch_error(output_));
        return;
    }
    if (state_ == state::starting) {
        host_ = ready_host(output_);
        if (!host_.empty()) {
            state_ = state::active;
            output_.clear();
        }
    }
    if (state_ != state::active && std::chrono::steady_clock::now() >= deadline_)
        fail("Tailscale setup timed out. Check sign-in, HTTPS, and Funnel permissions in your tailnet.");
}

}  // namespace sladar
