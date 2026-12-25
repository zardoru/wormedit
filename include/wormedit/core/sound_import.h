#pragma once

#include <wormedit/core/bms36.h>
#include <wormedit/core/command.h>
#include <wormedit/core/resource_assignment.h>

#include <string>
#include <optional>
#include <cstddef>
#include <vector>

namespace wormedit {

struct bulk_sound_import_entry_t {
    // role is forced to sample; the catalog role set is derived from `kind`.
    import_resource_asset_action_t asset;
    sound_kind_t kind{sound_kind_t::keysound};
    std::vector<std::string> tags;
};

struct bulk_sound_import_group_t {
    std::string name;
    std::optional<sound_group_id_t> existing_group;
    // Indexes into the entries vector; each entry belongs to at most one group.
    std::vector<std::size_t> entry_indexes;
};

// Plays an imported entry (an index into the entries vector) at an absolute chart row.
struct imported_sound_event_t {
    std::uint64_t row{};
    std::size_t entry{};
};

struct bulk_sound_import_action_t {
    // Chart that receives stems as BMSON sound channels. Empty, or a chart
    // that is not BMSON, registers stems as catalog sounds only.
    chart_id_t chart;
    std::vector<bulk_sound_import_entry_t> entries;
    std::vector<bulk_sound_import_group_t> groups;
    // BGM events for the imported sounds, in the first empty BGM column. Those that share a row
    // continue in the next empty ones. The chart grows as far as the last one.
    std::vector<imported_sound_event_t> bgm_events;
    // The BGM events whose sound `bgm_events` play instead: they go in the same history step.
    std::vector<object_id_t> replaced_events;
    // The sound that the entries are slices of. When a BMSON chart does not play it as a stem, or no
    // longer does, its column becomes an ordinary one, where Draw puts down the slices.
    std::optional<resource_id_t> sliced_sound;
};

// Registers 1..1295 probed audio files as assets and resources in one history
// step, in list order. BMS WAV identifiers are allocated as one contiguous run
// when possible, or in the fewest largest free ranges while preserving order.
// Entries assigned to a group receive their own contiguous WAV ID run, and the
// group edits commit with the import in the same history step.
// Each stem imported into a BMSON chart also gets an empty sound channel and
// an explicitly linked empty BGM lane. It has no event or measure marker until
// the user places one. The caller copies files and reserves consecutive asset
// IDs from `next_resource_asset_id` for copied entries as for a single import.
// `bgm_events` are placed in the same history step.
// One invalid entry (or duplicate source path) rejects the whole batch and
// leaves the document alone.
[[nodiscard]] auto apply_bulk_sound_import(document_history_t& history,
                                           const bulk_sound_import_action_t& action)
    -> document_command_result_t;

} // namespace wormedit
