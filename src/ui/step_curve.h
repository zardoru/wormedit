#pragma once

#include <SDL3/SDL_rect.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

// Shapes a value curve's screen path before it is drawn.
namespace wormedit::ui {
enum class curve_time_axis_t : std::uint8_t { horizontal, vertical };

// A value that holds and then jumps. Jumps of a few pixels look like a jagged line, not like steps,
// so they are drawn as a slope through their middles. A jump next to a long hold stays: a slope
// there would show a change that does not happen.
inline void blend_small_steps(std::vector<SDL_FPoint>& path, curve_time_axis_t time_axis) {
    constexpr float smallest_step = 8.0f, longest_hold = 48.0f;
    const auto distance = [&](std::size_t from, std::size_t to) {  // {time, value}
        const auto x = std::abs(path[to].x - path[from].x), y = std::abs(path[to].y - path[from].y);
        return time_axis == curve_time_axis_t::horizontal ? std::pair{x, y} : std::pair{y, x};
    };
    const auto is_small_step = [&](std::size_t at) {
        if (at == 0 || at + 2 >= path.size()) return false;
        const auto [time, value] = distance(at, at + 1);
        return time < 0.01f && value <= smallest_step && distance(at - 1, at).first <= longest_hold &&
               distance(at + 1, at + 2).first <= longest_hold;
    };
    std::size_t written = 0;
    for (std::size_t at = 0; at < path.size(); ++at) {
        auto point = path[at];
        if (is_small_step(at)) {
            ++at;
            point = {(point.x + path[at].x) * 0.5f, (point.y + path[at].y) * 0.5f};
        }
        path[written++] = point;
    }
    path.resize(written);
}

// The smallest of 1, 2, 2.5 and 5 times a power of ten that is at least `spacing`: distances between
// the labeled lines of a value scale.
inline auto round_scale_step(double spacing) -> double {
    if (!(spacing > 0.0) || !std::isfinite(spacing)) return 1.0;
    const auto power = std::pow(10.0, std::floor(std::log10(spacing)));
    for (const auto multiple : {1.0, 2.0, 2.5, 5.0})
        if (multiple * power >= spacing * (1.0 - 1e-9)) return multiple * power;
    return 10.0 * power;
}

// Calls `draw` with each piece of `path` that a dash pattern leaves. A dash bends with the path, and
// the pattern runs on over its corners.
template <typename Draw>
void for_each_dash(std::span<const SDL_FPoint> path, std::vector<SDL_FPoint>& piece, Draw&& draw) {
    constexpr float dash = 5.0f, gap = 4.0f;
    if (path.empty()) return;
    bool is_drawn = true;
    float left = dash;
    piece.assign(1, path.front());
    for (std::size_t index = 1; index < path.size(); ++index) {
        const auto from = path[index - 1], to = path[index];
        const auto length = std::hypot(to.x - from.x, to.y - from.y);
        if (!(length > 0.0f) || !std::isfinite(length)) continue;
        float at = 0.0f;
        while (length - at >= left) {
            at += left;
            const SDL_FPoint cut{std::lerp(from.x, to.x, at / length), std::lerp(from.y, to.y, at / length)};
            piece.push_back(cut);
            if (is_drawn) draw(std::span<const SDL_FPoint>{piece});
            piece.assign(1, cut);
            is_drawn = !is_drawn;
            left = is_drawn ? dash : gap;
        }
        left -= length - at;
        if (at < length) piece.push_back(to);
    }
    if (is_drawn && piece.size() > 1) draw(std::span<const SDL_FPoint>{piece});
}
} // namespace wormedit::ui
