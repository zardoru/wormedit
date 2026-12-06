#pragma once

#include "compose_rect.h"
#include <wormedit/core/vocabulary.h>

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace wormedit::ui {
/* A BGA event on the canvas lane; the stack picker lists the ones that overlap. */
struct compose_bga_event_view_t {
    wormedit::object_id_t event_id{};
    wormedit::resource_id_t resource_id{};
    uint64_t canvas_row{};
    size_t overlap_count{};
    wormedit::visual_event_kind_t kind{};
    std::string_view name;
    std::string_view bmp_id;
    bool missing{};
    bool selected{};
    wormedit::ui::compose_rect_t bounds;
    auto operator==(const compose_bga_event_view_t&) const -> bool = default;
};
} // namespace wormedit::ui
