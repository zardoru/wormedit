#include <wormedit/core/sound_pieces.h>

#include "bmson_sound_channel_editor_internal.h"
#include "sound_event_staging.h"

#include <wormedit/core/bmson_lane_mode.h>
#include <wormedit/core/measure_editor.h>
#include <wormedit/core/sound_cuts.h>
#include <wormedit/core/sound_slice.h>
#include <wormedit/core/timing.h>

#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>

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

// The newest slicing of a sound, and the stretch of the file that the sound plays.
struct newest_slicing_t {
    [[nodiscard]] static auto find(const song_document_t& song, resource_id_t sound) -> std::optional<newest_slicing_t> {
        const auto source = std::ranges::find(song.resources, sound, &resource_entry_t::id);
        const auto* asset = source == song.resources.end() ? nullptr : song.find_audio_asset(source->asset);
        if (!asset) return std::nullopt;
        auto slicings = find_slicings(song, *source, *asset);
        const auto all = slicings;
        std::erase_if(slicings, [&](const auto& slicing) {
            return std::ranges::any_of(all, [&](const auto& other) {
                return other.folder != slicing.folder && slicing.is_inside_a_slice_of(other);
            });
        });
        if (slicings.empty()) return std::nullopt;
        return newest_slicing_t{.slicing = std::move(slicings.back()), .origin = asset->part ? asset->part->begin_frame : 0,
                                .end = asset->part ? std::optional{asset->part->end_frame} : std::nullopt};
    }

    slicing_t slicing;
    std::uint64_t origin{};
    std::optional<std::uint64_t> end;
};

auto bgm_event_ids(const chart_document_t& chart) -> std::unordered_set<std::uint64_t> {
    std::unordered_set<std::uint64_t> ids;
    for (const auto& measure : chart.measures)
        for (const auto& event : measure.bgm_events) ids.insert(event.id.value);
    return ids;
}

// Where every slice of `sound` plays when the whole sound starts at `start`.
auto events_of_sound_pieces(const song_document_t& song, const chart_document_t& chart, resource_id_t sound,
                            std::uint64_t start) -> result_t<std::vector<sound_event_t>, std::string> {
    auto pieces = find_sound_pieces(song, sound);
    if (pieces.empty()) return std::unexpected("The sound has no slices to place there.");
    const auto origin = std::ranges::find(song.resources, sound, &resource_entry_t::id)->start_frame;
    std::vector<sound_event_t> events;
    std::vector<std::uint64_t> frames;
    std::erase_if(pieces, [&](const sound_piece_t& piece) {
        if (piece.begin_frame >= origin) return false;
        // The lead-in, which plays before the start. At the chart's very beginning there is no room for it.
        const auto row = row_before_sound(chart, origin - piece.begin_frame, sound_cut_rate, start);
        if (row) events.push_back({*row, piece.sound});
        return true;
    });
    for (const auto& piece : pieces) frames.push_back(piece.begin_frame - origin);
    const auto rows = rows_of_sound_frames(chart, frames, sound_cut_rate, start);
    if (!rows) return std::unexpected(rows.error());
    for (std::size_t piece = 0; piece < pieces.size(); ++piece) events.push_back({(*rows)[piece], pieces[piece].sound});
    return events;
}

auto stage_sound_pieces(document_command_transaction_t& transaction, const place_sound_pieces_action_t& action,
                        std::vector<object_id_t>& created) -> attempt_t<document_edit_effect_t> {
    const auto* chart = transaction.read_chart(action.chart);
    const auto index = chart ? measure_index_t::from(*chart) : std::unexpected(diagnostic_list_t{});
    const auto start = index ? index->row_of(action.position) : std::nullopt;
    if (!start) return {.diagnostics = {error(diagnostic_code_t::invalid_id, "There is no such place in the chart.")}};
    const auto events = events_of_sound_pieces(transaction.current_document(), *chart, action.sound, *start);
    if (!events) return {.diagnostics = {error(diagnostic_code_t::invalid_measure, events.error())}};
    constexpr auto label = "Place slices";
    auto placed = stage_sound_events(transaction, {.chart = action.chart, .events = *events,
        .preferred_lane = action.source_lane, .replaced_events = {}, .sliced_sound = {}, .label = label});
    if (!placed.value || !placed.ok()) return {.diagnostics = std::move(placed.diagnostics)};
    created = std::move(*placed.value);
    return {.value = document_edit_effect_t{.changed = true, .command_label = label}};
}

