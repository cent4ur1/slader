#pragma once

#include "options.h"
#include "runtime_libs.h"

#include <atomic>
#include <cerrno>
#include <chrono>
#include <fcntl.h>
#include <poll.h>
#include <string>
#include <thread>
#include <unistd.h>

namespace sladar::overlay {

inline constexpr int x11_prop_mode_replace = 0;
inline constexpr Atom x11_xa_atom = 4;
inline constexpr int x11_shape_input = 2;
inline constexpr int x11_shape_set = 0;
inline constexpr int x11_shape_unsorted = 0;
inline constexpr int x11_key_press = 2;
inline constexpr int x11_client_message = 33;
inline constexpr int x11_grab_mode_async = 1;
inline constexpr long x11_substructure_notify_mask = 1L << 19;
inline constexpr long x11_substructure_redirect_mask = 1L << 20;
inline constexpr long x11_net_wm_state_add = 1;
inline constexpr auto x11_hotkey_debounce = std::chrono::milliseconds{150};

inline constexpr unsigned int x11_lock_mask_permutations[]{
    0U,
    lock_mask,
    mod2_mask,
    lock_mask | mod2_mask,
};

struct x11_atoms {
    Atom wm_state{0};
    Atom above{0};
    Atom sticky{0};
    Atom skip_taskbar{0};
    Atom skip_pager{0};
    Atom fullscreen{0};
};

class scoped_gdk_x11_error_trap {
public:
    scoped_gdk_x11_error_trap(const runtime_libs& libs, void* gdk_display)
        : libs_{libs}, gdk_display_{gdk_display} {
        if (gdk_display_ && libs_.gdk_x11_display_error_trap_push && libs_.gdk_x11_display_error_trap_pop_ignored) {
            libs_.gdk_x11_display_error_trap_push(gdk_display_);
            active_ = true;
        }
    }

    ~scoped_gdk_x11_error_trap() {
        if (active_) {
            libs_.gdk_x11_display_error_trap_pop_ignored(gdk_display_);
        }
    }

