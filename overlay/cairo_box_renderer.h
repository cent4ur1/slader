#pragma once

#include "model.h"
#include "render_config.h"
#include "runtime_libs.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace sladar::overlay {

inline constexpr double box_eye_height = 64.0;
inline constexpr double box_height = 72.0;
inline constexpr double box_half_width = 16.0;
inline constexpr double box_near_plane = 8.0;
inline constexpr double source_units_to_meters = 0.0254;
inline constexpr double pi_value = 3.14159265358979323846;

inline constexpr int cairo_operator_over = 2;
inline constexpr int cairo_line_join_round = 1;
inline constexpr int cairo_font_slant_normal = 0;
inline constexpr int cairo_font_weight_bold = 1;

struct box_camera_frame {
    double origin_x{};
    double origin_y{};
    double origin_z{};
    double forward_x{};
    double forward_y{};
    double forward_z{};
    double right_x{};
    double right_y{};
    double right_z{};
    double up_x{};
    double up_y{};
    double up_z{};
    double focal{};
};

struct projected_enemy_box {
    const player_snapshot* player{nullptr};
    double depth{};
    double distance_m{};
    double left{};
    double top{};
    double right{};
    double bottom{};
};

// Smooth healthbar gradient: 100% -> vivid green, 50% -> yellow, 1% -> vivid red.
inline rgba_color health_gradient_rgba(int hp, std::uint8_t alpha = 255) noexcept {
    const int clamped = std::clamp(hp, 1, 100);
    const double t = static_cast<double>(clamped - 1) / 99.0;
    double r = 0.0;
    double g = 0.0;
    double b = 0.0;
    if (t >= 0.5) {
        const double k = (t - 0.5) * 2.0;
        r = 242.0 + (46.0 - 242.0) * k;
        g = 215.0 + (230.0 - 215.0) * k;
        b = 79.0 + (107.0 - 79.0) * k;
    } else {
        const double k = t * 2.0;
        r = 255.0 + (242.0 - 255.0) * k;
        g = 59.0 + (215.0 - 59.0) * k;
        b = 59.0 + (79.0 - 59.0) * k;
    }
    return rgba_color{
        static_cast<std::uint8_t>(std::clamp<long>(std::lround(r), 0L, 255L)),
        static_cast<std::uint8_t>(std::clamp<long>(std::lround(g), 0L, 255L)),
        static_cast<std::uint8_t>(std::clamp<long>(std::lround(b), 0L, 255L)),
        alpha,
    };
}

inline const player_snapshot* find_local_player(const radar_snapshot& snapshot) noexcept {
    for (const auto& player : snapshot.players) {
        if (player.local) {
            return &player;
        }
    }
    return nullptr;
}

inline bool is_enemy_player(const radar_snapshot& snapshot, const player_snapshot& player) noexcept {
    if (player.local) {
        return false;
    }
    if ((snapshot.local_team != 2 && snapshot.local_team != 3) || (player.team != 2 && player.team != 3)) {
        return false;
    }
    return player.team != snapshot.local_team;
}

// Builds camera basis directly from the raw latest local player pose with zero artificial lag.
inline std::optional<box_camera_frame> build_box_camera(const player_snapshot* local, int fov_deg,
                                                        double width) noexcept {
    if (!local || width <= 1.0 || !local->yaw || !local->pitch) {
        return std::nullopt;
    }
    const double px = static_cast<double>(local->position.x);
    const double py = static_cast<double>(local->position.y);
    const double pz = static_cast<double>(local->position.z);
    const double yaw_deg = static_cast<double>(*local->yaw);
    const double pitch_deg = static_cast<double>(*local->pitch);
    if (!std::isfinite(px) || !std::isfinite(py) || !std::isfinite(pz) || !std::isfinite(yaw_deg) ||
        !std::isfinite(pitch_deg)) {
        return std::nullopt;
    }
    const double clamped_fov = static_cast<double>(std::clamp(fov_deg, 60, 120));
    const double tan_half = std::tan(clamped_fov * pi_value / 360.0);
    if (!(tan_half > 0.0) || !std::isfinite(tan_half)) {
        return std::nullopt;
    }

    const double yaw = yaw_deg * pi_value / 180.0;
    const double pitch = pitch_deg * pi_value / 180.0;
    const double cp = std::cos(pitch);
    const double sp = std::sin(pitch);
    const double cy = std::cos(yaw);
    const double sy = std::sin(yaw);

    return box_camera_frame{
        px,
        py,
        pz + box_eye_height,
        cp * cy,
        cp * sy,
        -sp,
        sy,
        -cy,
        0.0,
        sp * cy,
        sp * sy,
        cp,
        (width * 0.5) / tan_half,
    };
}

