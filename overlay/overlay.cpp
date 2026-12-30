// Sladar native overlay shell: frameless, always-on-top ARGB window hosting the
// existing Sladar web UI. All radar data still comes from the loopback HTTP/SSE API.
#include <algorithm>
#include <atomic>
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include <thread>

extern "C" {

using GCallback = void (*)();

struct GdkRGBA {
    float red;
    float green;
    float blue;
    float alpha;
};

int gtk_init_check(int* argc, char*** argv);
void gtk_container_add(void*, void*);
void* gtk_window_new(int type);
void gtk_window_set_title(void*, const char*);
void gtk_window_set_decorated(void*, int);
void gtk_window_set_default_size(void*, int, int);
void gtk_window_move(void*, int, int);
void gtk_window_set_keep_above(void*, int);
void gtk_window_set_skip_taskbar_hint(void*, int);
void gtk_window_set_skip_pager_hint(void*, int);
void gtk_window_fullscreen(void*);
void gtk_widget_set_app_paintable(void*, int);
void* gtk_widget_get_screen(void*);
int gdk_screen_get_width(void*);
int gdk_screen_get_height(void*);
void* gdk_screen_get_rgba_visual(void*);
void gtk_widget_set_visual(void*, void*);
void gtk_widget_realize(void*);
void* gtk_widget_get_window(void*);
unsigned long gdk_x11_window_get_xid(void*);
void gtk_widget_show_all(void*);
void gtk_main();
void gtk_main_quit();

void* webkit_web_view_new();
void webkit_web_view_load_uri(void*, const char*);
void webkit_web_view_set_background_color(void*, const GdkRGBA*);
void* webkit_web_view_get_user_content_manager(void*);
void webkit_user_content_manager_add_script(void*, void*);
void* webkit_user_script_new(const char* source, int injected_frames, int injection_time,
                             const char* const* allow_list, const char* const* match_list);
void webkit_user_script_unref(void*);

unsigned long g_signal_connect_data(void*, const char*, GCallback, void*, void (*)(void*, void*), int);

using Display = void;
using Window = unsigned long;
using Atom = unsigned long;
struct XRectangle {
    short x;
    short y;
    unsigned short width;
    unsigned short height;
};

int XInitThreads();
Display* XOpenDisplay(const char*);
int XCloseDisplay(Display*);
Window XDefaultRootWindow(Display*);
Atom XInternAtom(Display*, const char*, int);
int XChangeProperty(Display*, Window, Atom, Atom, int, int, const unsigned char*, int);
int XGetGeometry(Display*, Window, Window*, int*, int*, unsigned int*, unsigned int*, unsigned int*, unsigned int*);
int XShapeCombineRectangles(Display*, Window, int, int, int, const XRectangle*, int, int, int);
unsigned int XKeysymToKeycode(Display*, unsigned long);
int XGrabKey(Display*, int, unsigned int, Window, int, int, int);
int XNextEvent(Display*, void*);

}  // extern "C"

namespace {

constexpr int gtk_window_toplevel = 0;
constexpr int prop_mode_replace = 0;
constexpr int xa_atom = 4;
constexpr int shape_input = 2;
constexpr int shape_set = 0;
constexpr int unsorted = 0;
constexpr int key_press = 2;
constexpr int grab_mode_async = 1;
constexpr unsigned int toggle_modifiers = 1U | 8U;  // Mod1Mask (Alt) | ShiftMask
constexpr unsigned long xk_s = 0x0073;
constexpr char transparent_script[] = R"js(
(() => {
  try {
    const key = 'sladar.settings.v1';
    const data = JSON.parse(localStorage.getItem(key) || 'null');
    const settings = data && data.version === 1 && data.settings && typeof data.settings === 'object'
      ? data.settings : null;
    if (settings && settings.transparentBackground === true) return;
    if (settings) settings.transparentBackground = true;
    localStorage.setItem(key, JSON.stringify({ version: 1, settings: settings || { transparentBackground: true } }));
  } catch (_) { /* storage is optional */ }
})();
)js";

