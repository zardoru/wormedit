#pragma once

#include <cmath>

enum class pointer_drag_phase_t { cancel, update, click, commit };
enum class pointer_drag_release_policy_t {
    latched_vertical,
    latched_planar,
    held_vertical,
    vertical_at_release,
    horizontal_at_release,
    clear_on_release,
    commit_on_release,
};

struct pointer_drag_pointer_t {
    bool down{}, released{};
    double x{}, y{};
    auto operator==(const pointer_drag_pointer_t&) const -> bool = default;
};

struct pointer_drag_continuation_t {
    pointer_drag_phase_t phase{pointer_drag_phase_t::cancel};
    bool moved{};
    auto operator==(const pointer_drag_continuation_t&) const -> bool = default;
};

// Screen pixels keep drag thresholds stable across viewport scaling and zoom.
struct pointer_drag_anchor_t {
    double anchor_x{}, anchor_y{};
    static constexpr double threshold_pixels = 4.0;

    auto has_moved_past_threshold(double x, double y, bool horizontal = false) const -> bool {
        return std::abs(y - anchor_y) >= threshold_pixels ||
               (horizontal && std::abs(x - anchor_x) >= threshold_pixels);
    }
    // A stack decision only: the caller supplies its source/runtime validity and
    // owns cancellation, payloads, click replay and terminal cleanup. Bookmark and
    // Audio Slices use their existing capture fields as a stack anchor snapshot.
    auto advance(pointer_drag_pointer_t pointer, bool source_valid,
                 pointer_drag_release_policy_t policy, bool was_moved = false) const
        -> pointer_drag_continuation_t {
        if (!source_valid || (!pointer.down && !pointer.released)) return {};
        const auto moved = has_continuation_movement(pointer, policy, was_moved);
        if (!pointer.released) return {.phase = pointer_drag_phase_t::update, .moved = moved};
        switch (policy) {
        case pointer_drag_release_policy_t::clear_on_release:
            return {.phase = pointer_drag_phase_t::click, .moved = moved};
        case pointer_drag_release_policy_t::vertical_at_release:
        case pointer_drag_release_policy_t::horizontal_at_release:
            return {.phase = moved ? pointer_drag_phase_t::commit : pointer_drag_phase_t::cancel,
                    .moved = moved};
        case pointer_drag_release_policy_t::latched_vertical:
        case pointer_drag_release_policy_t::latched_planar:
        case pointer_drag_release_policy_t::held_vertical:
        case pointer_drag_release_policy_t::commit_on_release:
            return {.phase = moved ? pointer_drag_phase_t::commit : pointer_drag_phase_t::click,
                    .moved = moved};
        }
        return {};
    }
    auto has_continuation_movement(pointer_drag_pointer_t pointer,
                                   pointer_drag_release_policy_t policy, bool was_moved) const -> bool {
        switch (policy) {
        case pointer_drag_release_policy_t::latched_vertical:
            return was_moved || has_moved_past_threshold(pointer.x, pointer.y);
        case pointer_drag_release_policy_t::latched_planar:
            return was_moved || has_moved_past_threshold(pointer.x, pointer.y, true);
        case pointer_drag_release_policy_t::held_vertical:
            return was_moved || (!pointer.released && has_moved_past_threshold(pointer.x, pointer.y));
        case pointer_drag_release_policy_t::vertical_at_release:
        case pointer_drag_release_policy_t::clear_on_release:
            return has_moved_past_threshold(pointer.x, pointer.y);
        case pointer_drag_release_policy_t::horizontal_at_release:
            return std::abs(pointer.x - anchor_x) >= threshold_pixels;
        case pointer_drag_release_policy_t::commit_on_release:
            return true;
        }
        return false;
    }
};