// Sanitizes arbitrary game strings into valid, control-character-free UTF-8
// so Cairo's text API never enters CAIRO_STATUS_INVALID_STRING on truncated names.
inline std::size_t sanitize_utf8_to_buf(std::string_view input, char* out, std::size_t capacity) noexcept {
    if (!out || capacity == 0) {
        return 0;
    }
    const std::size_t limit = capacity - 1;
    std::size_t written = 0;
    std::size_t index = 0;
    while (index < input.size() && written < limit) {
        const auto ch = static_cast<unsigned char>(input[index]);
        if (ch < 0x80U) {
            if (ch >= 0x20U && ch != 0x7FU) {
                out[written++] = static_cast<char>(ch);
            }
            ++index;
            continue;
        }
        std::size_t length = 0;
        if (ch >= 0xc2U && ch <= 0xdfU) {
            length = 2;
        } else if (ch >= 0xe0U && ch <= 0xefU) {
            length = 3;
        } else if (ch >= 0xf0U && ch <= 0xf4U) {
            length = 4;
        }
        bool valid = length != 0 && index + length <= input.size();
        if (valid) {
            for (std::size_t off = 1; off < length; ++off) {
                if ((static_cast<unsigned char>(input[index + off]) & 0xc0U) != 0x80U) {
                    valid = false;
                    break;
                }
            }
        }
        if (valid && length == 3) {
            const auto second = static_cast<unsigned char>(input[index + 1]);
            valid = !(ch == 0xe0U && second < 0xa0U) && !(ch == 0xedU && second >= 0xa0U);
        }
        if (valid && length == 4) {
            const auto second = static_cast<unsigned char>(input[index + 1]);
            valid = !(ch == 0xf0U && second < 0x90U) && !(ch == 0xf4U && second >= 0x90U);
        }
        if (!valid) {
            out[written++] = '?';
            ++index;
            continue;
        }
        if (written + length > limit) {
            break;
        }
        for (std::size_t off = 0; off < length; ++off) {
            out[written++] = input[index + off];
        }
        index += length;
    }
    out[written] = '\0';
    return written;
}

