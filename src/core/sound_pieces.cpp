#include <wormedit/core/sound_pieces.h>

#include "bmson_sound_channel_editor_internal.h"
#include "sound_event_staging.h"

#include <wormedit/core/measure_editor.h>
#include <wormedit/core/timing.h>

#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace wormedit {
namespace {

// The slices one use of Slice made: they share a folder of their own.
struct slicing_t {
    std::filesystem::path folder;
    std::uint64_t begin_frame{}, end_frame{};
    std::vector<std::pair<resource_id_t, const audio_part_t*>> slices;

    void add(resource_id_t sound, const audio_part_t& part) {
        begin_frame = slices.empty() ? part.begin_frame : std::min(begin_frame, part.begin_frame);
        end_frame = std::max(end_frame, part.end_frame);
        slices.emplace_back(sound, &part);
    }
    // This slicing cut up one slice of `other`, and not the sound they both come from.
    [[nodiscard]] auto is_inside_a_slice_of(const slicing_t& other) const -> bool {
        return other.slices.size() > 1 && std::ranges::any_of(other.slices, [&](const auto& slice) {
            return slice.second->begin_frame <= begin_frame && end_frame <= slice.second->end_frame;
        });
    }
};

// Every slicing of the stretch of `source`'s file that `source` plays, oldest first.
auto find_slicings(const song_document_t& song, const resource_entry_t& source, const audio_asset_t& source_asset)
    -> std::vector<slicing_t> {
    std::unordered_map<std::uint64_t, const audio_asset_t*> assets;
    for (const auto& asset : song.audio_assets)
        if (asset.part && asset.part->file == source_asset.file_path()) assets.emplace(asset.id.value, &asset);
    std::vector<slicing_t> slicings;
    if (assets.empty()) return slicings;
    const auto is_in_source = [&](const audio_part_t& part) {
        return !source_asset.part || (source_asset.part->begin_frame <= part.begin_frame &&
                                      part.end_frame <= source_asset.part->end_frame);
    };
    for (const auto& resource : song.resources) {
        const auto asset = assets.find(resource.asset.value);
        if (asset == assets.end() || resource.id == source.id || !is_in_source(*asset->second->part)) continue;
        const auto folder = asset->second->source_path.parent_path();
        auto slicing = std::ranges::find(slicings, folder, &slicing_t::folder);
        if (slicing == slicings.end()) slicing = slicings.insert(slicings.end(), {.folder = folder});
        slicing->add(resource.id, *asset->second->part);
    }
    return slicings;
}

auto bgm_event_ids(const chart_document_t& chart) -> std::unordered_set<std::uint64_t> {
    std::unordered_set<std::uint64_t> ids;
    for (const auto& measure : chart.measures)
        for (const auto& event : measure.bgm_events) ids.insert(event.id.value);
    return ids;
}

auto stage_sound_pieces(document_command_transaction_t& transaction, const place_sound_pieces_action_t& action,
                        std::vector<object_id_t>& created) -> attempt_t<document_edit_effect_t> {
    const auto pieces = find_sound_pieces(transaction.current_document(), action.sound);
    const auto* chart = transaction.read_chart(action.chart);
    const auto index = chart ? measure_index_t::from(*chart) : std::unexpected(diagnostic_list_t{});
    const auto start = index ? index->row_of(action.position) : std::nullopt;
    if (pieces.empty() || !start)
        return {.diagnostics = {error(diagnostic_code_t::invalid_id, "The sound has no slices to place there.")}};
    const auto& sounds = transaction.current_document().resources;
    const auto origin = std::ranges::find(sounds, action.sound, &resource_entry_t::id)->start_frame;
    std::vector<std::uint64_t> frames;
    for (const auto& piece : pieces) frames.push_back(piece.begin_frame - std::min(origin, piece.begin_frame));
    const auto rows = rows_of_sound_frames(*chart, frames, sound_cut_rate, *start);
    if (!rows) return {.diagnostics = {error(diagnostic_code_t::invalid_measure, rows.error())}};
    std::vector<sound_event_t> events;
    for (std::size_t piece = 0; piece < pieces.size(); ++piece) events.push_back({(*rows)[piece], pieces[piece].sound});
    constexpr auto label = "Place slices";
    auto placed = stage_sound_events(transaction, {.chart = action.chart, .events = events,
        .preferred_lane = action.source_lane, .replaced_event = std::nullopt, .label = label});
    if (!placed.value || !placed.ok()) return {.diagnostics = std::move(placed.diagnostics)};
    created = std::move(*placed.value);
    return {.value = document_edit_effect_t{.changed = true, .command_label = label}};
}

// The rows where the stem is cut from its new point on: none when the point continues the stem.
auto stem_cut_rows(const song_document_t& song, const chart_document_t& chart, object_id_t channel_id,
                   object_id_t start_event) -> result_t<std::vector<std::uint64_t>, std::string> {
    const auto& channel = *std::ranges::find(chart.sound_channels, channel_id, &sound_channel_t::id);
    const auto& start = *chart.find_bgm_event(start_event);
    const auto point = std::ranges::find(channel.events, start.sound_channel_event, &sound_channel_event_t::id);
    const auto sound = std::ranges::find(song.resources, start.sound, &resource_entry_t::id);
    const auto index = measure_index_t::from(chart);
    if (point == channel.events.end() || point->continuation || !index || sound == song.resources.end() ||
        sound->cut_frames.empty()) return {};
    const auto row = *index->row_of(start.position);
    auto rows = rows_of_sound_frames(chart, sound->cut_frames, sound_cut_rate, row);
    if (!rows) return rows;
    std::optional<std::uint64_t> next;
    for (const auto& event : channel.events) {
        const auto other = index->row_of(event.position);
        if (other && *other > row) next = std::min(next.value_or(*other), *other);
    }
    std::erase_if(*rows, [&](auto cut) { return cut <= row || (next && cut >= *next); });
    const auto repeated = std::ranges::unique(*rows);
    rows->erase(repeated.begin(), repeated.end());
    return rows;
}

} // namespace