struct XKeyEventStub {
    int type;
    unsigned long serial;
    int send_event;
    Display* display;
    Window window;
    Window root;
    Window subwindow;
    unsigned long time;
    int x;
    int y;
    int x_root;
    int y_root;
    unsigned int state;
    unsigned int keycode;
    int same_screen;
};

std::atomic<bool> click_through{true};
Window overlay_xid{};

template <typename F>
void connect_signal(void* instance, const char* signal, F handler, void* data = nullptr) {
    g_signal_connect_data(instance, signal,
                          reinterpret_cast<GCallback>(reinterpret_cast<void*>(handler)), data, nullptr, 0);
}

void apply_input_shape(Display* display, bool passthrough) {
    if (overlay_xid == 0) return;
    const XRectangle empty{};
    XRectangle full{};
    if (!passthrough) {
        Window root{};
        int x{}, y{};
        unsigned int border{};
        unsigned int width{}, height{}, depth{};
        if (XGetGeometry(display, overlay_xid, &root, &x, &y, &width, &height, &border, &depth) != 0) {
            full = {0, 0, static_cast<unsigned short>(width), static_cast<unsigned short>(height)};
        }
    }
    XShapeCombineRectangles(display, overlay_xid, shape_input, 0, 0,
                            passthrough ? &empty : &full, passthrough ? 0 : 1, shape_set, unsorted);
}

void set_wm_state(Display* display) {
    const Atom window_type = XInternAtom(display, "_NET_WM_WINDOW_TYPE", 0);
    const Atom dock = XInternAtom(display, "_NET_WM_WINDOW_TYPE_DOCK", 0);
    XChangeProperty(display, overlay_xid, window_type, xa_atom, 32, prop_mode_replace,
                    reinterpret_cast<const unsigned char*>(&dock), 1);

    const Atom state = XInternAtom(display, "_NET_WM_STATE", 0);
    const Atom flags[]{
        XInternAtom(display, "_NET_WM_STATE_ABOVE", 0),
        XInternAtom(display, "_NET_WM_STATE_STICKY", 0),
        XInternAtom(display, "_NET_WM_STATE_SKIP_TASKBAR", 0),
        XInternAtom(display, "_NET_WM_STATE_SKIP_PAGER", 0),
    };
    XChangeProperty(display, overlay_xid, state, xa_atom, 32, prop_mode_replace,
                    reinterpret_cast<const unsigned char*>(flags), 4);
}

int on_draw(void*, void*) {
    // Suppress the GTK theme background; the window itself is fully transparent.
    return 1;
}

void on_size_allocate(void*, void*, void*) {
    Display* display = XOpenDisplay(nullptr);
    if (display) {
        apply_input_shape(display, click_through.load());
        XCloseDisplay(display);
    }
}

void hotkey_loop() {
    Display* display = XOpenDisplay(nullptr);
    if (!display) return;
    const auto keycode = XKeysymToKeycode(display, xk_s);
    if (keycode != 0) {
        XGrabKey(display, static_cast<int>(keycode), toggle_modifiers, XDefaultRootWindow(display),
                 1, grab_mode_async, grab_mode_async);
    }
    alignas(unsigned long) unsigned char raw[192];
    while (true) {
        XNextEvent(display, raw);
        const auto* event = reinterpret_cast<const XKeyEventStub*>(raw);
        if (event->type == key_press && keycode != 0 && event->keycode == keycode) {
            const bool passthrough = !click_through.load();
            click_through.store(passthrough);
            apply_input_shape(display, passthrough);
            std::fprintf(stderr, "Sladar overlay: click-through %s\n", passthrough ? "on" : "off");
        }
    }
    XCloseDisplay(display);
}

bool parse_int(std::string_view text, int& output) {
    const auto result = std::from_chars(text.data(), text.data() + text.size(), output);
    return result.ec == std::errc{} && result.ptr == text.data() + text.size();
}

}  // namespace