inline std::size_t compute_enemy_boxes_into(const radar_snapshot& snapshot, const overlay_render_config& cfg,
                                            double width, double height, projected_enemy_box* out_boxes,
                                            std::size_t max_boxes) noexcept {
    if (!out_boxes || max_boxes == 0 || !cfg.boxes || !cfg.enemies || width <= 1.0 || height <= 1.0) {
        return 0;
    }
    const player_snapshot* local = find_local_player(snapshot);
    const auto camera = build_box_camera(local, cfg.box_fov, width);
    if (!camera) {
        return 0;
    }

    std::size_t count = 0;
    for (const auto& player : snapshot.players) {
        if (count >= max_boxes) {
            break;
        }
        if (!player.alive || !is_enemy_player(snapshot, player)) {
            continue;
        }
        const double px = static_cast<double>(player.position.x);
        const double py = static_cast<double>(player.position.y);
        const double pz = static_cast<double>(player.position.z);
        if (!std::isfinite(px) || !std::isfinite(py) || !std::isfinite(pz)) {
            continue;
        }
        if (cfg.max_range > 0) {
            const double dist = std::hypot(px - static_cast<double>(local->position.x),
                                           py - static_cast<double>(local->position.y),
                                           pz - static_cast<double>(local->position.z)) *
                                source_units_to_meters;
            if (dist > static_cast<double>(cfg.max_range)) {
                continue;
            }
        }

        double left = std::numeric_limits<double>::infinity();
        double right = -std::numeric_limits<double>::infinity();
        double top = std::numeric_limits<double>::infinity();
        double bottom = -std::numeric_limits<double>::infinity();
        double min_depth = std::numeric_limits<double>::infinity();
        bool culled = false;

        const std::array<double, 2> zs{pz, pz + box_height};
        const std::array<double, 2> xs{px - box_half_width, px + box_half_width};
        const std::array<double, 2> ys{py - box_half_width, py + box_half_width};

        for (double cz : zs) {
            for (double cx : xs) {
                for (double cy : ys) {
                    const double dx = cx - camera->origin_x;
                    const double dy = cy - camera->origin_y;
                    const double dz = cz - camera->origin_z;
                    const double depth = dx * camera->forward_x + dy * camera->forward_y + dz * camera->forward_z;
                    if (depth <= box_near_plane) {
                        culled = true;
                        break;
                    }
                    const double cam_x = dx * camera->right_x + dy * camera->right_y + dz * camera->right_z;
                    const double cam_y = dx * camera->up_x + dy * camera->up_y + dz * camera->up_z;
                    const double sx = width * 0.5 + cam_x * camera->focal / depth;
                    const double sy = height * 0.5 - cam_y * camera->focal / depth;
                    left = std::min(left, sx);
                    right = std::max(right, sx);
                    top = std::min(top, sy);
                    bottom = std::max(bottom, sy);
                    min_depth = std::min(min_depth, depth);
                }
                if (culled) break;
            }
            if (culled) break;
        }
        if (culled || !(right - left <= width * 3.0 && bottom - top <= height * 3.0)) {
            continue;
        }

        const double clamped_left = std::max(0.0, left);
        const double clamped_right = std::min(width, right);
        const double clamped_top = std::max(0.0, top);
        const double clamped_bottom = std::min(height, bottom);
        if (clamped_right - clamped_left < 2.0 || clamped_bottom - clamped_top < 2.0) {
            continue;
        }

        const double center_dist = std::hypot(px - camera->origin_x, py - camera->origin_y,
                                              (pz + box_height * 0.5) - camera->origin_z) *
                                   source_units_to_meters;
        out_boxes[count++] = projected_enemy_box{
            &player,
            min_depth,
            center_dist,
            clamped_left,
            clamped_top,
            clamped_right,
            clamped_bottom,
        };
    }

    // Painter's order: farthest enemy first, closest on top.
    std::sort(out_boxes, out_boxes + count,
              [](const projected_enemy_box& a, const projected_enemy_box& b) { return a.depth > b.depth; });
    return count;
}

inline std::vector<projected_enemy_box> compute_enemy_boxes(const radar_snapshot& snapshot,
                                                            const overlay_render_config& cfg, double width,
                                                            double height) {
    std::array<projected_enemy_box, 64> buf{};
    const std::size_t count = compute_enemy_boxes_into(snapshot, cfg, width, height, buf.data(), buf.size());
    return std::vector<projected_enemy_box>(buf.begin(), buf.begin() + static_cast<std::ptrdiff_t>(count));
}

struct dirty_rect {
    int x{};
    int y{};
    int width{};
    int height{};

    [[nodiscard]] bool empty() const noexcept {
        return width <= 0 || height <= 0;
    }
};

