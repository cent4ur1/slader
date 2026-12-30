#pragma once

#include "options.h"

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <string>
#include <string_view>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

namespace sladar::overlay {

inline bool make_unix_addr(std::string_view path, sockaddr_un& addr, socklen_t& len) {
    addr = sockaddr_un{};
    if (path.empty() || path.size() >= sizeof(addr.sun_path)) {
        return false;
    }
    addr.sun_family = AF_UNIX;
    std::memcpy(addr.sun_path, path.data(), path.size());
    addr.sun_path[path.size()] = '\0';
    len = static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + path.size() + 1);
    return true;
}

inline bool set_cloexec(int fd) {
    const int flags = fcntl(fd, F_GETFD);
    return flags != -1 && fcntl(fd, F_SETFD, flags | FD_CLOEXEC) != -1;
}

inline bool set_nonblock(int fd) {
    const int flags = fcntl(fd, F_GETFL);
    return flags != -1 && fcntl(fd, F_SETFL, flags | O_NONBLOCK) != -1;
}

inline ssize_t send_nosigpipe(int fd, const void* data, std::size_t size) {
#ifdef MSG_NOSIGNAL
    return send(fd, data, size, MSG_NOSIGNAL);
#else
    return send(fd, data, size, 0);
#endif
}

inline void disable_sigpipe_on_socket(int fd) {
#ifdef SO_NOSIGPIPE
    const int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#else
    (void)fd;
#endif
}

inline void set_socket_timeout(int fd, int timeout_ms) {
    timeval tv{};
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
}

inline bool send_remote_command(const std::string& path, remote_command cmd, std::string& error) {
    const char* wire = command_wire_name(cmd);
    if (!wire || wire[0] == '\0') {
        error = "Invalid remote command";
        return false;
    }

    sockaddr_un addr{};
    socklen_t addr_len{};
    if (!make_unix_addr(path, addr, addr_len)) {
        error = "Control socket path is too long: " + path;
        return false;
    }

    const int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) {
        error = "Could not create Unix socket: " + std::string{std::strerror(errno)};
        return false;
    }
    set_cloexec(fd);
    disable_sigpipe_on_socket(fd);
    set_socket_timeout(fd, 500);

    if (connect(fd, reinterpret_cast<const sockaddr*>(&addr), addr_len) != 0) {
        const int err = errno;
        close(fd);
        error = "Could not connect to sladar-overlay at " + path + " (" + std::strerror(err) + ")";
        return false;
    }

    const std::string line = std::string{wire} + "\n";
    const ssize_t written = send_nosigpipe(fd, line.data(), line.size());
    if (written != static_cast<ssize_t>(line.size())) {
        close(fd);
        error = "Failed to send command to sladar-overlay";
        return false;
    }

    char reply[64]{};
    const ssize_t read_bytes = recv(fd, reply, sizeof(reply) - 1, 0);
    close(fd);
    if (read_bytes <= 0) {
        error = "No response from sladar-overlay";
        return false;
    }
    const std::string_view response{reply, static_cast<std::size_t>(read_bytes)};
    if (!response.starts_with("ok")) {
        error = "sladar-overlay rejected command: " + std::string{response};
        return false;
    }
    return true;
}

class control_server {
public:
    control_server() = default;
    control_server(const control_server&) = delete;
    control_server& operator=(const control_server&) = delete;

    ~control_server() {
        stop();
    }

    bool start(const std::string& path, std::string& error) {
        stop();

        sockaddr_un addr{};
        socklen_t addr_len{};
        if (!make_unix_addr(path, addr, addr_len)) {
            error = "Control socket path is too long: " + path;
            return false;
        }

        // Check if an active instance is already listening before removing a stale socket file.
        const int probe = socket(AF_UNIX, SOCK_STREAM, 0);
        if (probe >= 0) {
            set_cloexec(probe);
            set_socket_timeout(probe, 100);
            if (connect(probe, reinterpret_cast<const sockaddr*>(&addr), addr_len) == 0) {
                close(probe);
                error = "Control socket " + path +
                        " is already in use by another sladar-overlay instance (pass --socket to isolate)";
                return false;
            }
            const int probe_errno = errno;
            close(probe);
            if (probe_errno == ECONNREFUSED) {
                unlink(path.c_str());
            } else if (probe_errno != ENOENT) {
                error = "Cannot reuse control socket " + path + " (" + std::strerror(probe_errno) + ")";
                return false;
            }
        }

        const int fd = socket(AF_UNIX, SOCK_STREAM, 0);
        if (fd < 0) {
            error = "Could not create control socket: " + std::string{std::strerror(errno)};
            return false;
        }
        set_cloexec(fd);
        set_nonblock(fd);

        const mode_t previous_umask = umask(0077);
        const int bound = bind(fd, reinterpret_cast<const sockaddr*>(&addr), addr_len);
        const int bind_errno = errno;
        umask(previous_umask);
        if (bound != 0) {
            close(fd);
            error = "Could not bind control socket " + path + " (" + std::strerror(bind_errno) + ")";
            return false;
        }
        chmod(path.c_str(), 0600);

        if (listen(fd, 4) != 0) {
            const int listen_errno = errno;
            close(fd);
            unlink(path.c_str());
            error = "Could not listen on control socket " + path + " (" + std::strerror(listen_errno) + ")";
            return false;
        }

        fd_ = fd;
        path_ = path;
        owns_socket_ = true;
        return true;
    }

    [[nodiscard]] int fd() const {
        return fd_;
    }

    [[nodiscard]] const std::string& path() const {
        return path_;
    }

    bool accept_one(remote_command& command_out) {
        command_out = remote_command::none;
        if (fd_ < 0) {
            return false;
        }
        const int client = accept(fd_, nullptr, nullptr);
        if (client < 0) {
            return false;
        }
        set_cloexec(client);
        disable_sigpipe_on_socket(client);
        set_socket_timeout(client, 100);

        char buffer[64]{};
        const ssize_t count = recv(client, buffer, sizeof(buffer) - 1, 0);
        if (count > 0) {
            command_out = parse_command_wire_name(std::string_view{buffer, static_cast<std::size_t>(count)});
            const char* reply = command_out != remote_command::none ? "ok\n" : "err\n";
            const auto ignored = send_nosigpipe(client, reply, std::strlen(reply));
            (void)ignored;
        }
        close(client);
        return true;
    }

    void stop() {
        if (fd_ >= 0) {
            close(fd_);
            fd_ = -1;
        }
        if (owns_socket_ && !path_.empty()) {
            unlink(path_.c_str());
            owns_socket_ = false;
        }
        path_.clear();
    }

private:
    int fd_{-1};
    std::string path_;
    bool owns_socket_{false};
};

}  // namespace sladar::overlay
