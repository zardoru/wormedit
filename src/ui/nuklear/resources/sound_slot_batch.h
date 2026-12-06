#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace wormedit::ui {
struct compose_request_t;
struct compose_view_t;
struct request_stamp_t;
struct sound_import_request_t;
struct sound_slot_import_item_t;
}

struct nk_context;
struct worm_ui_sound_slot_batch_item_t {
    std::string path;
    std::string name;
    std::uint64_t occupied_resource_id{};
    std::string occupied_name;
    bool ambiguous{};
    bool replace{};
};

// Retained while the slot review is open; every pointer exposed to the action
// remains valid until the next frame after dispatch.
struct worm_ui_sound_slot_batch_t {
    bool open{};
    bool replacement_confirmed{};
    bool commit_pending{};
    std::uint64_t project_id{};
    std::uint64_t chart_id{};
    std::uint64_t revision{};
    std::uint16_t first_slot{};
    std::vector<worm_ui_sound_slot_batch_item_t> items;
    std::string reason;
};

void worm_ui_sound_slot_batch_stage(worm_ui_sound_slot_batch_t& state,
                                    std::uint64_t project_id, std::uint64_t chart_id,
                                    std::uint64_t revision, std::uint16_t first_slot,
                                    const wormedit::ui::sound_slot_import_item_t* items,
                                    std::size_t item_count, const char* reason);
void worm_ui_sound_slot_batch_cancel(worm_ui_sound_slot_batch_t& state);
void worm_ui_sound_slot_batch_result(worm_ui_sound_slot_batch_t& state, bool applied,
                                     const char* message);
void worm_ui_nuklear_render_sound_slot_batch(nk_context* context,
                                            worm_ui_sound_slot_batch_t& state,
                                            const wormedit::ui::compose_view_t& view,
                                            wormedit::ui::compose_request_t& compose, wormedit::ui::request_stamp_t& stamp, wormedit::ui::sound_import_request_t& sound_import,
                                            int window_width, int window_height);