// Computes the minimal screen bounding rectangle covering both previous and current enemy boxes
// (including healthbars, corner accents, selection outline, and centered nametag/weapon labels)
// so Cairo only repaints and uploads damaged pixels instead of the entire monitor every frame.
inline dirty_rect compute_boxes_dirty_rect(const projected_enemy_box* prev_boxes, std::size_t prev_count,
                                           const projected_enemy_box* curr_boxes, std::size_t curr_count,
                                           double width, double height) noexcept {
    if (width <= 1.0 || height <= 1.0 || (prev_count == 0 && curr_count == 0)) {
        return {};
    }
    const int max_w = static_cast<int>(std::ceil(width));
    const int max_h = static_cast<int>(std::ceil(height));
    double min_x = width;
    double min_y = height;
    double max_x = 0.0;
    double max_y = 0.0;
    bool any = false;

    auto expand = [&](const projected_enemy_box* list, std::size_t count) {
        for (std::size_t i = 0; i < count; ++i) {
            const auto& b = list[i];
            const double cx = std::clamp((b.left + b.right) * 0.5, 60.0, std::max(60.0, width - 60.0));
            const double x0 = std::min(b.left - 18.0, cx - 260.0);
            const double x1 = std::max(b.right + 18.0, cx + 260.0);
            const double y0 = b.top - 48.0;
            const double y1 = b.bottom + 14.0;
            min_x = std::min(min_x, x0);
            min_y = std::min(min_y, y0);
            max_x = std::max(max_x, x1);
            max_y = std::max(max_y, y1);
            any = true;
        }
    };
    expand(prev_boxes, prev_count);
    expand(curr_boxes, curr_count);
    if (!any) {
        return {};
    }

    const int ix0 = std::clamp(static_cast<int>(std::floor(min_x)), 0, max_w);
    const int iy0 = std::clamp(static_cast<int>(std::floor(min_y)), 0, max_h);
    const int ix1 = std::clamp(static_cast<int>(std::ceil(max_x)), 0, max_w);
    const int iy1 = std::clamp(static_cast<int>(std::ceil(max_y)), 0, max_h);
    if (ix1 <= ix0 || iy1 <= iy0) {
        return {};
    }
    return dirty_rect{ix0, iy0, ix1 - ix0, iy1 - iy0};
}

// Fast visual equality check so GTK skips full-screen ARGB redraws when boxes have not moved.
inline bool enemy_boxes_visually_equal(const projected_enemy_box* a, std::size_t a_count,
                                       const projected_enemy_box* b, std::size_t b_count,
                                       std::optional<std::uint32_t> prev_sel,
                                       std::optional<std::uint32_t> curr_sel) noexcept {
    if (a_count != b_count || prev_sel != curr_sel) {
        return false;
    }
    for (std::size_t i = 0; i < a_count; ++i) {
        if (std::abs(a[i].left - b[i].left) > 0.25 || std::abs(a[i].top - b[i].top) > 0.25 ||
            std::abs(a[i].right - b[i].right) > 0.25 || std::abs(a[i].bottom - b[i].bottom) > 0.25 ||
            std::lround(a[i].distance_m) != std::lround(b[i].distance_m)) {
            return false;
        }
        const player_snapshot* pa = a[i].player;
        const player_snapshot* pb = b[i].player;
        if (!pa || !pb || pa->id != pb->id || pa->health != pb->health || pa->name != pb->name ||
            pa->weapon != pb->weapon) {
            return false;
        }
    }
    return true;
}

