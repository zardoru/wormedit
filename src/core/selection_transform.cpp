// To add a Transform button that rearranges keys, edit src/edits/move_notes.cpp.
#include <wormedit/core/selection_transform.h>

#include <vector>

namespace wormedit {

auto selection_transforms() -> std::span<const selection_transform_t> {
    using kind_t = selection_transform_kind_t;
    static const auto rows = [] {
        std::vector<selection_transform_t> result{
            {.id = "mirror-lanes", .title = "Mirror lanes", .kind = kind_t::mirror_lanes}};
        for (const auto& move : lane_moves())
            result.push_back({.id = move.id, .title = move.title, .kind = kind_t::move_lanes, .move = &move});
        result.insert(result.end(), {
            {.id = "random-lanes", .title = "Random lanes", .kind = kind_t::random_lanes},
            {.id = "s-random-lanes", .title = "S-Random lanes", .kind = kind_t::s_random_lanes},
            {.id = "mirror-time", .title = "Mirror in time", .kind = kind_t::mirror_time},
            {.id = "shift-earlier", .title = "Shift earlier by one snap", .kind = kind_t::shift_earlier},
            {.id = "shift-later", .title = "Shift later by one snap", .kind = kind_t::shift_later},
        });
        return result;
    }();
    return rows;
}

} // namespace wormedit