    scoped_gdk_x11_error_trap(const scoped_gdk_x11_error_trap&) = delete;
    scoped_gdk_x11_error_trap& operator=(const scoped_gdk_x11_error_trap&) = delete;

private:
    const runtime_libs& libs_;
    void* gdk_display_{nullptr};
    bool active_{false};
};

inline void x11_init_atoms(const runtime_libs& libs, void* gdk_display, Display* xdisplay, x11_atoms& atoms) {
    if (!xdisplay || !libs.XInternAtom) {
        return;
    }
    scoped_gdk_x11_error_trap trap(libs, gdk_display);
    atoms.wm_state = libs.XInternAtom(xdisplay, "_NET_WM_STATE", 0);
    atoms.above = libs.XInternAtom(xdisplay, "_NET_WM_STATE_ABOVE", 0);
    atoms.sticky = libs.XInternAtom(xdisplay, "_NET_WM_STATE_STICKY", 0);
    atoms.skip_taskbar = libs.XInternAtom(xdisplay, "_NET_WM_STATE_SKIP_TASKBAR", 0);
    atoms.skip_pager = libs.XInternAtom(xdisplay, "_NET_WM_STATE_SKIP_PAGER", 0);
    atoms.fullscreen = libs.XInternAtom(xdisplay, "_NET_WM_STATE_FULLSCREEN", 0);
}

inline void x11_set_premap_wm_state(const runtime_libs& libs, void* gdk_display, Display* xdisplay, Window xid,
                                    const x11_atoms& atoms, bool fullscreen) {
    if (!xdisplay || xid == 0 || atoms.wm_state == 0 || !libs.XChangeProperty || !libs.XFlush) {
        return;
    }
    scoped_gdk_x11_error_trap trap(libs, gdk_display);
    Atom flags[5]{
        atoms.above,
        atoms.sticky,
        atoms.skip_taskbar,
        atoms.skip_pager,
        0,
    };
    int count = 4;
    if (fullscreen && atoms.fullscreen != 0) {
        flags[count++] = atoms.fullscreen;
    }
    libs.XChangeProperty(xdisplay, xid, atoms.wm_state, x11_xa_atom, 32, x11_prop_mode_replace,
                         reinterpret_cast<const unsigned char*>(flags), count);
    libs.XFlush(xdisplay);
}

inline void x11_assert_above_stacking(const runtime_libs& libs, void* gdk_display, Display* xdisplay, Window xid,
                                      const x11_atoms& atoms) {
    if (!xdisplay || xid == 0 || atoms.wm_state == 0 || !libs.XDefaultRootWindow || !libs.XSendEvent ||
        !libs.XRaiseWindow || !libs.XFlush) {
        return;
    }
    scoped_gdk_x11_error_trap trap(libs, gdk_display);
    const Window root = libs.XDefaultRootWindow(xdisplay);

    x_event_buffer event{};
    event.xclient.type = x11_client_message;
    event.xclient.window = xid;
    event.xclient.message_type = atoms.wm_state;
    event.xclient.format = 32;
    event.xclient.data.l[0] = x11_net_wm_state_add;
    event.xclient.data.l[1] = static_cast<long>(atoms.above);
    event.xclient.data.l[2] = static_cast<long>(atoms.sticky);
    event.xclient.data.l[3] = 1;
    libs.XSendEvent(xdisplay, root, 0, x11_substructure_redirect_mask | x11_substructure_notify_mask, &event);
    libs.XRaiseWindow(xdisplay, xid);
    libs.XFlush(xdisplay);
}

inline void x11_apply_xshape_input(const runtime_libs& libs, void* gdk_display, Display* xdisplay, Window xid,
                                   bool xshape_available, bool click_through) {
    if (!xdisplay || xid == 0 || !xshape_available || !libs.XFlush) {
        return;
    }
    scoped_gdk_x11_error_trap trap(libs, gdk_display);
    if (click_through) {
        if (libs.XShapeCombineRectangles) {
            const XRectangle empty{};
            libs.XShapeCombineRectangles(xdisplay, xid, x11_shape_input, 0, 0, &empty, 0, x11_shape_set,
                                         x11_shape_unsorted);
            libs.XFlush(xdisplay);
        }
    } else if (libs.XShapeCombineMask) {
        libs.XShapeCombineMask(xdisplay, xid, x11_shape_input, 0, 0, 0, x11_shape_set);
        libs.XFlush(xdisplay);
    }
}

namespace detail {

inline std::atomic<int> x11_grab_error_code{0};

inline int x11_grab_error_handler(Display*, XErrorEvent* event) {
    if (event) {
        x11_grab_error_code.store(event->error_code);
    }
    return 0;
}

inline bool configure_wakeup_fd(int fd) {
    const int fd_flags = fcntl(fd, F_GETFD);
    if (fd_flags == -1 || fcntl(fd, F_SETFD, fd_flags | FD_CLOEXEC) == -1) {
        return false;
    }
    const int status_flags = fcntl(fd, F_GETFL);
    return status_flags != -1 && fcntl(fd, F_SETFL, status_flags | O_NONBLOCK) != -1;
}

}  // namespace detail

class x11_hotkey_listener {
public:
    x11_hotkey_listener() = default;
    x11_hotkey_listener(const x11_hotkey_listener&) = delete;
    x11_hotkey_listener& operator=(const x11_hotkey_listener&) = delete;

    ~x11_hotkey_listener() {
        stop();
    }

    bool start(const runtime_libs& libs, const hotkey_spec& spec, GSourceFunc on_trigger, void* user_data,
               std::string& diagnostic) {
        libs_ = &libs;
        spec_ = spec;
        on_trigger_ = on_trigger;
        user_data_ = user_data;

        if (!libs.XOpenDisplay || !libs.XCloseDisplay || !libs.XDefaultRootWindow || !libs.XConnectionNumber ||
            !libs.XPending || !libs.XNextEvent || !libs.XFlush || !libs.XSync || !libs.XStringToKeysym ||
            !libs.XKeysymToKeycode || !libs.XGrabKey || !libs.XUngrabKey || !libs.XSetErrorHandler ||
            !libs.XGetErrorText || !libs.g_idle_add) {
            diagnostic = "X11 hotkey symbols are unavailable";
            return false;
        }

        if (pipe(wakeup_pipe_) != 0) {
            diagnostic = "could not create hotkey wakeup pipe";
            return false;
        }
        if (!detail::configure_wakeup_fd(wakeup_pipe_[0]) || !detail::configure_wakeup_fd(wakeup_pipe_[1])) {
            close_pipes();
            diagnostic = "could not configure hotkey wakeup pipe";
            return false;
        }

        display_ = libs_->XOpenDisplay(nullptr);
        if (!display_) {
            close_pipes();
            diagnostic = "could not open X11 display for global hotkey";
            return false;
        }

        const KeySym keysym = libs_->XStringToKeysym(spec_.key.c_str());
        if (keysym == 0) {
            diagnostic = "unknown X11 keysym '" + spec_.key + "' for --hotkey " + spec_.label;
            cleanup_x11();
            close_pipes();
            return false;
        }
        keycode_ = libs_->XKeysymToKeycode(display_, keysym);
        if (keycode_ == 0) {
            diagnostic = "current keyboard layout has no keycode for '" + spec_.key + "'";
            cleanup_x11();
            close_pipes();
            return false;
        }

        root_ = libs_->XDefaultRootWindow(display_);
        detail::x11_grab_error_code.store(0);
        const XErrorHandler previous = libs_->XSetErrorHandler(&detail::x11_grab_error_handler);
        for (unsigned int extra : x11_lock_mask_permutations) {
            libs_->XGrabKey(display_, static_cast<int>(keycode_), spec_.modifiers | extra, root_, 1,
                            x11_grab_mode_async, x11_grab_mode_async);
        }
        libs_->XSync(display_, 0);
        libs_->XSetErrorHandler(previous);

        const int error_code = detail::x11_grab_error_code.load();
        if (error_code != 0) {
            char buffer[128]{};
            libs_->XGetErrorText(display_, error_code, buffer, static_cast<int>(sizeof(buffer)));
            grabbed_ = true;
            ungrab_keys();
            diagnostic = "could not grab global hotkey " + spec_.label + " (" + std::string{buffer} +
                         "); another application may have grabbed it — try --hotkey";
            cleanup_x11();
            close_pipes();
            return false;
        }

        grabbed_ = true;
        stop_requested_.store(false);
        thread_ = std::thread(&x11_hotkey_listener::run, this);
        return true;
    }