// Native Cairo renderer for Direct Memory Enemy Boxes: draws directly on the GTK3
// transparent ARGB overlay surface with zero heap allocations and fast glyph rendering.
inline void draw_cairo_boxes(const runtime_libs& libs, void* cr, void* cached_font_face, double width, double height,
                             const radar_snapshot& snapshot, const overlay_render_config& cfg,
                             std::optional<std::uint32_t> selected_id) {
    if (!cr || width <= 1.0 || height <= 1.0 || !libs.cairo_rectangle || !libs.cairo_stroke || !libs.cairo_fill) {
        return;
    }

    libs.cairo_save(cr);
    libs.cairo_set_operator(cr, cairo_operator_over);

    if (!cfg.transparent_background && !(cfg.show_radar && cfg.radar_layout == "fullscreen")) {
        libs.cairo_set_source_rgba(cr, 13.0 / 255.0, 16.0 / 255.0, 21.0 / 255.0, 1.0);
        libs.cairo_rectangle(cr, 0.0, 0.0, width, height);
        libs.cairo_fill(cr);
    }

    if (cfg.show_crosshair && libs.cairo_move_to && libs.cairo_line_to && libs.cairo_set_line_width) {
        const double cx = width * 0.5;
        const double cy = height * 0.5;
        libs.cairo_set_source_rgba(cr, 231.0 / 255.0, 240.0 / 255.0, 242.0 / 255.0, 0.45);
        libs.cairo_set_line_width(cr, 1.0);
        libs.cairo_new_path(cr);
        libs.cairo_move_to(cr, cx - 12.0, cy);
        libs.cairo_line_to(cr, cx - 5.0, cy);
        libs.cairo_move_to(cr, cx + 5.0, cy);
        libs.cairo_line_to(cr, cx + 12.0, cy);
        libs.cairo_move_to(cr, cx, cy - 12.0);
        libs.cairo_line_to(cr, cx, cy - 5.0);
        libs.cairo_move_to(cr, cx, cy + 5.0);
        libs.cairo_line_to(cr, cx, cy + 12.0);
        libs.cairo_stroke(cr);
    }

    if (snapshot.source != source_mode::live && snapshot.source != source_mode::demo) {
        libs.cairo_restore(cr);
        return;
    }

    std::array<projected_enemy_box, 64> boxes{};
    const std::size_t box_count = compute_enemy_boxes_into(snapshot, cfg, width, height, boxes.data(), boxes.size());
    const double box_r = static_cast<double>(cfg.box_color.r) / 255.0;
    const double box_g = static_cast<double>(cfg.box_color.g) / 255.0;
    const double box_b = static_cast<double>(cfg.box_color.b) / 255.0;
    const double box_a = static_cast<double>(cfg.box_color.a) / 255.0;

    const double name_r = static_cast<double>(cfg.name_color.r) / 255.0;
    const double name_g = static_cast<double>(cfg.name_color.g) / 255.0;
    const double name_b = static_cast<double>(cfg.name_color.b) / 255.0;
    const double name_a = static_cast<double>(cfg.name_color.a) / 255.0;

    const bool has_font_setter =
        (cached_font_face != nullptr && libs.cairo_set_font_face != nullptr) || libs.cairo_select_font_face != nullptr;
    const bool can_draw_text = has_font_setter && libs.cairo_set_font_size && libs.cairo_text_extents &&
                               libs.cairo_show_text && libs.cairo_move_to;
    if (can_draw_text) {
        if (cached_font_face && libs.cairo_set_font_face) {
            libs.cairo_set_font_face(cr, cached_font_face);
        } else {
            libs.cairo_select_font_face(cr, "sans-serif", cairo_font_slant_normal, cairo_font_weight_bold);
        }
        libs.cairo_set_font_size(cr, 11.5);
    }
    if (libs.cairo_set_line_join) {
        libs.cairo_set_line_join(cr, cairo_line_join_round);
    }

    const std::array<double, 2> select_dash{4.0, 3.0};
    for (std::size_t idx = 0; idx < box_count; ++idx) {
        const projected_enemy_box& box = boxes[idx];
        const player_snapshot& player = *box.player;
        const double w = box.right - box.left;
        const double h = box.bottom - box.top;

        // Main enemy box outline
        libs.cairo_set_source_rgba(cr, box_r, box_g, box_b, box_a);
        libs.cairo_set_line_width(cr, cfg.line_width);
        libs.cairo_rectangle(cr, box.left, box.top, w, h);
        libs.cairo_stroke(cr);

        // Corner accent brackets
        const double corner = std::clamp(std::min(w, h) * 0.25, 5.0, 12.0);
        libs.cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, box_a);
        libs.cairo_set_line_width(cr, std::max(1.5, cfg.line_width + 0.5));
        libs.cairo_new_path(cr);
        libs.cairo_move_to(cr, box.left, box.top + corner);
        libs.cairo_line_to(cr, box.left, box.top);
        libs.cairo_line_to(cr, box.left + corner, box.top);
        libs.cairo_move_to(cr, box.right - corner, box.top);
        libs.cairo_line_to(cr, box.right, box.top);
        libs.cairo_line_to(cr, box.right, box.top + corner);
        libs.cairo_move_to(cr, box.left, box.bottom - corner);
        libs.cairo_line_to(cr, box.left, box.bottom);
        libs.cairo_line_to(cr, box.left + corner, box.bottom);
        libs.cairo_move_to(cr, box.right - corner, box.bottom);
        libs.cairo_line_to(cr, box.right, box.bottom);
        libs.cairo_line_to(cr, box.right, box.bottom - corner);
        libs.cairo_stroke(cr);

        // Selected player dashed highlight
        if (selected_id && player.id == *selected_id && libs.cairo_set_dash) {
            libs.cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 1.0);
            libs.cairo_set_line_width(cr, 1.0);
            libs.cairo_set_dash(cr, select_dash.data(), static_cast<int>(select_dash.size()), 0.0);
            libs.cairo_rectangle(cr, box.left - 4.0, box.top - 4.0, w + 8.0, h + 8.0);
            libs.cairo_stroke(cr);
            libs.cairo_set_dash(cr, nullptr, 0, 0.0);
        }

        // Vertical healthbar on the left of the box (fills bottom-to-top)
        if (cfg.show_healthbar) {
            const double bar_w = 4.0;
            const double bar_left = box.left - bar_w - 4.0;
            const int hp = std::clamp(static_cast<int>(player.health), 0, 100);
            const double bar_alpha = cfg.healthbar_copy_box ? box_a : 1.0;
            libs.cairo_set_source_rgba(cr, 0.0, 0.0, 0.0, 0.78 * bar_alpha);
            libs.cairo_rectangle(cr, bar_left - 1.0, box.top - 1.0, bar_w + 2.0, h + 2.0);
            libs.cairo_fill(cr);
            if (hp > 0) {
                const double fill_h = std::max(1.0, h * static_cast<double>(hp) / 100.0);
                const double fill_top = box.bottom - fill_h;
                if (cfg.healthbar_copy_box) {
                    libs.cairo_set_source_rgba(cr, box_r, box_g, box_b, box_a);
                } else {
                    const rgba_color gcol = health_gradient_rgba(hp);
                    libs.cairo_set_source_rgba(cr, static_cast<double>(gcol.r) / 255.0,
                                               static_cast<double>(gcol.g) / 255.0,
                                               static_cast<double>(gcol.b) / 255.0, 1.0);
                }
                libs.cairo_rectangle(cr, bar_left, fill_top, bar_w, fill_h);
                libs.cairo_fill(cr);
            }
        }

        // Top nametag & optional weapon line (zero heap allocation, valid UTF-8 guaranteed)
        if (!can_draw_text) {
            continue;
        }
        std::array<char[192], 2> lines{};
        std::size_t line_count = 0;
        if (cfg.show_name) {
            char clean_name[140]{};
            const std::size_t clean_len =
                player.name.empty() ? 0 : sanitize_utf8_to_buf(player.name, clean_name, sizeof(clean_name));
            if (clean_len == 0) {
                std::snprintf(clean_name, sizeof(clean_name), "Player %u", player.id);
            }
            if (cfg.show_distance) {
                std::snprintf(lines[line_count], sizeof(lines[line_count]), "%s \xC2\xB7 %ld m", clean_name,
                              static_cast<long>(std::lround(box.distance_m)));
            } else {
                std::snprintf(lines[line_count], sizeof(lines[line_count]), "%s", clean_name);
            }
            ++line_count;
        }
        if ((cfg.show_weapon || cfg.weapons) && !player.weapon.empty()) {
            if (sanitize_utf8_to_buf(player.weapon, lines[line_count], sizeof(lines[line_count])) > 0) {
                ++line_count;
            }
        }
        if (line_count == 0) {
            continue;
        }

        const double cx = std::clamp((box.left + box.right) * 0.5, 60.0, std::max(60.0, width - 60.0));
        const double base_y = std::max(14.0, box.top - 8.0 - static_cast<double>(line_count - 1) * 13.0);
        for (std::size_t i = 0; i < line_count; ++i) {
            const char* line = lines[i];
            cairo_text_extents_t ext{};
            libs.cairo_text_extents(cr, line, &ext);
            if (!std::isfinite(ext.width) || !std::isfinite(ext.x_bearing)) {
                continue;
            }
            const double tx = cx - (ext.width * 0.5 + ext.x_bearing);
            const double ty = base_y + static_cast<double>(i) * 13.0;

            // Fast glyph-cached drop shadow instead of expensive per-frame Bezier cairo_text_path stroking.
            libs.cairo_set_source_rgba(cr, 4.0 / 255.0, 8.0 / 255.0, 10.0 / 255.0, 0.92 * name_a);
            libs.cairo_move_to(cr, tx + 1.0, ty + 1.0);
            libs.cairo_show_text(cr, line);
            libs.cairo_move_to(cr, tx - 1.0, ty);
            libs.cairo_show_text(cr, line);
            libs.cairo_move_to(cr, tx, ty - 1.0);
            libs.cairo_show_text(cr, line);

            libs.cairo_move_to(cr, tx, ty);
            libs.cairo_set_source_rgba(cr, name_r, name_g, name_b, i == 0 ? name_a : name_a * 0.8);
            libs.cairo_show_text(cr, line);
        }
    }

    libs.cairo_restore(cr);
}

