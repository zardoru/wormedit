#pragma once

#include <wormedit/core/position_types.h>

namespace wormedit {

enum class paint_result_t { keep, remove, blocked };

paint_result_t paint_over_note(note_kind_t brush, note_kind_t existing, bool has_end,
                               bool same_row, bool drawing);
bool can_place_note(format_family_t format, note_kind_t kind);
bool needs_note_end(note_kind_t kind);
bool can_have_note_end(note_kind_t kind);
bool can_resize_note(note_kind_t kind);
bool can_cover_note(note_kind_t kind);
bool can_drag_note(note_kind_t kind);
note_kind_t held_note_kind(note_kind_t armed);
note_kind_t resized_note_kind(bool has_end);

struct note_t;

namespace interaction_detail {
struct resized_note_t {
    object_id_t id;
    lane_id_t lane;
    std::uint64_t begin{};
    std::uint64_t end{};
    std::optional<local_position_t> end_position;

    bool apply_to(note_t& note) const;
};
} // namespace interaction_detail

} // namespace wormedit