// A stem that starts anew at a row, with the cuts and the start stored on its sound.
struct stem_start_t {
    [[nodiscard]] static auto from(const song_document_t& song, const chart_document_t& chart, object_id_t channel_id,
                                   resource_id_t sound_id, std::uint64_t row) -> std::optional<stem_start_t> {
        const auto channel = std::ranges::find(chart.sound_channels, channel_id, &sound_channel_t::id);
        const auto sound = std::ranges::find(song.resources, sound_id, &resource_entry_t::id);
        const auto index = measure_index_t::from(chart);
        if (channel == chart.sound_channels.end() || !index || sound == song.resources.end()) return std::nullopt;
        stem_start_t start{.row = row, .start_frame = sound->start_frame, .cut_frames = sound->cut_frames};
        for (const auto& other : channel->events) {
            const auto other_row = index->row_of(other.position);
            if (other_row && *other_row > row) start.next_row = std::min(start.next_row.value_or(*other_row), *other_row);
        }
        return start;
    }
    // Where the recording begins, so that its start plays at `row`; none without room for that.
    [[nodiscard]] auto first_row(const chart_document_t& chart) const -> std::optional<std::uint64_t> {
        if (!start_frame) return row;
        const auto first = row_before_sound(chart, start_frame, sound_cut_rate, row);
        return first && *first < row ? first : std::nullopt;
    }
    // Where it is cut, up to the stem's next point.
    [[nodiscard]] auto cut_rows(const chart_document_t& chart) const -> result_t<std::vector<std::uint64_t>, std::string> {
        std::vector<std::uint64_t> frames;
        if (start_frame) frames.push_back(0);
        for (const auto cut : cut_frames) frames.push_back(cut - start_frame);
        if (frames.empty()) return {};
        auto rows = rows_of_sound_frames(chart, frames, sound_cut_rate, row);
        if (!rows) return rows;
        std::erase_if(*rows, [&](auto cut) { return (cut <= row && !start_frame) || (next_row && cut >= *next_row); });
        const auto repeated = std::ranges::unique(*rows);
        rows->erase(repeated.begin(), repeated.end());
        return rows;
    }

    std::uint64_t row{};
    std::uint64_t start_frame{};
    std::vector<std::uint64_t> cut_frames;
    std::optional<std::uint64_t> next_row;
};

constexpr auto no_room_for_stem = "The stem's Start is not at the beginning of the recording, and the chart starts too "
                                  "soon for what comes before it. Place the stem later.";

// Where the copy of a stem with the given channel event is cut, or its first copy. Every start is a copy.
auto cuts_of_stem_copy(std::span<const derived_sound_slice_t> slices, std::optional<object_id_t> event)
    -> std::vector<std::uint64_t> {
    const auto is_start = [](const auto& slice) { return slice.source_begin_frame == 0; };
    auto wanted = event ? std::ranges::find_if(slices, [&](const auto& slice) {
        return std::ranges::contains(slice.events, *event);
    }) : slices.begin();
    if (wanted == slices.end()) return {};
    while (wanted != slices.begin() && !is_start(*wanted)) --wanted;
    std::vector<std::uint64_t> frames;
    for (++wanted; wanted != slices.end() && !is_start(*wanted); ++wanted) frames.push_back(wanted->source_begin_frame);
    return frames;
}

// The BGM event `event` when a stem starts anew there.
auto find_stem_start(const song_document_t& song, const chart_document_t& chart, object_id_t channel_id, object_id_t event_id)
    -> std::optional<stem_start_t> {
    const auto& channel = *std::ranges::find(chart.sound_channels, channel_id, &sound_channel_t::id);
    const auto& event = *chart.find_bgm_event(event_id);
    const auto point = std::ranges::find(channel.events, event.sound_channel_event, &sound_channel_event_t::id);
    const auto index = measure_index_t::from(chart);
    const auto row = index ? index->row_of(event.position) : std::nullopt;
    if (point == channel.events.end() || point->continuation || !event.sound || !row) return std::nullopt;
    return stem_start_t::from(song, chart, channel_id, *event.sound, *row);
}

auto refuse(document_command_transaction_t& transaction, diagnostic_list_t diagnostics) -> document_command_result_t {
    return transaction.finish_with(document_command_transaction_t::rejection(transaction.current_document().revision,
                                                                             std::move(diagnostics)));
}