inline void append_json_escaped(std::string& out, std::string_view text) {
    static constexpr char hex[] = "0123456789abcdef";
    out.push_back('"');
    std::size_t index = 0;
    while (index < text.size()) {
        const auto ch = static_cast<unsigned char>(text[index]);
        if (ch < 0x80U) {
            switch (ch) {
                case '"':
                    out += "\\\"";
                    break;
                case '\\':
                    out += "\\\\";
                    break;
                case '\b':
                    out += "\\b";
                    break;
                case '\f':
                    out += "\\f";
                    break;
                case '\n':
                    out += "\\n";
                    break;
                case '\r':
                    out += "\\r";
                    break;
                case '\t':
                    out += "\\t";
                    break;
                default:
                    if (ch < 0x20U) {
                        out += "\\u00";
                        out.push_back(hex[(ch >> 4U) & 0x0fU]);
                        out.push_back(hex[ch & 0x0fU]);
                    } else {
                        out.push_back(static_cast<char>(ch));
                    }
                    break;
            }
            ++index;
            continue;
        }
        std::size_t length = 0;
        if (ch >= 0xc2U && ch <= 0xdfU) {
            length = 2;
        } else if (ch >= 0xe0U && ch <= 0xefU) {
            length = 3;
        } else if (ch >= 0xf0U && ch <= 0xf4U) {
            length = 4;
        }
        bool valid = length != 0 && index + length <= text.size();
        if (valid) {
            for (std::size_t off = 1; off < length; ++off) {
                if ((static_cast<unsigned char>(text[index + off]) & 0xc0U) != 0x80U) {
                    valid = false;
                    break;
                }
            }
        }
        if (valid && length == 3) {
            const auto second = static_cast<unsigned char>(text[index + 1]);
            valid = !(ch == 0xe0U && second < 0xa0U) && !(ch == 0xedU && second >= 0xa0U);
        }
        if (valid && length == 4) {
            const auto second = static_cast<unsigned char>(text[index + 1]);
            valid = !(ch == 0xf0U && second < 0x90U) && !(ch == 0xf4U && second >= 0x90U);
        }
        if (!valid) {
            out += "\\ufffd";
            ++index;
            continue;
        }
        out.append(text.substr(index, length));
        index += length;
    }
    out.push_back('"');
}

