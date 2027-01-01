#include "bms_writer_metadata.h"
#include "bms_writer_internal.h"
#include "../core/text_util.h"
#include <wormedit/core/metadata_inheritance.h>
#include <algorithm>
#include <charconv>
#include <limits>
#include <utility>

namespace wormedit::bms_writer_detail {

using text_util::ascii_upper;
using text_util::is_valid_utf8;

namespace {

struct effective_metadata_source_t {
    std::size_t source_order{};
    bool branch_scoped{};
};

struct metadata_source_state_t {
    bool has_branch_player{};
    std::optional<effective_metadata_source_t> title;
    std::optional<effective_metadata_source_t> artist;
    std::optional<effective_metadata_source_t> offset;
    std::map<std::size_t, std::string> branch_edits;
    std::set<std::size_t> source_orders;
};

auto collect_bms_metadata_groups(const song_document_t& song, const chart_document_t& chart)
    -> std::vector<const format_metadata_t*> {
    std::vector<const format_metadata_t*> groups;
    const auto append = [&](const auto& source_groups) {
        for (const auto& group : source_groups)
            if (group.family == format_family_t::bms && !group.ordered_fields.empty())
                groups.push_back(&group);
    };
    append(song.metadata.format_groups);
    append(chart.metadata.format_groups);
    return groups;
}

auto bms_player_value(const lane_layout_t& layout) -> std::string {
    if (layout.profile_id.starts_with("pms-")) return "3";
    const auto has_right_stage = std::ranges::any_of(
        layout.lanes, [](const auto& lane) { return lane.stage == stage_group_t::right; });
    return layout.split_stage || has_right_stage ? "2" : "1";
}

auto derive_playlevel_from_rating(const chart_document_t& chart,
                                  std::vector<bms_write_diagnostic_t>& diagnostics)
    -> std::optional<std::uint32_t> {
    if (!chart.metadata.rating) return std::nullopt;
    const auto rating = *chart.metadata.rating;
    if (rating.denominator != 0 && rating.numerator >= 0 &&
        static_cast<std::uint64_t>(rating.numerator) % rating.denominator == 0 &&
        static_cast<std::uint64_t>(rating.numerator) / rating.denominator <= UINT32_MAX)
        return static_cast<std::uint32_t>(
            static_cast<std::uint64_t>(rating.numerator) / rating.denominator);
    warn(diagnostics, bms_write_diagnostic_code_t::lossy_transform,
         "chart rating cannot be represented as an integral BMS PLAYLEVEL",
         "$.charts[].metadata.rating");
    return std::nullopt;
}

auto is_branch_metadata_field(const branch_tree_analysis_t& tree,
                              const format_metadata_t& group, std::size_t field_index) -> bool {
    if (group.family != format_family_t::bms || field_index >= group.ordered_field_source_orders.size())
        return false;
    return tree.branch_source_orders.contains(group.ordered_field_source_orders[field_index]);
}

auto is_retained_playlevel_current(const std::vector<const format_metadata_t*>& groups,
                                std::optional<std::uint32_t> projected,
                                bool& found) -> bool {
    bool matches = true;
    for (const auto* group : groups) {
        for (const auto& [token, value] : group->ordered_fields) {
            if (ascii_upper(token) != "PLAYLEVEL") continue;
            found = true;
            if (!projected) continue;
            const auto trimmed = trim_ascii_whitespace(value);
            std::uint32_t parsed{};
            const auto [end, error] =
                std::from_chars(trimmed.data(), trimmed.data() + trimmed.size(), parsed);
            if (error != std::errc{} || end != trimmed.data() + trimmed.size() ||
                parsed != *projected)
                matches = false;
        }
    }
    return matches;
}

void record_metadata_source_field(const format_metadata_t& group, std::size_t field_index,
                                  const branch_tree_analysis_t& tree,
                                  const branch_tree_analysis_t& retained_tree,
                                  metadata_source_state_t& state,
                                  std::optional<std::size_t>& previous) {
    const auto& [token, value] = group.ordered_fields[field_index];
    if (!is_safe_metadata_token(token))
        fail(bms_write_diagnostic_code_t::invalid_document,
             "retained BMS metadata contains an unsafe command token",
             "$.metadata.format_groups[].ordered_fields[]");
    if (field_index >= group.ordered_field_source_orders.size()) return;
    const auto order = group.ordered_field_source_orders[field_index];
    const auto source = retained_tree.metadata_fields.find(order);
    if ((previous && order <= *previous) || !state.source_orders.insert(order).second ||
        source == retained_tree.metadata_fields.end() || ascii_upper(token) != source->second.token)
        fail(bms_write_diagnostic_code_t::branch_provenance,
             "retained BMS metadata source order or command token does not identify one unique source statement",
             "$.metadata.format_groups[].ordered_fields[]");
    previous = order;
    const bool branch = is_branch_metadata_field(tree, group, field_index);
    const auto normalized = ascii_upper(token);
    if (branch) {
        const auto branch_field = tree.branch_metadata_fields.find(order);
        if (branch_field == tree.branch_metadata_fields.end() ||
            normalized != branch_field->second.token)
            fail(bms_write_diagnostic_code_t::branch_provenance,
                 "branch metadata source identity does not match its retained source statement",
                 "$.metadata.format_groups[].ordered_fields[]");
        if (has_line_break_or_nul(value) || !is_valid_utf8(value))
            fail(bms_write_diagnostic_code_t::branch_provenance,
                 "edited branch metadata must be valid UTF-8 single-line text",
                 "$.metadata.format_groups[].ordered_fields[]");
        if (value != branch_field->second.value) state.branch_edits.insert_or_assign(order, value);
    }
    auto retain_last = [&](auto& target) {
        if (!target || order >= target->source_order) target = effective_metadata_source_t{order, branch};
    };
    if (normalized == "PLAYER") state.has_branch_player = state.has_branch_player || branch;
    else if (normalized == "TITLE") retain_last(state.title);
    else if (normalized == "ARTIST") retain_last(state.artist);
    else if (normalized == "OFFSET") retain_last(state.offset);
}

auto collect_metadata_source_state(const std::vector<const format_metadata_t*>& groups,
                                   const branch_tree_analysis_t& tree,
                                   const branch_tree_analysis_t& retained_tree)
    -> metadata_source_state_t {
    metadata_source_state_t state;
    for (const auto* group : groups) {
        std::optional<std::size_t> previous;
        for (std::size_t index = 0; index < group->ordered_fields.size(); ++index)
            record_metadata_source_field(*group, index, tree, retained_tree, state, previous);
    }
    return state;
}

auto route_projected_branch_metadata(
    std::string_view token, const std::optional<effective_metadata_source_t>& source,
    std::string_view projected_value, const branch_tree_analysis_t& tree,
    std::map<std::size_t, std::string>& edits) -> bool {
    if (!source || !source->branch_scoped) return false;
    const auto retained = tree.branch_metadata_fields.find(source->source_order);
    if (retained == tree.branch_metadata_fields.end() || retained->second.token != token)
        fail(bms_write_diagnostic_code_t::branch_provenance,
             "projected branch metadata has no unique retained source statement", "$.metadata");
    if (projected_value == trim_ascii_whitespace(retained->second.value)) return true;
    const auto edit = edits.find(source->source_order);
    if (edit != edits.end() && trim_ascii_whitespace(edit->second) != projected_value)
        fail(bms_write_diagnostic_code_t::branch_provenance,
             "normalized and source-field edits disagree for the same branch metadata statement",
             "$.metadata");
    if (edit == edits.end()) edits.emplace(source->source_order, std::string(projected_value));
    return true;
}

struct metadata_output_context_t {
    const chart_document_t& chart;
    const branch_tree_analysis_t& tree;
    const std::vector<const format_metadata_t*>& groups;
    std::vector<bms_write_diagnostic_t>& diagnostics;
    std::string_view player;
    std::string_view title;
    std::string_view artist;
    std::string_view offset;
    std::optional<std::uint32_t> playlevel;
    bool has_ordered_playlevel{};
    bool has_branch_player{};
    bool title_is_branch{};
    bool artist_is_branch{};
    bool offset_is_branch{};
    std::optional<effective_metadata_source_t> last_offset;
    std::vector<std::string> output;
    bool player_emitted{};
    bool title_emitted{};
    bool artist_emitted{};
    bool offset_emitted{};
};

auto has_retained_root_player(const metadata_output_context_t& context) -> bool {
    for (const auto* group : context.groups) {
        for (std::size_t index = 0; index < group->ordered_fields.size(); ++index) {
            if (!is_branch_metadata_field(context.tree, *group, index) &&
                ascii_upper(group->ordered_fields[index].first) == "PLAYER")
                return true;
        }
    }
    return false;
}

auto is_explicit_extra_metadata(const metadata_output_context_t& context, std::string_view token) -> bool {
    return std::ranges::any_of(inherited_metadata_fields, [&](const auto& field) {
        return field.field != inherited_metadata_field_t::title && field.field != inherited_metadata_field_t::artist &&
            field.bms_key == token && context.chart.metadata.overrides.value(field.field).has_value();
    });
}
void append_explicit_metadata(metadata_output_context_t& context) {
    for (const auto& field : inherited_metadata_fields) {
        if (field.field == inherited_metadata_field_t::title || field.field == inherited_metadata_field_t::artist || field.bms_key.empty()) continue;
        const auto& value = context.chart.metadata.overrides.value(field.field);
        if (!value) continue;
        if (std::ranges::any_of(context.tree.branch_metadata_fields, [&](const auto& source) {
            return source.second.token == field.bms_key;
        })) fail(bms_write_diagnostic_code_t::unsupported_branch_policy,
            "Overriding conditional " + std::string{field.bms_key} + " requires explicit flatten_active.", "$.charts[].metadata.overrides");
        context.output.emplace_back("#" + std::string{field.bms_key} + " " + *value);
    }
}

auto is_retained_metadata_suppressed(const metadata_output_context_t& context,
    std::size_t group_index, std::size_t field_index) -> bool {
    const auto& group = *context.groups[group_index];
    return is_branch_metadata_field(context.tree, group, field_index) ||
        is_explicit_extra_metadata(context, ascii_upper(group.ordered_fields[field_index].first));
}

auto metadata_field_output(metadata_output_context_t& context, std::size_t group_index,
                           std::size_t field_index) -> std::optional<std::string> {
    const auto& fields = context.groups[group_index]->ordered_fields;
    if (is_retained_metadata_suppressed(context, group_index, field_index)) return std::nullopt;
    const auto& [token, retained_value] = fields[field_index];
    const auto upper_token = ascii_upper(token);
    const auto path = "$.metadata.format_groups[" + std::to_string(group_index) +
                      "].ordered_fields[" + std::to_string(field_index) + "]";
    if (!is_safe_metadata_token(token) ||
        (upper_token != "PLAYER" && generated_or_channel_token(token)))
        fail(bms_write_diagnostic_code_t::invalid_document,
             "retained BMS metadata contains an unsafe or writer-owned command token", path);
    std::string value = retained_value;
    if (upper_token == "PLAYER") {
        if (context.player_emitted) {
            warn(context.diagnostics, bms_write_diagnostic_code_t::lossy_transform,
                 "duplicate retained PLAYER metadata was collapsed to one canonical value", path);
            return std::nullopt;
        }
        value = " " + std::string(context.player);
        context.player_emitted = true;
    } else if (upper_token == "TITLE") {
        if (context.title_emitted) {
            warn(context.diagnostics, bms_write_diagnostic_code_t::lossy_transform,
                 "duplicate retained TITLE metadata was collapsed to its effective value", path);
            return std::nullopt;
        }
        if (!context.title_is_branch) value = context.title;
        context.title_emitted = true;
    } else if (upper_token == "ARTIST") {
        if (context.artist_emitted) {
            warn(context.diagnostics, bms_write_diagnostic_code_t::lossy_transform,
                 "duplicate retained ARTIST metadata was collapsed to its effective value", path);
            return std::nullopt;
        }
        if (!context.artist_is_branch) value = context.artist;
        context.artist_emitted = true;
    } else if (upper_token == "OFFSET") {
        if (!context.offset_is_branch) value = context.offset;
        context.offset_emitted = true;
    }
    if (has_line_break_or_nul(value) || !is_valid_utf8(value))
        fail(bms_write_diagnostic_code_t::invalid_document,
             "retained BMS metadata values must be valid UTF-8 single-line text", path);
    std::string line = "#" + token;
    if (value.empty() || (value.front() != ' ' && value.front() != '\t')) line.push_back(' ');
    line += value;
    return line;
}

auto emit_metadata_header(metadata_output_context_t context) -> std::vector<std::string> {
    if (!has_retained_root_player(context) && !context.has_branch_player)
        context.output.emplace_back("#PLAYER " + std::string(context.player));
    std::size_t next_unmodeled = 0;
    const auto& unmodeled = context.tree.root_unmodeled_lines;
    // Copies comments and unknown headers that precede `before` in the source.
    const auto flush_unmodeled = [&](std::size_t before) {
        while (next_unmodeled < unmodeled.size() && unmodeled[next_unmodeled].source_order < before) {
            if (can_emit_unmodeled_root_line(unmodeled[next_unmodeled].text))
                context.output.push_back(unmodeled[next_unmodeled].text);
            ++next_unmodeled;
        }
    };
    for (std::size_t group = 0; group < context.groups.size(); ++group) {
        const auto& orders = context.groups[group]->ordered_field_source_orders;
        for (std::size_t field = 0; field < context.groups[group]->ordered_fields.size(); ++field) {
            if (field < orders.size()) flush_unmodeled(orders[field]);
            if (auto line = metadata_field_output(context, group, field))
                context.output.push_back(std::move(*line));
        }
    }
    flush_unmodeled(std::numeric_limits<std::size_t>::max());
    if (!context.title_emitted && !context.title.empty() && !context.title_is_branch)
        context.output.emplace_back("#TITLE " + std::string(context.title));
    if (!context.artist_emitted && !context.artist.empty() && !context.artist_is_branch)
        context.output.emplace_back("#ARTIST " + std::string(context.artist));
    if (!context.offset_emitted && !context.last_offset &&
        context.chart.beat_zero_audio_offset_seconds.numerator != 0)
        context.output.emplace_back("#OFFSET " + std::string(context.offset));
    if (!context.has_ordered_playlevel && context.playlevel)
        context.output.emplace_back("#PLAYLEVEL " + std::to_string(*context.playlevel));
    append_explicit_metadata(context);
    return context.output;
}

} // namespace

auto metadata_labels_t::from(const song_metadata_t& song, const chart_metadata_t& chart) -> metadata_labels_t {
    auto title = std::string{chart.overrides.resolve(inherited_metadata_field_t::title,
        song.title.empty() ? chart.name : song.title)};
    auto artist = std::string{chart.overrides.resolve(inherited_metadata_field_t::artist,
        song.artist.empty() ? chart.author : song.artist)};
    if (has_line_break_or_nul(title) || has_line_break_or_nul(artist) ||
        has_edge_whitespace(title) || has_edge_whitespace(artist) || !is_valid_utf8(title) ||
        !is_valid_utf8(artist))
        fail(bms_write_diagnostic_code_t::invalid_document,
             "BMS title and artist must be valid UTF-8 single-line values without edge whitespace",
             "$.metadata");
    return {.title = std::move(title), .artist = std::move(artist)};
}

auto metadata_header_t::from(const song_document_t& song, const chart_document_t& chart,
                             const lane_layout_t& layout, const branch_write_state_t& branches,
                             const metadata_labels_t& labels, std::vector<bms_write_diagnostic_t>& diagnostics)
    -> metadata_header_t {
    const auto& branch_tree = branches.tree;
    const auto& [title, artist] = labels;
    const auto player_value = bms_player_value(layout);
    auto bms_metadata_groups = collect_bms_metadata_groups(song, chart);
    const auto offset_decimal = exact_signed_decimal(chart.beat_zero_audio_offset_seconds, "$.charts[].beat_zero_audio_offset_seconds");
    if (chart.beat_zero_audio_offset_seconds.numerator != 0)
        warn(diagnostics, bms_write_diagnostic_code_t::lossy_transform,
             "OFFSET is a Wormedit BMS extension and may be ignored by other players",
             "$.charts[].beat_zero_audio_offset_seconds");
    const auto playlevel_from_rating = derive_playlevel_from_rating(chart, diagnostics);
    bool has_ordered_playlevel = false;
    const bool ordered_playlevel_matches_rating =
        is_retained_playlevel_current(bms_metadata_groups, playlevel_from_rating,
                                   has_ordered_playlevel);
    if (has_ordered_playlevel && playlevel_from_rating && !ordered_playlevel_matches_rating)
        warn(diagnostics, bms_write_diagnostic_code_t::lossy_transform,
             "chart rating differs from retained PLAYLEVEL; retained source metadata takes precedence",
             "$.charts[].metadata.rating");
    auto metadata_sources = collect_metadata_source_state(bms_metadata_groups, branch_tree,
                                                           branches.retained_tree);
    auto& has_branch_player_field = metadata_sources.has_branch_player;
    auto& last_title_source = metadata_sources.title;
    auto& last_artist_source = metadata_sources.artist;
    auto& last_offset_source = metadata_sources.offset;
    auto& branch_metadata_edits = metadata_sources.branch_edits;
    const bool title_is_branch_projection = route_projected_branch_metadata(
        "TITLE", last_title_source, title, branch_tree, branch_metadata_edits);
    const bool artist_is_branch_projection = route_projected_branch_metadata(
        "ARTIST", last_artist_source, artist, branch_tree, branch_metadata_edits);
    const bool offset_is_branch_projection = route_projected_branch_metadata(
        "OFFSET", last_offset_source, offset_decimal, branch_tree, branch_metadata_edits);
    return {.lines = emit_metadata_header({.chart = chart,
        .tree = branch_tree, .groups = bms_metadata_groups, .diagnostics = diagnostics,
        .player = player_value, .title = title, .artist = artist, .offset = offset_decimal,
        .playlevel = playlevel_from_rating, .has_ordered_playlevel = has_ordered_playlevel,
        .has_branch_player = has_branch_player_field, .title_is_branch = title_is_branch_projection,
        .artist_is_branch = artist_is_branch_projection, .offset_is_branch = offset_is_branch_projection,
        .last_offset = last_offset_source}),
        .branch_edits = std::move(branch_metadata_edits)};
}

} // namespace wormedit::bms_writer_detail