// Cuts a stem that starts anew at `event`, and moves it so that the sound's start plays there. Commits.
auto cut_placed_stem(document_command_transaction_t& transaction, chart_id_t chart_id, object_id_t channel,
                     object_id_t event, std::optional<bmson_source_geometry_t> geometry = {}) -> document_command_result_t {
    const auto chart = [&]() -> const chart_document_t& { return *transaction.read_chart(chart_id); };
    const auto start = find_stem_start(transaction.current_document(), chart(), channel, event);
    if (!start) return transaction.commit("Insert BMSON stem point");
    const auto rows = start->cut_rows(chart());
    if (!rows) return transaction.reject(diagnostic_code_t::invalid_measure, rows.error());
    if (start->start_frame) {
        const auto row = start->first_row(chart());
        const auto position = row ? measure_index_t::from(chart())->position_at(*row) : std::nullopt;
        if (!position) return transaction.reject(diagnostic_code_t::invalid_measure, no_room_for_stem);
        auto point = stage_bmson_stem_point(transaction, chart_id, channel, *position, true, geometry);
        if (!point.value) return refuse(transaction, std::move(point.diagnostics));
        auto removed = stage_delete_bmson_bgm_marker(transaction, chart_id, event);
        if (!removed.value) return refuse(transaction, std::move(removed.diagnostics));
        event = *point.value;
    }
    return rows->empty() ? transaction.commit("Insert BMSON stem point") : cut_bmson_stem(transaction, chart_id, event, *rows);
}

// The transaction's result, with the events the chart did not have before.
auto finish_cut_stem(const document_history_t& history, chart_id_t chart, const std::unordered_set<std::uint64_t>& known,
                     document_command_result_t command) -> placed_sound_pieces_t {
    placed_sound_pieces_t placed{.command = std::move(command)};
    if (!placed.command.applied) return placed;
    for (const auto& measure : history.document.read_chart(chart)->measures)
        for (const auto& event : measure.bgm_events)
            if (!known.contains(event.id.value)) placed.events.push_back(event.id);
    return placed;
}

// Song time of a row in frames.
auto song_frame_at(const timing_index_t& timing, std::uint64_t row, std::uint32_t rate) -> std::optional<std::int64_t> {
    const auto seconds = timing.seconds_at_approx(row, chart_end_policy_t::extrapolate_tail);
    return seconds ? std::optional{static_cast<std::int64_t>(std::llround(*seconds * rate))} : std::nullopt;
}

} // namespace

auto find_made_slices(const song_document_t& song, resource_id_t sound) -> std::vector<made_slice_t> {
    std::vector<made_slice_t> made;
    const auto newest = newest_slicing_t::find(song, sound);
    if (!newest) return made;
    for (const auto& [slice, part] : newest->slicing.slices)
        made.push_back({part->begin_frame - newest->origin, part->end_frame - newest->origin, slice});
    return made;
}