// Builds the status + roster payload expected by window.__sladarMenuState when Direct Memory mode is active.
// Builds a compact ImGui menu state JSON string directly from a live or web radar_snapshot.
inline std::string build_menu_state_json(const radar_snapshot& snapshot, const overlay_render_config& cfg,
                                         std::optional<std::uint32_t> selected_id, unsigned int capture_hz,
                                         std::string_view status_note, double width, bool is_direct,
                                         bool connected = true, bool attempted = true,
                                         std::string_view map_report = {}) {
    const bool is_live = snapshot.source == source_mode::live;
    const bool is_demo = snapshot.source == source_mode::demo;
    const bool fresh = (is_direct || connected) && (is_live || is_demo);
    const char* feed = snapshot.degraded && fresh ? "degraded" : (fresh && is_live) ? "live"
                       : (fresh && is_demo)       ? "demo"
                                                  : "offline";
    const char* label = is_direct ? (snapshot.degraded && fresh ? "Degraded (Direct)"
                                     : is_live                  ? "Direct Live"
                                     : is_demo                  ? "Direct Demo"
                                                                : "Waiting for CS2")
                                  : (snapshot.degraded && fresh ? "Degraded"
                                     : (fresh && is_live)       ? "Live"
                                     : (fresh && is_demo)       ? "Demo"
                                     : !connected               ? (attempted ? "Reconnecting" : "Connecting")
                                                                : "Waiting for CS2");

    const player_snapshot* local = find_local_player(snapshot);
    const std::string_view box_note =
        (cfg.boxes && fresh && !build_box_camera(local, cfg.box_fov, width))
            ? "Local view angles unavailable; boxes need eye angles."
            : "";

    std::string out;
    out.reserve(512U + snapshot.players.size() * 256U);
    out += "{\"feed\":";
    append_json_escaped(out, feed);
    out += ",\"label\":";
    append_json_escaped(out, label);
    out += ",\"source\":";
    append_json_escaped(out, is_live ? "live" : is_demo ? "demo" : "waiting");
    out += is_direct ? ",\"dataSource\":\"memory\"" : ",\"dataSource\":\"web\"";
    out += ",\"diagnostic\":";
    append_json_escaped(out, snapshot.diagnostic.empty() ? status_note : std::string_view{snapshot.diagnostic});
    out += ",\"boxNote\":";
    append_json_escaped(out, box_note);
    out += ",\"map\":";
    append_json_escaped(out, snapshot.map);
    out += ",\"mapReport\":";
    if (!map_report.empty()) {
        append_json_escaped(out, map_report);
    } else {
        out += "null";
    }
    out += ",\"mapKeys\":[],\"fpsHz\":";
    out += std::to_string(capture_hz);
    out += ",\"localTeam\":";
    if (snapshot.local_team == 2 || snapshot.local_team == 3) {
        out += std::to_string(snapshot.local_team);
    } else {
        out += "null";
    }
    out += ",\"selectedId\":";
    if (selected_id) {
        out += std::to_string(*selected_id);
    } else {
        out += "null";
    }
    out += ",\"players\":[";
    bool first = true;
    for (const auto& p : snapshot.players) {
        if (!first) {
            out.push_back(',');
        }
        first = false;
        out += "{\"id\":";
        out += std::to_string(p.id);
        out += ",\"name\":";
        append_json_escaped(out, p.name);
        out += ",\"team\":";
        out += std::to_string(p.team);
        out += ",\"local\":";
        out += p.local ? "true" : "false";
        out += ",\"alive\":";
        out += p.alive ? "true" : "false";
        out += ",\"health\":";
        out += std::to_string(p.health);
        out += ",\"armor\":";
        if (p.armor) {
            out += std::to_string(*p.armor);
        } else {
            out += "null";
        }
        out += ",\"weapon\":";
        append_json_escaped(out, p.weapon);
        out += ",\"spotted\":";
        if (p.spotted) {
            out += *p.spotted ? "true" : "false";
        } else {
            out += "null";
        }
        out += ",\"competitiveColor\":";
        if (p.competitive_color) {
            out += std::to_string(*p.competitive_color);
        } else {
            out += "null";
        }
        out += ",\"position\":{\"x\":";
        char buf[32];
        auto append_num = [&](float v) {
            if (!std::isfinite(v)) {
                out += "0";
                return;
            }
            std::snprintf(buf, sizeof(buf), "%.2f", static_cast<double>(v));
            out += buf;
        };
        append_num(p.position.x);
        out += ",\"y\":";
        append_num(p.position.y);
        out += ",\"z\":";
        append_num(p.position.z);
        out += "}}";
    }
    out += "]}";
    return out;
}

inline std::string build_direct_menu_state_json(const radar_snapshot& snapshot, const overlay_render_config& cfg,
                                                std::optional<std::uint32_t> selected_id, unsigned int capture_hz,
                                                std::string_view status_note, double width) {
    return build_menu_state_json(snapshot, cfg, selected_id, capture_hz, status_note, width, true);
}

}  // namespace sladar::overlay