int main(int argc, char** argv) {
    std::string url = "http://127.0.0.1:8380/";
    std::string geometry;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--help" || arg == "-h") {
            std::printf("Usage: sladar-overlay [--url URL] [--port PORT] [--geometry WxH+X+Y] "
                        "[--click-through | --no-click-through]\n"
                        "Alt+Shift+S toggles mouse click-through.\n");
            return 0;
        }
        if ((arg == "--url" || arg == "--port" || arg == "--geometry") && i + 1 >= argc) {
            std::fprintf(stderr, "Missing value for %s\n", argv[i]);
            return 1;
        }
        if (arg == "--url") url = argv[++i];
        else if (arg == "--port") url = "http://127.0.0.1:" + std::string(argv[++i]) + "/";
        else if (arg == "--geometry") geometry = argv[++i];
        else if (arg == "--click-through") click_through.store(true);
        else if (arg == "--no-click-through") click_through.store(false);
        else {
            std::fprintf(stderr, "Unknown option: %s\n", argv[i]);
            return 1;
        }
    }

    XInitThreads();
    int dummy_argc = argc;
    if (!gtk_init_check(&dummy_argc, &argv)) {
        std::fprintf(stderr, "Could not open the X11 display (an X11 session with a compositor is required)\n");
        return 1;
    }

    void* window = gtk_window_new(gtk_window_toplevel);
    gtk_window_set_title(window, "Sladar overlay");
    gtk_window_set_decorated(window, 0);
    gtk_window_set_keep_above(window, 1);
    gtk_window_set_skip_taskbar_hint(window, 1);
    gtk_window_set_skip_pager_hint(window, 1);
    gtk_widget_set_app_paintable(window, 1);

    void* screen = gtk_widget_get_screen(window);
    if (void* visual = gdk_screen_get_rgba_visual(screen)) {
        gtk_widget_set_visual(window, visual);
    } else {
        std::fprintf(stderr, "No ARGB visual available; transparent pixels may be opaque\n");
    }

    int window_width = gdk_screen_get_width(screen);
    int window_height = gdk_screen_get_height(screen);
    int x = 0, y = 0;
    if (!geometry.empty()) {
        const std::size_t x_pos = geometry.find('x');
        if (x_pos == std::string::npos || !parse_int(geometry.substr(0, x_pos), window_width)) {
            std::fprintf(stderr, "Invalid --geometry (expected WxH+X+Y)\n");
            return 1;
        }
        std::string rest = geometry.substr(x_pos + 1);
        const std::size_t plus = rest.find('+');
        if (plus == std::string::npos || !parse_int(rest.substr(0, plus), window_height) ||
            !parse_int(rest.substr(plus + 1), x)) {
            std::fprintf(stderr, "Invalid --geometry (expected WxH+X+Y)\n");
            return 1;
        }
        const std::size_t second_plus = rest.find('+', plus + 1);
        if (second_plus == std::string::npos || !parse_int(rest.substr(second_plus + 1), y)) {
            std::fprintf(stderr, "Invalid --geometry (expected WxH+X+Y)\n");
            return 1;
        }
        gtk_window_set_default_size(window, window_width, window_height);
        gtk_window_move(window, x, y);
    } else {
        gtk_window_fullscreen(window);
    }

    connect_signal(window, "draw", &on_draw);
    connect_signal(window, "size-allocate", &on_size_allocate);

    void* view = webkit_web_view_new();
    const GdkRGBA transparent{0.0F, 0.0F, 0.0F, 0.0F};
    webkit_web_view_set_background_color(view, &transparent);

    void* manager = webkit_web_view_get_user_content_manager(view);
    void* script = webkit_user_script_new(transparent_script, 1, 0, nullptr, nullptr);
    webkit_user_content_manager_add_script(manager, script);
    webkit_user_script_unref(script);

    gtk_container_add(window, view);
    gtk_widget_show_all(window);
    gtk_widget_realize(window);

    if (void* gdk_window = gtk_widget_get_window(window)) {
        overlay_xid = gdk_x11_window_get_xid(gdk_window);
        Display* display = XOpenDisplay(nullptr);
        if (display) {
            set_wm_state(display);
            apply_input_shape(display, click_through.load());
            XCloseDisplay(display);
        }
    }
    webkit_web_view_load_uri(view, url.c_str());

    std::thread(&hotkey_loop).detach();
    std::fprintf(stderr, "Sladar overlay loading %s (Alt+Shift+S toggles click-through)\n", url.c_str());
    gtk_main();
    return 0;
}