auto find_sound_pieces(const song_document_t& song, resource_id_t sound) -> std::vector<sound_piece_t> {
    const auto newest = newest_slicing_t::find(song, sound);
    if (!newest) return {};
    const auto& [slicing, origin, end] = *newest;
    std::vector<sound_piece_t> pieces;
    for (const auto& [slice, part] : slicing.slices) {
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
    const auto timing = timing_index_t::from(chart, {.allow_bounded_clock = true});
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

auto row_before_sound(const chart_document_t& chart, std::uint64_t frames, std::uint32_t rate, std::uint64_t source_row)
    -> std::optional<std::uint64_t> {
    const auto timing = timing_index_t::from(chart, {.allow_bounded_clock = true});
    const auto beat = timing.value ? song_frame_at(*timing.value, source_row, rate) : std::nullopt;
    const auto first = timing.value ? song_frame_at(*timing.value, 0, rate) : std::nullopt;
    if (!beat || !first || *beat - *first < static_cast<std::int64_t>(frames)) return std::nullopt;
    const auto row = timing.value->row_at_approx({*beat - static_cast<std::int64_t>(frames), rate},
                                                 chart_end_policy_t::extrapolate_tail);
    return row ? std::optional{static_cast<std::uint64_t>(std::max(0.0, std::round(*row)))} : std::nullopt;
}

auto lead_in_t::from(const chart_document_t& chart, std::uint64_t frames, std::uint64_t available, std::uint32_t rate,
                     std::uint64_t source_row) -> std::optional<lead_in_t> {
    const auto timing = timing_index_t::from(chart, {.allow_bounded_clock = true});
    const auto beat = timing.value ? song_frame_at(*timing.value, source_row, rate) : std::nullopt;
    if (!beat || frames == 0) return std::nullopt;
    // Rows of a 192nd note keep the measure readable in a BMS file.
    const auto resolution = chart.divisions_per_standard_measure;
    const std::uint64_t step = resolution % 192 == 0 ? resolution / 192 : 1;
    const auto begin = timing.value->row_at_approx({*beat - static_cast<std::int64_t>(frames), rate},
        chart_end_policy_t::extrapolate_tail, {.extrapolate_before_chart = true});
    if (!begin) return std::nullopt;
    const auto distance = std::max(1.0, std::ceil((static_cast<double>(source_row) - *begin) / static_cast<double>(step)));
    // Closest to what was asked for, and one step shorter when the chart or the recording begins too late.
    for (auto steps = std::min(static_cast<std::uint64_t>(distance), source_row / step); steps > 0; --steps) {
        const auto row = source_row - steps * step;
        const auto start = song_frame_at(*timing.value, row, rate);
        if (!start || *start >= *beat) return std::nullopt;
        const auto length = static_cast<std::uint64_t>(*beat - *start);
        if (length <= available) return lead_in_t{.row = row, .frames = length};
    }
    return std::nullopt;
}

auto drawn_pieces_t::of_sound(const song_document_t& song, const chart_document_t& chart, resource_id_t sound,
                              std::uint64_t row) -> result_t<drawn_pieces_t, std::string> {
    if (find_sound_pieces(song, sound).empty()) return drawn_pieces_t{.rows = {row}};
    const auto events = events_of_sound_pieces(song, chart, sound, row);
    if (!events) return std::unexpected(events.error());
    drawn_pieces_t drawn;
    for (const auto& event : *events) drawn.rows.push_back(event.row);
    std::ranges::sort(drawn.rows);
    return drawn;
}

auto drawn_pieces_t::of_stem(const song_document_t& song, chart_id_t chart_id, object_id_t channel, local_position_t target,
                             bool prefer_restart, std::optional<bmson_source_geometry_t> geometry)
    -> result_t<drawn_pieces_t, std::string> {
    const auto planned = stem_point_plan_t::from(song, chart_id, channel, target, prefer_restart, geometry);
    if (const auto* refused = std::get_if<document_command_result_t>(&planned))
        return std::unexpected(refused->diagnostics.front().message);
    const auto& plan = std::get<stem_point_plan_t>(planned);
    const auto& chart = song.charts[plan.chart_offset];
    const auto start = stem_start_t::from(song, chart, channel, plan.sound, plan.row);
    if (!plan.restarts || !start) return drawn_pieces_t{.rows = {plan.row}, .continues = !plan.restarts};
    const auto first = start->first_row(chart);
    if (!first) return std::unexpected(no_room_for_stem);
    auto rows = start->cut_rows(chart);
    if (!rows) return std::unexpected(rows.error());
    drawn_pieces_t drawn{.rows = {*first}};
    drawn.rows.insert(drawn.rows.end(), rows->begin(), rows->end());
    return drawn;
}

auto place_sound_pieces(document_command_transaction_t& transaction, const place_sound_pieces_action_t& action)
    -> placed_sound_pieces_t {
    placed_sound_pieces_t placed;
    placed.command = transaction.finish_execution(stage_sound_pieces(transaction, action, placed.events));
    if (!placed.command.applied) placed.events.clear();
    return placed;
}

auto play_slices(document_history_t& history, const play_slices_action_t& action) -> document_command_result_t {
    constexpr auto label = "Place slices";
    document_command_transaction_t transaction(history);
    auto placed = stage_sound_events(transaction, {.chart = action.chart, .events = action.events, .preferred_lane = {},
        .replaced_events = action.replaced_events, .sliced_sound = action.sliced_sound, .label = label});
    if (!placed.value || !placed.ok()) return refuse(transaction, std::move(placed.diagnostics));
    return transaction.commit(label);
}

auto insert_bmson_cut_stem(document_history_t& history, chart_id_t chart_id, object_id_t channel_id,
                           local_position_t target, bool prefer_restart, std::optional<bmson_source_geometry_t> geometry)
    -> placed_sound_pieces_t {
    const auto* original = history.document.read_chart(chart_id);
    const auto known = original ? bgm_event_ids(*original) : std::unordered_set<std::uint64_t>{};
    document_command_transaction_t transaction(history);
    auto point = stage_bmson_stem_point(transaction, chart_id, channel_id, target, prefer_restart, geometry);
    return finish_cut_stem(history, chart_id, known,
        point.value ? cut_placed_stem(transaction, chart_id, channel_id, *point.value, geometry)
                    : refuse(transaction, std::move(point.diagnostics)));
}

auto recut_bmson_stem(document_history_t& history, chart_id_t chart_id, object_id_t event_id,
                      std::vector<std::uint64_t> cut_frames) -> placed_sound_pieces_t {
    const auto* chart = history.document.read_chart(chart_id);
    const auto* event = chart ? chart->find_bgm_event(event_id) : nullptr;
    const auto channel = !event ? std::vector<sound_channel_t>::const_iterator{}
        : std::ranges::find_if(chart->sound_channels, [&](const auto& candidate) {
              return std::ranges::contains(candidate.events, event->sound_channel_event, &sound_channel_event_t::id);
          });
    document_command_transaction_t transaction(history);
    if (!event || !event->sound || channel == chart->sound_channels.end() || channel->events.size() != 1)
        return {.command = transaction.reject(diagnostic_code_t::invalid_id, "The stem to cut is not in this chart.")};
    const auto known = bgm_event_ids(*chart);
    auto cuts = stage_sound_cuts(transaction, {.sound = *event->sound, .cut_frames = std::move(cut_frames)});
    return finish_cut_stem(history, chart_id, known,
        cuts.value ? cut_placed_stem(transaction, chart_id, channel->id, event_id)
                   : refuse(transaction, std::move(cuts.diagnostics)));
}

auto save_bmson_stem_cuts(document_history_t& history, chart_id_t chart, resource_id_t sound,
                          std::vector<std::uint64_t> cut_frames) -> document_command_result_t {
    const auto bindings = bmson_lane_mode_resource_bindings(history.document, chart);
    const auto binding = std::ranges::find(bindings, sound, &bmson_channel_resource_binding_t::resource);
    document_command_transaction_t transaction(history);
    if (binding == bindings.end() || binding->ambiguous)
        return transaction.reject(diagnostic_code_t::invalid_id, "Several channels of the chart play this sound.");
    auto cuts = stage_sound_cuts(transaction, {.sound = sound, .cut_frames = std::move(cut_frames)});
    if (!cuts.value) return refuse(transaction, std::move(cuts.diagnostics));
    auto channel = binding->channel ? attempt_t<object_id_t>{.value = *binding->channel}
                                    : stage_bmson_sound_channel(transaction, chart, sound);
    if (!channel.value) return refuse(transaction, std::move(channel.diagnostics));
    auto lane = stage_bmson_stem_lane(transaction, chart, *channel.value);
    if (!lane.value) return refuse(transaction, std::move(lane.diagnostics));
    return transaction.commit("Cut new copies of a stem");
}

auto keep_bmson_stem_cuts(document_history_t& history, chart_id_t chart_id, object_id_t channel_id,
                          std::optional<object_id_t> bgm_event) -> document_command_result_t {
    const auto* chart = history.document.read_chart(chart_id);
    const auto refuse_with = [&](std::string message) {
        return document_command_transaction_t::rejection(history.document.revision, diagnostic_code_t::invalid_id,
                                                         std::move(message));
    };
    const auto bindings = bmson_lane_mode_resource_bindings(history.document, chart_id);
    const auto binding = std::ranges::find(bindings, std::optional{channel_id}, &bmson_channel_resource_binding_t::channel);
    if (!chart || binding == bindings.end() || binding->ambiguous) return refuse_with("The stem is not in this chart.");
    const auto& channel = *std::ranges::find(chart->sound_channels, channel_id, &sound_channel_t::id);
    if (channel.source_clip.begin_frame != 0)
        return refuse_with("The stem plays only a part of its file, so its cuts cannot be kept.");
    const auto slices = derive_sound_channel_slices(*chart, channel, sound_cut_rate);
    if (!slices) return refuse_with(slices.diagnostics.front().message);
    const auto* event = bgm_event ? chart->find_bgm_event(*bgm_event) : nullptr;
    auto frames = cuts_of_stem_copy(slices.slices, event ? event->sound_channel_event : std::nullopt);
    if (frames.empty()) return refuse_with("This copy of the stem has no cuts to keep.");
    return apply_sound_cuts(history, {.sound = binding->resource, .cut_frames = std::move(frames)});
}

} // namespace wormedit