auto find_sound_pieces(const song_document_t& song, resource_id_t sound) -> std::vector<sound_piece_t> {
    const auto source = std::ranges::find(song.resources, sound, &resource_entry_t::id);
    const auto* asset = source == song.resources.end() ? nullptr : song.find_audio_asset(source->asset);
    if (!asset) return {};
    auto slicings = find_slicings(song, *source, *asset);
    const auto all = slicings;
    std::erase_if(slicings, [&](const auto& slicing) {
        return std::ranges::any_of(all, [&](const auto& other) {
            return other.folder != slicing.folder && slicing.is_inside_a_slice_of(other);
        });
    });
    if (slicings.empty()) return {};
    const auto origin = asset->part ? asset->part->begin_frame : 0;
    const auto end = asset->part ? std::optional{asset->part->end_frame} : std::nullopt;
    std::vector<sound_piece_t> pieces;
    for (const auto& [slice, part] : slicings.back().slices) {
        pieces.push_back({part->begin_frame - origin, slice});
        for (const auto frame : part->repeat_frames)
            if (frame >= origin && (!end || frame < *end)) pieces.push_back({frame - origin, slice});
    }
    std::ranges::stable_sort(pieces, {}, &sound_piece_t::begin_frame);
    // Copies made for overlapping repeats all play the same stretch.
    const auto copies = std::ranges::unique(pieces, {}, &sound_piece_t::begin_frame);
    pieces.erase(copies.begin(), copies.end());
    return pieces;
}

auto rows_of_sound_frames(const chart_document_t& chart, std::span<const std::uint64_t> frames, std::uint32_t rate,
                          std::optional<std::uint64_t> source_row) -> result_t<std::vector<std::uint64_t>, std::string> {
    const auto timing = timing_index_t::from(chart);
    const auto start = timing.value && source_row
        ? timing.value->seconds_at_approx(*source_row, chart_end_policy_t::extrapolate_tail) : std::optional{0.0};
    if (!timing.value || !start)
        return std::unexpected("The chart's timing has errors, so slices cannot be placed in it.");
    const auto start_frame = std::llround(*start * rate);
    std::vector<std::uint64_t> rows;
    rows.reserve(frames.size());
    for (const auto frame : frames) {
        const auto row = timing.value->row_at_approx({start_frame + static_cast<std::int64_t>(frame), rate},
            chart_end_policy_t::extrapolate_tail, {.extrapolate_before_chart = true});
        if (!row) return std::unexpected("A slice falls outside the chart's timing.");
        rows.push_back(static_cast<std::uint64_t>(std::max(0.0, std::round(*row))));
    }
    return rows;
}

auto place_sound_pieces(document_command_transaction_t& transaction, const place_sound_pieces_action_t& action)
    -> placed_sound_pieces_t {
    placed_sound_pieces_t placed;
    placed.command = transaction.finish_execution(stage_sound_pieces(transaction, action, placed.events));
    if (!placed.command.applied) placed.events.clear();
    return placed;
}

auto insert_bmson_cut_stem(document_history_t& history, chart_id_t chart_id, object_id_t channel_id,
                           local_position_t target, bool prefer_restart, std::optional<bmson_source_geometry_t> geometry)
    -> placed_sound_pieces_t {
    const auto* original = history.document.read_chart(chart_id);
    const auto known = original ? bgm_event_ids(*original) : std::unordered_set<std::uint64_t>{};
    document_command_transaction_t transaction(history);
    auto start = stage_bmson_stem_point(transaction, chart_id, channel_id, target, prefer_restart, geometry);
    if (!start.value)
        return {.command = document_command_transaction_t::rejection(history.document.revision, std::move(start.diagnostics))};
    const auto rows = stem_cut_rows(transaction.current_document(), *transaction.read_chart(chart_id), channel_id, *start.value);
    if (!rows) return {.command = transaction.reject(diagnostic_code_t::invalid_measure, rows.error())};
    placed_sound_pieces_t placed;
    placed.command = rows->empty() ? transaction.commit("Insert BMSON stem point")
                                   : cut_bmson_stem(transaction, chart_id, *start.value, *rows);
    if (!placed.command.applied) return placed;
    for (const auto& measure : history.document.read_chart(chart_id)->measures)
        for (const auto& event : measure.bgm_events)
            if (!known.contains(event.id.value)) placed.events.push_back(event.id);
    return placed;
}

} // namespace wormedit
