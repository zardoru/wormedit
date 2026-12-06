#pragma once

#include "bga_usage.h"
#include "compose_rect.h"
#include "request_stamp.h"
#include <wormedit/core/vocabulary.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace wormedit::ui {
/* One row of the Compose BGA catalog: a placeable image or video, with its thumbnail pixels. */
struct compose_bga_row_view_t {
    wormedit::resource_id_t resource_id{};
    std::string slot;
    std::string name;
    uint64_t use_count{};
    bool missing{};
    bool video{};
    std::string source_path;
    uint64_t image_content_id{};
    uint32_t image_width{}, image_height{};
    std::span<const uint8_t> rgba_pixels;
    auto operator==(const compose_bga_row_view_t& other) const -> bool {
        return std::tie(resource_id, slot, name, use_count, missing, video, source_path, image_content_id, image_width, image_height) ==
               std::tie(other.resource_id, other.slot, other.name, other.use_count, other.missing, other.video, other.source_path, other.image_content_id, other.image_width, other.image_height) &&
               std::ranges::equal(rgba_pixels, other.rgba_pixels);
    }
};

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

// Sys refills the owned rows in place. The answers describe this frame's BGA dock.
struct compose_bga_catalog_view_t {
    request_stamp_t stamp{};
    // The current draw source, when it is a BGA that can be revealed in the catalog.
    std::optional<resource_id_t> draw_bga_resource;
    // Bit i is set when editor_bga_lanes[i] is drawn on the canvas.
    std::uint8_t shown_lane_mask{};
    [[nodiscard]] auto has_shown_lanes() const -> bool { return shown_lane_mask != 0; }
    [[nodiscard]] auto is_lane_shown(visual_event_kind_t kind) const -> bool {
        const auto index = editor_bga_lane_index(kind);
        return index && (shown_lane_mask & (1U << *index)) != 0;
    }
    void show_lane(visual_event_kind_t kind) {
        if (const auto index = editor_bga_lane_index(kind)) shown_lane_mask |= static_cast<std::uint8_t>(1U << *index);
    }

    bga_usage_view_t usage;
    std::vector<compose_bga_row_view_t> rows;
    size_t total_matching{}, first_row{};
    size_t ids_used{}, ids_total{}, largest_free_run{};
    bool ids_available{};
    std::vector<uint64_t> matching_ids;
    std::vector<uint64_t> all_resource_ids;
    std::vector<uint64_t> advance_ids;
    std::string search;

    void reset();
};

// What the overlap picker shows. It borrows the canvas's events for the frame.
struct compose_bga_stack_view_t {
    request_stamp_t stamp{};
    // The scene is drawn and the BGA lane is visible.
    bool lane_available{};
    std::span<const compose_bga_event_view_t> events;
};
} // namespace wormedit::ui
