#pragma once

#include "options.h"
#include "runtime_libs.h"

#include <algorithm>

namespace sladar::overlay {

inline constexpr int layer_shell_layer_overlay = 3;
inline constexpr int layer_shell_edge_left = 0;
inline constexpr int layer_shell_edge_right = 1;
inline constexpr int layer_shell_edge_top = 2;
inline constexpr int layer_shell_edge_bottom = 3;
inline constexpr int layer_shell_keyboard_none = 0;
inline constexpr int layer_shell_keyboard_on_demand = 2;

inline void wayland_layer_apply_geometry(const runtime_libs& libs, void* window, void* monitor, bool fullscreen,
                                         const geometry_spec& geom) {
    if (!window || !libs.gtk_layer_set_anchor || !libs.gtk_layer_set_margin || !libs.gtk_layer_set_exclusive_zone) {
        return;
    }
    if (monitor && libs.gtk_layer_set_monitor) {
        libs.gtk_layer_set_monitor(window, monitor);
    }
    if (fullscreen) {
        libs.gtk_layer_set_anchor(window, layer_shell_edge_left, 1);
        libs.gtk_layer_set_anchor(window, layer_shell_edge_right, 1);
        libs.gtk_layer_set_anchor(window, layer_shell_edge_top, 1);
        libs.gtk_layer_set_anchor(window, layer_shell_edge_bottom, 1);
        libs.gtk_layer_set_margin(window, layer_shell_edge_left, 0);
        libs.gtk_layer_set_margin(window, layer_shell_edge_right, 0);
        libs.gtk_layer_set_margin(window, layer_shell_edge_top, 0);
        libs.gtk_layer_set_margin(window, layer_shell_edge_bottom, 0);
        libs.gtk_layer_set_exclusive_zone(window, -1);
        libs.gtk_widget_set_size_request(window, -1, -1);
    } else {
        libs.gtk_layer_set_anchor(window, layer_shell_edge_left, 1);
        libs.gtk_layer_set_anchor(window, layer_shell_edge_top, 1);
        libs.gtk_layer_set_anchor(window, layer_shell_edge_right, 0);
        libs.gtk_layer_set_anchor(window, layer_shell_edge_bottom, 0);
        libs.gtk_layer_set_margin(window, layer_shell_edge_left, std::max(0, geom.x));
        libs.gtk_layer_set_margin(window, layer_shell_edge_top, std::max(0, geom.y));
        libs.gtk_layer_set_margin(window, layer_shell_edge_right, 0);
        libs.gtk_layer_set_margin(window, layer_shell_edge_bottom, 0);
        libs.gtk_layer_set_exclusive_zone(window, 0);
        const int w = std::max(min_window_width, geom.width);
        const int h = std::max(min_window_height, geom.height);
        libs.gtk_widget_set_size_request(window, w, h);
        libs.gtk_window_resize(window, w, h);
    }
}

inline void wayland_layer_set_interactive(const runtime_libs& libs, void* window, bool interactive) {
    if (!window) {
        return;
    }
    if (libs.gtk_layer_set_keyboard_mode) {
        libs.gtk_layer_set_keyboard_mode(window, interactive ? layer_shell_keyboard_on_demand
                                                             : layer_shell_keyboard_none);
    } else if (libs.gtk_layer_set_keyboard_interactivity) {
        libs.gtk_layer_set_keyboard_interactivity(window, interactive ? 1 : 0);
    }
}

// Must be called BEFORE gtk_widget_realize(window).
inline void wayland_layer_init_window(const runtime_libs& libs, void* window, void* monitor, bool fullscreen,
                                      const geometry_spec& geom, bool interactive) {
    libs.gtk_layer_init_for_window(window);
    libs.gtk_layer_set_layer(window, layer_shell_layer_overlay);
    libs.gtk_layer_set_namespace(window, "sladar-overlay");
    wayland_layer_apply_geometry(libs, window, monitor, fullscreen, geom);
    wayland_layer_set_interactive(libs, window, interactive);
}

}  // namespace sladar::overlay