    void stop() {
        stop_requested_.store(true);
        if (wakeup_pipe_[1] >= 0) {
            const char byte = 1;
            const auto ignored = write(wakeup_pipe_[1], &byte, 1);
            (void)ignored;
        }
        if (thread_.joinable()) {
            thread_.join();
        }
        cleanup_x11();
        close_pipes();
    }

private:
    void ungrab_keys() {
        if (!libs_ || !display_ || !grabbed_ || keycode_ == 0) {
            return;
        }
        for (unsigned int extra : x11_lock_mask_permutations) {
            libs_->XUngrabKey(display_, static_cast<int>(keycode_), spec_.modifiers | extra, root_);
        }
        libs_->XFlush(display_);
        grabbed_ = false;
    }

    void cleanup_x11() {
        if (libs_ && display_) {
            ungrab_keys();
            libs_->XCloseDisplay(display_);
            display_ = nullptr;
        }
    }

    void close_pipes() {
        for (int& fd : wakeup_pipe_) {
            if (fd >= 0) {
                close(fd);
                fd = -1;
            }
        }
    }

    void run() {
        const int x_fd = libs_->XConnectionNumber(display_);
        auto last_trigger = std::chrono::steady_clock::time_point::min();

        while (!stop_requested_.load()) {
            while (!stop_requested_.load() && libs_->XPending(display_) > 0) {
                x_event_buffer event{};
                libs_->XNextEvent(display_, &event);
                if (event.type != x11_key_press) {
                    continue;
                }
                constexpr unsigned int tracked_modifiers = shift_mask | control_mask | mod1_mask | mod4_mask;
                const unsigned int mods = event.xkey.state & tracked_modifiers;
                if (event.xkey.keycode != static_cast<unsigned int>(keycode_) || mods != spec_.modifiers) {
                    continue;
                }
                const auto now = std::chrono::steady_clock::now();
                if (now - last_trigger < x11_hotkey_debounce) {
                    continue;
                }
                last_trigger = now;
                libs_->g_idle_add(on_trigger_, user_data_);
            }
            if (stop_requested_.load()) {
                break;
            }
            pollfd fds[2]{
                {x_fd, POLLIN, 0},
                {wakeup_pipe_[0], POLLIN, 0},
            };
            const int ready = poll(fds, 2, -1);
            if (ready < 0) {
                if (errno == EINTR) {
                    continue;
                }
                break;
            }
            if ((fds[1].revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
                break;
            }
            if ((fds[0].revents & (POLLERR | POLLHUP | POLLNVAL)) != 0) {
                break;
            }
        }
    }

    const runtime_libs* libs_{nullptr};
    hotkey_spec spec_;
    GSourceFunc on_trigger_{nullptr};
    void* user_data_{nullptr};
    Display* display_{nullptr};
    Window root_{0};
    KeyCode keycode_{0};
    bool grabbed_{false};
    int wakeup_pipe_[2]{-1, -1};
    std::atomic<bool> stop_requested_{false};
    std::thread thread_;
};

}  // namespace sladar::overlay
