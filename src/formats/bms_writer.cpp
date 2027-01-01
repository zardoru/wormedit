#include <wormedit/core/metadata_inheritance.h>
#include "bms_writer_internal.h"
#include "bms_writer_branches.h"
#include "bms_writer_metadata.h"
#include "bms_writer_resources.h"
#include "text_codec_result.h"
#include <wormedit/core/bms_source_slot.h>
#include "../core/checked_math.h"
#include "../core/text_util.h"
#include <wormedit/formats/bms_writer.h>

#include <wormedit/core/bms_profile_detection.h>
#include <wormedit/core/resource_assignment.h>
#include <wormedit/core/sv_recipe.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <map>
#include <numeric>
#include <ranges>
#include <set>
#include <span>
#include <sstream>
#include <string_view>
#include <tuple>
#include <utility>

namespace wormedit {
namespace {
using bms_writer_detail::write_failure_t;
using bms_writer_detail::fail;
using bms_writer_detail::warn;
using bms_writer_detail::has_line_break_or_nul;
using bms_writer_detail::has_edge_whitespace;
using bms_writer_detail::generated_or_channel_token;
using bms_writer_detail::bms_source_t;
using bms_writer_detail::encode_bms_text;
using bms_writer_detail::write_retained_bms_source;
using bms_writer_detail::is_lr2_command;
using bms_writer_detail::exact_decimal;
using bms_writer_detail::exact_signed_decimal;
using bms_writer_detail::note_slot_t;
using bms_writer_detail::channel_line_t;
using bms_writer_detail::encode_bms_channel_line;
using bms_writer_detail::bms_identity;
using bms_writer_detail::branch_tree_analysis_t;
using bms_writer_detail::branch_write_state_t;
using bms_writer_detail::has_bms_source_provenance;
using bms_writer_detail::is_branch_source;
using bms_writer_detail::is_measure_length_command;
using bms_writer_detail::is_source_measure_line_current;
using bms_writer_detail::metadata_header_t;
using bms_writer_detail::metadata_labels_t;
using bms_writer_detail::resource_export_state_t;
using bms_writer_detail::resource_slots_t;
using bms_writer_detail::retained_bms_line_t;
using bms_writer_detail::retained_channel_line_t;
using bms_writer_detail::retained_timing_declaration_t;
using bms_writer_detail::source_measure_line_t;
using bms_writer_detail::source_provenance_bytes;
using bms_writer_detail::trim_ascii_whitespace;

using text_util::ascii_upper;

using text_util::is_valid_utf8;

void validate_lr2_statement(const bms_control_node_t& node) {
    if (node.kind == bms_control_kind_t::raw_statement &&
        !is_lr2_command(ascii_upper(node.command_token)))
        fail(bms_write_diagnostic_code_t::lossy_transform,
             "lr2_compatible cannot represent #" + node.command_token,
             "$.charts[].bms_control_tree[" + std::to_string(node.source_order) + "]");
    if (node.kind == bms_control_kind_t::switch_block || node.kind == bms_control_kind_t::set_switch ||
        node.kind == bms_control_kind_t::skip)
        fail(bms_write_diagnostic_code_t::lossy_transform,
             "lr2_compatible cannot represent SWITCH/SETSWITCH/SKIP control flow", "$.charts[].bms_control_tree");
    for (const auto& child : node.children) validate_lr2_statement(child);
}

void validate_bms_profile(const song_document_t& song, const chart_document_t& chart,
    const bms_write_options_t& options) {
    if (options.profile != bms_export_profile_t::lr2_compatible) return;
    if (options.output_encoding && *options.output_encoding != text_encoding_t::cp932)
        fail(bms_write_diagnostic_code_t::unsupported_encoding,
             "lr2_compatible requires CP932 output", "$.output_encoding");
    if (!chart.scrolls.empty() || chart.beat_zero_audio_offset_seconds.numerator != 0)
        fail(bms_write_diagnostic_code_t::lossy_transform,
             "lr2_compatible cannot represent scroll changes or the editor OFFSET extension", "$.charts[]");
    const auto validate_groups = [](const auto& groups) {
        for (const auto& group : groups) if (group.family == format_family_t::bms)
            for (const auto& [token, value] : group.ordered_fields) {
                (void)value;
                if (!is_lr2_command(ascii_upper(token)))
                    fail(bms_write_diagnostic_code_t::lossy_transform,
                         "lr2_compatible cannot represent #" + token, "$.metadata.format_groups[].ordered_fields");
            }
    };
    validate_groups(song.metadata.format_groups);
    validate_groups(chart.metadata.format_groups);
    if (chart.bms_control_tree) validate_lr2_statement(*chart.bms_control_tree);
}

auto parse_positive_timing_value(std::string_view text) -> std::optional<signed_rational_t> {
    const auto parsed = parse_measure_length(text);
    if (!parsed.has_value() ||
        parsed->numerator >
            static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
        return std::nullopt;
    }
    return signed_rational_t{static_cast<std::int64_t>(parsed->numerator),
                             parsed->denominator};
}

using checked_math::checked_lcm;

struct hold_endpoint_t {
    std::uint64_t row{};
    std::uint64_t note_id{};
    bool is_end{};
    std::string path;
};

struct long_note_source_field_t {
    bms_source_slot_t start;
    bms_source_slot_t end;
    std::size_t end_source_order{};
};

auto parse_long_note_source_field(std::string_view field)
    -> std::optional<long_note_source_field_t> {
    std::istringstream stream{std::string(field)};
    std::string label;
    std::string start_channel;
    std::size_t start_slot{};
    std::string start_object;
    std::string end_channel;
    std::size_t end_slot{};
    std::string end_object;
    std::size_t end_line{};
    if (!(stream >> label) || label != "long-note" || !(stream >> label) || label != "start" ||
        !(stream >> start_channel >> label >> start_slot >> label >> start_object) ||
        label != "object" || !(stream >> label) || label != "paired" || !(stream >> label) ||
        label != "with" || !(stream >> end_channel >> label >> end_slot >> label >> end_object) ||
        label != "object" || !(stream >> label) || label != "on" || !(stream >> label) ||
        label != "source" || !(stream >> label) || label != "line" || !(stream >> end_line) ||
        end_line == 0) {
        return std::nullopt;
    }
    const auto policy = bms36_case_policy_t::uppercase_only;
    const auto start_id = bms_slot_t::from(start_object, policy);
    const auto end_id = bms_slot_t::from(end_object, policy);
    std::string trailing;
    if (!start_id || !end_id || !bms_slot_t::from(start_channel, policy) ||
        !bms_slot_t::from(end_channel, policy) || (stream >> trailing)) {
        return std::nullopt;
    }
    return long_note_source_field_t{{std::move(start_channel), start_slot, *start_id},
                                    {std::move(end_channel), end_slot, *end_id}, end_line - 1};
}

auto is_retained_line_current(std::string_view text, bms_source_span_t source_span,
                                 bms_line_ending_t line_ending,
                                 std::span<const std::byte> original_bytes) -> bool {
    source_measure_line_t source{
        .text = std::string(text), .source_span = source_span, .line_ending = line_ending};
    return is_source_measure_line_current(source, original_bytes);
}

struct retained_direct_bpm_t {
    std::size_t source_order{};
    signed_rational_t beats_per_minute;
    auto operator==(const retained_direct_bpm_t&) const -> bool = default;
};

struct positioned_bms_bpm_t {
    const bpm_event_t* event{};
    std::uint64_t row{};
    auto operator==(const positioned_bms_bpm_t&) const -> bool = default;
};

auto replace_retained_header_value(std::string_view line, std::string_view expected_token,
                                   std::string_view expected_value, std::string_view replacement)
    -> std::optional<std::string> {
    if (line.empty() || line.front() != '#') {
        return std::nullopt;
    }
    const auto separator = line.find_first_of(" \t:", 1);
    if (separator == std::string_view::npos ||
        ascii_upper(std::string(line.substr(1, separator - 1))) != expected_token ||
        line.substr(separator + 1) != expected_value || has_line_break_or_nul(replacement) ||
        !is_valid_utf8(replacement)) {
        return std::nullopt;
    }
    std::string result(line.substr(0, separator + 1));
    result.append(replacement);
    return result;
}

void validate_normalized_write_input(const song_document_t& song, const chart_document_t& chart) {
    auto scope = song;
    scope.charts.clear();
    scope.charts.push_back(chart);
    // Interchange validates the resolved chart, without native-only source edges.
    scope.charts.front().timing_links = {};
    scope.output_groups.clear();
    const auto validation = validate_document(scope);
    const auto error = std::ranges::find_if(validation, [](const auto& item) {
        return item.severity == diagnostic_severity_t::error;
    });
    if (error != validation.end()) {
        fail(bms_write_diagnostic_code_t::invalid_document,
             "document validation failed before BMS export: " + error->message, "$");
    }
    if (chart.measures.size() > 1000) {
        fail(bms_write_diagnostic_code_t::resource_limit,
             "BMS measure indices are limited to 000 through 999", "$.charts[].measures");
    }
}

auto replace_retained_measure_length(std::string_view line, std::size_t expected_measure,
                                     std::string_view expected_value, std::string_view replacement)
    -> std::optional<std::string> {
    if (line.size() < 7 || line.front() != '#' || line[6] != ':' ||
        is_measure_length_command(ascii_upper(std::string(line.substr(1, 5)))) !=
            std::optional<std::size_t>{expected_measure} ||
        line.substr(7) != expected_value || has_line_break_or_nul(replacement) ||
        !is_valid_utf8(replacement)) {
        return std::nullopt;
    }
    std::string result(line.substr(0, 7));
    result.append(replacement);
    return result;
}

auto fraction_at(const measure_index_t& index, local_position_t position, std::string path)
    -> std::pair<std::uint64_t, std::uint64_t> {
    const auto entry =
        std::ranges::find(index.entries, position.measure, &measure_index_entry_t::id);
    if (entry == index.entries.end() || position.row >= entry->row_capacity) {
        fail(bms_write_diagnostic_code_t::invalid_geometry,
             "event position is outside the chart's measure geometry", std::move(path));
    }
    const auto divisor = std::gcd(position.row, entry->row_capacity);
    return {position.row / divisor, entry->row_capacity / divisor};
}

auto layout_for_export(const chart_document_t& chart, const bms_write_options_t& options,
                       std::vector<bms_write_diagnostic_t>& diagnostics) -> lane_layout_t {
    if (options.lane_profile_id.has_value()) {
        const auto detection = detect_bms_lane_profile({
            .explicit_profile_id = options.lane_profile_id,
        });
        if (!detection.selected_profile.has_value()) {
            fail(bms_write_diagnostic_code_t::missing_profile,
                 "requested BMS lane profile is unknown", "$.charts[].lane_layouts");
        }
        return detection.selected_profile->layout;
    }
    if (chart.lane_layouts.empty()) {
        fail(bms_write_diagnostic_code_t::missing_profile,
             "normalized BMS export requires an authored lane map or an explicit profile",
             "$.charts[].lane_layouts");
    }
    if (chart.lane_layouts.size() != 1 || chart.measures.empty() ||
        chart.lane_layouts.front().position.measure != chart.measures.front().id ||
        chart.lane_layouts.front().position.row != 0) {
        fail(bms_write_diagnostic_code_t::unsupported_feature,
             "BMS lane-layout changes are not supported by this writer slice",
             "$.charts[].lane_layouts");
    }
    (void)diagnostics;
    return chart.lane_layouts.front().layout;
}

auto is_retained_timing_source(const branch_tree_analysis_t& tree,
                               const source_provenance_t& provenance) -> bool {
    return has_bms_source_provenance(provenance) && tree.has_branches &&
           tree.retained_timing_source_orders.contains(provenance.source_order);
}

auto effective_direct_bpm_source(
    const branch_tree_analysis_t& tree,
    const std::optional<std::set<std::size_t>>& active_orders)
    -> std::optional<retained_direct_bpm_t> {
    std::optional<retained_direct_bpm_t> effective;
    const auto retain = [&](const source_measure_line_t& source, bool active) {
        if (!active) return;
        const auto parsed = parse_measure_length(source.raw_value);
        if (!parsed || parsed->numerator >
                                 static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()))
            return;
        if (!effective || effective->source_order <= source.source_order) {
            effective = retained_direct_bpm_t{source.source_order,
                                  signed_rational_t{static_cast<std::int64_t>(parsed->numerator),
                                                    parsed->denominator}};
        }
    };
    for (const auto& source : tree.root_direct_bpm_lines) retain(source, true);
    if (active_orders) {
        for (const auto& [order, source] : tree.branch_direct_bpm_lines)
            retain(source, active_orders->contains(order));
    }
    return effective;
}

auto branch_bpm_edit(const bpm_event_t& bpm, const chart_document_t& chart,
                     const branch_tree_analysis_t& tree,
                     const std::optional<std::set<std::size_t>>& active_orders,
                     const std::optional<retained_direct_bpm_t>& effective,
                     const std::shared_ptr<const std::vector<std::byte>>& source_bytes)
    -> std::optional<retained_bms_line_t> {
    if (!is_retained_timing_source(tree, bpm.provenance)) return std::nullopt;
    const auto projection = std::ranges::find(chart.bms_bpm_projections, bpm.id,
                                               &bms_bpm_projection_t::event);
    if (projection == chart.bms_bpm_projections.end() ||
        projection->source_order != bpm.provenance.source_order)
        fail(bms_write_diagnostic_code_t::branch_provenance,
             "source-backed BMS BPM timing was edited structurally or lacks its import baseline",
             "$.charts[].bpms");
    const auto channel = bms_source_slot_t::from(bpm.provenance.source_field, bms_source_slot_syntax_t::include_timing);
    if (is_branch_source(tree, bpm.provenance) && channel &&
        (channel->channel == "03" || channel->channel == "08")) return std::nullopt;
    if (projection->imported_position != bpm.position)
        fail(bms_write_diagnostic_code_t::branch_provenance,
             "a retained direct BPM declaration cannot be moved as a channel event",
             "$.charts[].bpms");
    if (projection->imported_beats_per_minute == bpm.beats_per_minute) return std::nullopt;
    const auto source = tree.branch_direct_bpm_lines.find(projection->source_order);
    if (source == tree.branch_direct_bpm_lines.end())
        fail(bms_write_diagnostic_code_t::branch_provenance,
             "edited branch BPM does not map to a retained direct-BPM source statement",
             "$.charts[].bpms");
    if (!active_orders || !active_orders->contains(projection->source_order) || !effective ||
        effective->source_order != projection->source_order ||
        effective->beats_per_minute != projection->imported_beats_per_minute)
        fail(bms_write_diagnostic_code_t::branch_provenance,
             "edited branch BPM is not the unique effective declaration in the active projection",
             "$.charts[].bpms");
    if (bpm.provenance.source_field != "BPM" ||
        bpm.provenance.source_spelling != source->second.text || !source_bytes ||
        !is_source_measure_line_current(source->second, *source_bytes))
        fail(bms_write_diagnostic_code_t::branch_provenance,
             "edited branch BPM source provenance does not match the retained source bytes",
             "$.charts[].bpms");
    return retained_bms_line_t{projection->source_order,
                     exact_decimal(bpm.beats_per_minute,
                                   "$.charts[].bpms[].beats_per_minute")};
}

void validate_retained_pause(const pause_event_t& pause, const chart_document_t& chart,
                             const branch_tree_analysis_t& tree) {
    if (!is_retained_timing_source(tree, pause.provenance)) return;
    const auto projection = std::ranges::find(chart.bms_pause_projections, pause.id,
                                               &bms_pause_projection_t::event);
    if (projection == chart.bms_pause_projections.end() ||
        projection->source_order != pause.provenance.source_order)
        fail(bms_write_diagnostic_code_t::branch_provenance,
             "source-backed BMS pause timing was edited or lacks its import baseline; direct branch timing editing requires a retained channel event",
             "$.charts[].pauses");
    const auto channel = bms_source_slot_t::from(pause.provenance.source_field, bms_source_slot_syntax_t::include_timing);
    if (is_branch_source(tree, pause.provenance) && channel && channel->channel == "09") return;
    if (projection->imported_position != pause.position ||
        projection->imported_kind != pause.kind ||
        projection->imported_duration != pause.duration ||
        projection->imported_source_unit != pause.source_unit)
        fail(bms_write_diagnostic_code_t::branch_provenance,
             "source-backed BMS pause timing was edited without an attributable branch channel event",
             "$.charts[].pauses");
}

void warn_bgm_hold_tails(const chart_document_t& chart,
                          std::vector<bms_write_diagnostic_t>& diagnostics) {
    for (std::size_t measure = 0; measure < chart.measures.size(); ++measure)
        for (const auto& event : chart.measures[measure].bgm_events)
            if (event.end)
                warn(diagnostics, bms_write_diagnostic_code_t::lossy_transform,
                     "BMS BGM channel retains only the head; hold tail is omitted",
                     "$.charts[].measures[" + std::to_string(measure) +
                         "].bgm_events[" + std::to_string(event.id.value) + "].end");
}

void validate_unsupported_chart_features(const chart_document_t& chart,
                                         bool can_project_timing,
                                         const branch_tree_analysis_t& tree,
                                         std::vector<bms_write_diagnostic_t>& diagnostics) {
    const auto unsupported = [&](const auto& events) {
        return std::ranges::any_of(events, [&](const auto& event) {
            return !is_branch_source(tree, event.provenance) &&
                   !is_retained_timing_source(tree, event.provenance);
        });
    };
    if ((!can_project_timing && unsupported(chart.pauses)) || unsupported(chart.warps) ||
        (!can_project_timing && unsupported(chart.scrolls)) || unsupported(chart.speeds) || unsupported(chart.kiai) ||
        !chart.sound_channels.empty())
        fail(bms_write_diagnostic_code_t::unsupported_feature,
             "chart contains timing or media features outside the normalized writer slice",
             "$.charts[]");
    warn_bgm_hold_tails(chart, diagnostics);
    if (!chart.bookmarks.empty())
        warn(diagnostics, bms_write_diagnostic_code_t::lossy_transform,
             "BMS has no supported bookmark representation; bookmarks are omitted",
             "$.charts[].bookmarks");
    if (!chart.sections.empty())
        warn(diagnostics, bms_write_diagnostic_code_t::lossy_transform,
             "BMS has no named sections; they are omitted",
             "$.charts[].sections");
    const auto has_semantic_notes = std::ranges::any_of(chart.measures, [](const auto& measure) {
        return std::ranges::any_of(measure.notes, [](const auto& note) {
            return !note.semantic_layers.empty();
        });
    });
    if (!chart.semantic_layers.empty() || has_semantic_notes)
        warn(diagnostics, bms_write_diagnostic_code_t::lossy_transform,
             "semantic note layers are omitted while their underlying note types are retained",
             "$.charts[].semantic_layers");
}

struct export_lane_channels_t {
    std::map<std::uint64_t, std::string> visible;
    std::map<std::uint64_t, std::string> long_note;
};

auto normalize_lane_channel(std::string channel, bool long_note,
                            std::set<std::string>& used) -> std::string {
    const auto slot = bms_slot_t::from(channel);
    if (slot) channel = slot->to_text();
    if (!slot ||
        (long_note && channel[0] != '5' && channel[0] != '6') || !used.insert(channel).second)
        fail(bms_write_diagnostic_code_t::invalid_document,
             long_note ? "lane profile has an invalid or duplicate long-note BMS channel"
                       : "lane profile has an invalid or duplicate visible BMS channel",
             "$.charts[].lane_layouts");
    return channel;
}

auto export_lane_channels(const lane_layout_t& layout) -> export_lane_channels_t {
    export_lane_channels_t result;
    std::set<std::string> used;
    for (const auto& lane : layout.lanes) {
        if (lane.bms_channels.visible)
            result.visible.emplace(lane.id.value,
                                   normalize_lane_channel(*lane.bms_channels.visible, false, used));
        if (lane.bms_channels.long_note)
            result.long_note.emplace(lane.id.value,
                                     normalize_lane_channel(*lane.bms_channels.long_note, true, used));
    }
    return result;
}

struct branch_channel_edit_t {
    const retained_channel_line_t* source{};
    std::string text;
    std::size_t payload_begin{};
    std::string payload;
    std::set<std::size_t> cleared_slots;
    std::map<std::size_t, bms_slot_t> written_slots;
    std::map<std::size_t, std::size_t> written_slot_origins;
};

struct branch_event_edit_state_t {
    const chart_document_t& chart;
    const branch_tree_analysis_t& tree;
    const std::optional<std::set<std::size_t>>& active_orders;
    const std::shared_ptr<const std::vector<std::byte>>& source_bytes;
    const measure_index_t& index;
    std::map<std::size_t, branch_channel_edit_t> channel_edits;
    std::map<std::pair<std::size_t, std::size_t>, std::string> slot_claims;
    std::map<std::size_t, std::string> timing_declaration_edits;
    std::map<std::size_t, std::vector<std::string>> converted_bgm_lines;
};

auto claim_retained_channel_slot(branch_event_edit_state_t& state,
                               const source_provenance_t& provenance,
                               const bms_source_slot_t& field, std::string_view path)
    -> const retained_channel_line_t* {
    const auto source = state.tree.branch_channel_lines.find(provenance.source_order);
    if (source == state.tree.branch_channel_lines.end() ||
        !state.tree.branch_source_orders.contains(provenance.source_order) ||
        !state.active_orders || !state.active_orders->contains(provenance.source_order) ||
        source->second.channel != field.channel || provenance.source_spelling != source->second.text ||
        !has_bms_source_provenance(provenance))
        fail(bms_write_diagnostic_code_t::branch_provenance,
             "branch channel event does not identify one active retained source line",
             std::string(path));
    const auto payload = trim_ascii_whitespace(source->second.raw_value);
    const auto expected_measure = (source->second.measure_index < 10 ? std::string("00")
                                   : source->second.measure_index < 100 ? std::string("0")
                                                                        : std::string()) +
                                  std::to_string(source->second.measure_index);
    if (source->second.text.find(':') != 6 || source->second.text.substr(1, 3) != expected_measure ||
        ascii_upper(source->second.text.substr(4, 2)) != source->second.channel ||
        source->second.text.substr(7) != source->second.raw_value ||
        field.slot >= payload.size() / 2 || payload.size() % 2 != 0 ||
        bms_slot_t::from(payload.substr(field.slot * 2, 2)) != field.object_id)
        fail(bms_write_diagnostic_code_t::branch_provenance,
             "branch channel event slot does not match its retained source payload",
             std::string(path));
    const auto [claim, inserted] = state.slot_claims.emplace(
        std::pair{provenance.source_order, field.slot}, std::string(path));
    if (!inserted && claim->second != path)
        fail(bms_write_diagnostic_code_t::branch_provenance,
             "more than one active semantic event claims a retained channel slot", std::string(path));
    return &source->second;
}

void apply_branch_channel_slot_edit(branch_event_edit_state_t& state, std::size_t source_order,
                              const retained_channel_line_t& source, std::size_t old_slot,
                              std::size_t new_slot, bms_slot_t object_id,
                              std::string_view path) {
    if (!state.source_bytes || !is_retained_line_current(source.text, source.source_span,
                                                             source.line_ending, *state.source_bytes))
        fail(bms_write_diagnostic_code_t::branch_provenance,
             "edited branch channel line does not match unchanged imported source bytes",
             std::string(path));
    auto [edit, inserted] = state.channel_edits.try_emplace(source_order);
    if (inserted) {
        const auto colon = source.text.find(':');
        const auto payload = trim_ascii_whitespace(source.raw_value);
        if (colon != 6 || source.text.substr(7) != source.raw_value || !bms_slot_t::is_payload(payload, bms36_case_policy_t::uppercase_only))
            fail(bms_write_diagnostic_code_t::branch_provenance,
                 "edited branch channel payload is not a valid retained BMS slot line",
                 std::string(path));
        const auto untrimmed = std::string_view(source.text).substr(7);
        const auto trimmed_line_payload = trim_ascii_whitespace(untrimmed);
        edit->second.source = &source;
        edit->second.text = source.text;
        edit->second.payload_begin =
            7 + static_cast<std::size_t>(trimmed_line_payload.data() - untrimmed.data());
        edit->second.payload = std::string(trimmed_line_payload);
    }
    auto& patch = edit->second;
    const auto slots = patch.payload.size() / 2;
    if (old_slot >= slots || new_slot >= slots)
        fail(bms_write_diagnostic_code_t::branch_provenance,
             "edited branch event position or identifier does not fit its retained source line",
             std::string(path));
    if (old_slot != new_slot) patch.cleared_slots.insert(old_slot);
    const auto [written, write_inserted] = patch.written_slots.emplace(new_slot, object_id);
    if (!write_inserted && written->second != object_id)
        fail(bms_write_diagnostic_code_t::branch_provenance,
             "edited branch events collide in one retained channel slot", std::string(path));
    const auto [origin, origin_inserted] = patch.written_slot_origins.emplace(new_slot, old_slot);
    if (!origin_inserted && origin->second != old_slot)
        fail(bms_write_diagnostic_code_t::branch_provenance,
             "multiple edited branch events target one retained channel slot", std::string(path));
}

auto effective_timing_declaration(
    const branch_tree_analysis_t& tree,
    const std::optional<std::set<std::size_t>>& active_orders, std::string_view token,
    std::size_t event_source_order, signed_rational_t imported_value)
    -> const retained_timing_declaration_t* {
    const retained_timing_declaration_t* effective{};
    for (const auto& [order, declaration] : tree.timing_declarations) {
        if (declaration.token != token || order >= event_source_order ||
            (tree.branch_source_orders.contains(order) &&
             (!active_orders || !active_orders->contains(order))))
            continue;
        const auto parsed = parse_positive_timing_value(trim_ascii_whitespace(declaration.raw_value));
        if (!parsed || *parsed != imported_value) continue;
        if (!effective || effective->source_order < order) effective = &declaration;
    }
    return effective;
}

void validate_branch_timing_declaration_edit(
    const branch_tree_analysis_t& tree,
    const std::optional<std::set<std::size_t>>& active_orders,
    const std::shared_ptr<const std::vector<std::byte>>& source_bytes,
    const retained_timing_declaration_t& declaration, bms_slot_t identifier,
    std::string_view channel, std::string_view path) {
    if (!source_bytes || !is_retained_line_current(declaration.text, declaration.source_span,
                                                      declaration.line_ending, *source_bytes))
        fail(bms_write_diagnostic_code_t::branch_provenance,
             "edited branch timing declaration does not match unchanged imported source bytes",
             std::string(path));
    if (tree.branch_source_orders.contains(declaration.source_order)) {
        if (!active_orders || !active_orders->contains(declaration.source_order))
            fail(bms_write_diagnostic_code_t::branch_provenance,
                 "timing declaration is not inside the selected active branch", std::string(path));
        return;
    }
    const auto identifier_text = identifier.to_text();
    for (const auto& [order, line] : tree.branch_channel_lines) {
        if ((active_orders && active_orders->contains(order)) || line.channel != channel ||
            order <= declaration.source_order)
            continue;
        const auto payload = trim_ascii_whitespace(line.raw_value);
        for (std::size_t slot = 0; slot + 1 < payload.size(); slot += 2)
            if (payload.substr(slot, 2) == identifier_text)
                fail(bms_write_diagnostic_code_t::branch_provenance,
                     "root timing declaration is also used by an inactive sibling branch, so editing it would change that sibling",
                     std::string(path));
    }
}

void validate_bpm_declaration_references(
    const chart_document_t& chart, const branch_tree_analysis_t& tree,
    const std::optional<std::set<std::size_t>>& active_orders,
    const retained_timing_declaration_t& target, bms_slot_t identifier,
    signed_rational_t replacement, std::string_view path) {
    for (const auto& bpm : chart.bpms) {
        const auto field = bms_source_slot_t::from(bpm.provenance.source_field, bms_source_slot_syntax_t::include_timing);
        if (!field || field->channel != "08" || field->object_id != identifier) continue;
        const auto projection = std::ranges::find(chart.bms_bpm_projections, bpm.id,
                                                   &bms_bpm_projection_t::event);
        if (projection == chart.bms_bpm_projections.end())
            fail(bms_write_diagnostic_code_t::branch_provenance,
                 "extended BPM event has no unique import baseline", std::string(path));
        const auto* declaration = effective_timing_declaration(
            tree, active_orders, "BPM" + identifier.to_text(), bpm.provenance.source_order,
            projection->imported_beats_per_minute);
        if (declaration && declaration->source_order == target.source_order &&
            bpm.beats_per_minute != replacement)
            fail(bms_write_diagnostic_code_t::branch_provenance,
                 "all active events bound to one extended BPM declaration must agree on its replacement value",
                 std::string(path));
    }
}

void validate_pause_declaration_references(
    const chart_document_t& chart, const branch_tree_analysis_t& tree,
    const std::optional<std::set<std::size_t>>& active_orders,
    const retained_timing_declaration_t& target, bms_slot_t identifier,
    signed_rational_t replacement, std::string_view path) {
    for (const auto& pause : chart.pauses) {
        const auto field = bms_source_slot_t::from(pause.provenance.source_field, bms_source_slot_syntax_t::include_timing);
        if (!field || field->channel != "09" || field->object_id != identifier) continue;
        const auto projection = std::ranges::find(chart.bms_pause_projections, pause.id,
                                                   &bms_pause_projection_t::event);
        if (projection == chart.bms_pause_projections.end())
            fail(bms_write_diagnostic_code_t::branch_provenance,
                 "STOP event has no unique import baseline", std::string(path));
        const auto* declaration = effective_timing_declaration(
            tree, active_orders, "STOP" + identifier.to_text(), pause.provenance.source_order,
            projection->imported_duration);
        if (declaration && declaration->source_order == target.source_order &&
            pause.duration != replacement)
            fail(bms_write_diagnostic_code_t::branch_provenance,
                 "all active pauses bound to one STOP declaration must agree on its replacement value",
                 std::string(path));
    }
}

auto expected_retained_branch_slot_position(const branch_event_edit_state_t& state,
                                   const retained_channel_line_t& source, std::size_t slot)
    -> std::optional<local_position_t> {
    if (source.measure_index >= state.chart.measures.size()) return std::nullopt;
    auto measure = state.chart.measures[source.measure_index];
    const auto projection = std::ranges::find(state.chart.bms_measure_length_projections,
                                               source.measure_index,
                                               &bms_measure_length_projection_t::measure_index);
    if (projection != state.chart.bms_measure_length_projections.end()) {
        measure.definition.length = projection->imported_length;
        measure.definition.meter.reset();
    }
    const auto capacity = validate_measure(state.chart.divisions_per_standard_measure,
                                           measure.definition);
    const auto slots = trim_ascii_whitespace(source.raw_value).size() / 2;
    if (!capacity.row_capacity || slots == 0 || *capacity.row_capacity % slots != 0 || slot >= slots)
        return std::nullopt;
    return local_position_t{measure.id, static_cast<std::uint64_t>(slot) *
                                           (*capacity.row_capacity / slots)};
}

auto map_position_to_branch_slot(const branch_event_edit_state_t& state,
                              const retained_channel_line_t& source,
                              local_position_t position, std::string_view path) -> std::size_t {
    if (source.measure_index >= state.chart.measures.size() ||
        state.chart.measures[source.measure_index].id != position.measure)
        fail(bms_write_diagnostic_code_t::branch_provenance,
             "branch channel event cannot be moved to a different measure", std::string(path));
    const auto [numerator, denominator] = fraction_at(state.index, position, std::string(path));
    const auto slots = trim_ascii_whitespace(source.raw_value).size() / 2;
    if (slots == 0 || numerator > std::numeric_limits<std::uint64_t>::max() / slots ||
        (numerator * slots) % denominator != 0 || numerator * slots / denominator >= slots)
        fail(bms_write_diagnostic_code_t::branch_provenance,
             "edited branch event position does not map to a slot on its retained source line",
             std::string(path));
    return static_cast<std::size_t>(numerator * slots / denominator);
}

struct branch_channel_event_edit_t {
    bms_source_slot_t field;
    const retained_channel_line_t* source{};
    local_position_t imported_position;
    std::size_t target_slot{};
    bool position_changed{};
};

auto describe_branch_bpm_edit(const bpm_event_t& bpm, branch_event_edit_state_t& state)
    -> std::optional<branch_channel_event_edit_t> {
    if (!is_branch_source(state.tree, bpm.provenance) || bpm.provenance.source_field == "BPM")
        return std::nullopt;
    const auto projection = std::ranges::find(state.chart.bms_bpm_projections, bpm.id,
                                               &bms_bpm_projection_t::event);
    const auto field = bms_source_slot_t::from(bpm.provenance.source_field, bms_source_slot_syntax_t::include_timing);
    if (projection == state.chart.bms_bpm_projections.end() ||
        projection->source_order != bpm.provenance.source_order || !field ||
        (field->channel != "03" && field->channel != "08"))
        fail(bms_write_diagnostic_code_t::branch_provenance,
             "edited branch BPM does not identify one retained direct or extended BPM slot",
             "$.charts[].bpms");
    const auto path = "$.charts[].bpms[" + std::to_string(bpm.id.value) + "]";
    const auto* source = claim_retained_channel_slot(state, bpm.provenance, *field, path);
    const auto imported = expected_retained_branch_slot_position(state, *source, field->slot);
    if (!imported || *imported != projection->imported_position)
        fail(bms_write_diagnostic_code_t::branch_provenance,
             "branch BPM event slot does not match its imported position", "$.charts[].bpms");
    const auto target = bpm.position == projection->imported_position
                            ? field->slot
                            : map_position_to_branch_slot(state, *source, bpm.position,
                                                          "$.charts[].bpms[].position");
    return branch_channel_event_edit_t{*field, source, *imported, target, target != field->slot};
}

void apply_branch_bpm_edit(const bpm_event_t& bpm, branch_event_edit_state_t& state,
                           const auto& find_declaration, const auto& validate_declaration,
                           const auto& validate_references) {
    const auto edit = describe_branch_bpm_edit(bpm, state);
    if (!edit) return;
    const auto projection = std::ranges::find(state.chart.bms_bpm_projections, bpm.id,
                                               &bms_bpm_projection_t::event);
    const bool value_changed = bpm.beats_per_minute != projection->imported_beats_per_minute;
    if (!edit->position_changed && !value_changed) return;
    if (edit->field.channel == "03") {
        if (bpm.beats_per_minute.numerator <= 0 || bpm.beats_per_minute.denominator != 1 ||
            bpm.beats_per_minute.numerator > 255)
            fail(bms_write_diagnostic_code_t::unrepresentable_number,
                 "direct branch BPM channel events require an integer from 1 through 255",
                 "$.charts[].bpms[].beats_per_minute");
        constexpr std::string_view hex = "0123456789ABCDEF";
        const auto value = static_cast<unsigned>(bpm.beats_per_minute.numerator);
        const std::string object_id{hex[value >> 4U], hex[value & 0x0fU]};
        apply_branch_channel_slot_edit(state, bpm.provenance.source_order, *edit->source,
                                       edit->field.slot, edit->target_slot, *bms_slot_t::from(object_id),
                                       "$.charts[].bpms");
        return;
    }
    if (value_changed) {
        const auto* declaration = find_declaration("BPM" + edit->field.object_id.to_text(),
                                                    bpm.provenance.source_order,
                                                    projection->imported_beats_per_minute);
        if (!declaration)
            fail(bms_write_diagnostic_code_t::branch_provenance,
                 "extended BPM event does not resolve to one active retained declaration",
                 "$.charts[].bpms");
        validate_declaration(*declaration, edit->field.object_id, "08", "$.charts[].bpms");
        validate_references(*declaration, edit->field.object_id, bpm.beats_per_minute,
                            "$.charts[].bpms");
        state.timing_declaration_edits.insert_or_assign(
            declaration->source_order,
            exact_decimal(bpm.beats_per_minute, "$.charts[].bpms[].beats_per_minute"));
    }
    if (edit->position_changed)
        apply_branch_channel_slot_edit(state, bpm.provenance.source_order, *edit->source,
                                       edit->field.slot, edit->target_slot, edit->field.object_id,
                                       "$.charts[].bpms");
}

auto collect_branch_direct_bpm_edits(
    const chart_document_t& chart, const branch_tree_analysis_t& tree,
    const std::optional<std::set<std::size_t>>& active_orders,
    const std::shared_ptr<const std::vector<std::byte>>& source_bytes)
    -> std::map<std::size_t, std::string> {
    const auto effective_source = effective_direct_bpm_source(tree, active_orders);
    std::map<std::size_t, std::string> edits;
    for (const auto& bpm : chart.bpms) {
        if (const auto edit = branch_bpm_edit(bpm, chart, tree, active_orders, effective_source,
                                              source_bytes))
            edits.emplace(edit->source_order, edit->text);
    }
    return edits;
}

void validate_retained_pauses(const chart_document_t& chart,
                              const branch_tree_analysis_t& tree) {
    for (const auto& pause : chart.pauses) validate_retained_pause(pause, chart, tree);
}

void apply_branch_bpm_edits(const chart_document_t& chart,
                            branch_event_edit_state_t& state) {
    const auto find_declaration = [&](std::string_view token, std::size_t order,
                                      signed_rational_t imported) {
        return effective_timing_declaration(state.tree, state.active_orders, token, order,
                                             imported);
    };
    const auto validate_declaration = [&](const retained_timing_declaration_t& declaration,
                                          bms_slot_t identifier,
                                          std::string_view channel, std::string_view path) {
        validate_branch_timing_declaration_edit(state.tree, state.active_orders,
                                                state.source_bytes, declaration, identifier,
                                                channel, path);
    };
    const auto validate_references = [&](const retained_timing_declaration_t& target,
                                         bms_slot_t identifier,
                                         signed_rational_t replacement, std::string_view path) {
        validate_bpm_declaration_references(chart, state.tree, state.active_orders, target,
                                            identifier, replacement, path);
    };
    for (const auto& bpm : chart.bpms)
        apply_branch_bpm_edit(bpm, state, find_declaration, validate_declaration,
                              validate_references);
}

void apply_branch_pause_edits(const chart_document_t& chart,
                              branch_event_edit_state_t& state) {
    for (const auto& pause : chart.pauses) {
        if (!is_branch_source(state.tree, pause.provenance)) continue;
        const auto projection = std::ranges::find(chart.bms_pause_projections, pause.id,
                                                  &bms_pause_projection_t::event);
        const auto field = bms_source_slot_t::from(pause.provenance.source_field, bms_source_slot_syntax_t::include_timing);
        if (projection == chart.bms_pause_projections.end() ||
            projection->source_order != pause.provenance.source_order || !field.has_value() ||
            field->channel != "09" || pause.kind != pause_kind_t::stop ||
            pause.source_unit != pause_unit_t::bms_stop_ticks ||
            projection->imported_kind != pause.kind ||
            projection->imported_source_unit != pause.source_unit)
            fail(bms_write_diagnostic_code_t::branch_provenance,
                 "edited branch pause is not a uniquely attributable BMS STOP channel event",
                 "$.charts[].pauses");
        const auto* source = claim_retained_channel_slot(
            state, pause.provenance, *field,
            "$.charts[].pauses[" + std::to_string(pause.id.value) + "]");
        const auto original_position =
            expected_retained_branch_slot_position(state, *source, field->slot);
        if (!original_position || *original_position != projection->imported_position)
            fail(bms_write_diagnostic_code_t::branch_provenance,
                 "branch STOP event slot does not match its imported position",
                 "$.charts[].pauses");
        const auto target_slot = pause.position == projection->imported_position
                                     ? field->slot
                                     : map_position_to_branch_slot(
                                           state, *source, pause.position,
                                           "$.charts[].pauses[].position");
        const bool position_changed = target_slot != field->slot;
        const bool duration_changed = pause.duration != projection->imported_duration;
        if (!position_changed && !duration_changed) continue;
        if (duration_changed) {
            const auto* declaration = effective_timing_declaration(
                state.tree, state.active_orders, "STOP" + field->object_id.to_text(),
                pause.provenance.source_order, projection->imported_duration);
            if (!declaration)
                fail(bms_write_diagnostic_code_t::branch_provenance,
                     "STOP event does not resolve to one active retained declaration",
                     "$.charts[].pauses");
            validate_branch_timing_declaration_edit(
                state.tree, state.active_orders, state.source_bytes, *declaration,
                field->object_id, "09", "$.charts[].pauses");
            validate_pause_declaration_references(chart, state.tree, state.active_orders,
                                                  *declaration, field->object_id, pause.duration,
                                                  "$.charts[].pauses");
            state.timing_declaration_edits.insert_or_assign(
                declaration->source_order,
                exact_decimal(pause.duration, "$.charts[].pauses[].duration"));
        }
        if (position_changed)
            apply_branch_channel_slot_edit(state, pause.provenance.source_order, *source,
                                           field->slot, target_slot, field->object_id,
                                           "$.charts[].pauses");
    }
}

struct bms_timing_projection_t {
    [[nodiscard]] static auto from(const chart_document_t&, const measure_index_t&,
        std::map<std::pair<std::size_t, std::string>, channel_line_t>&) -> bms_timing_projection_t;
    std::vector<std::string> declarations;
    const bpm_event_t* initial_bpm{};
};

struct timing_identifier_registry_t {
    struct entry_t {
        signed_rational_t value;
        std::string identifier;
        auto operator==(const entry_t&) const -> bool = default;
    };
    std::vector<entry_t> identifiers;
    std::size_t next{1};
    std::string directive;
    std::string path;
};

auto timing_identifier(timing_identifier_registry_t& registry, signed_rational_t value,
                       std::vector<std::string>& declarations) -> std::string {
    const auto existing = std::ranges::find_if(registry.identifiers,
                                                [&](const auto& entry) {
                                                    return entry.value == value;
                                                });
    if (existing != registry.identifiers.end()) return existing->identifier;
    if (registry.next >= bms_slot_count)
        fail(bms_write_diagnostic_code_t::resource_limit,
             "BMS timing exceeds 1295 " + registry.path, registry.path);
    const auto id = bms_slot_t::from(registry.next++)->to_text();
    declarations.push_back("#" + registry.directive + id + " " +
                           exact_signed_decimal(value, registry.path));
    registry.identifiers.emplace_back(value, id);
    return id;
}

void add_timing_channel_event(const chart_document_t& chart, const measure_index_t& index,
                              std::map<std::pair<std::size_t, std::string>, channel_line_t>& lines,
                              local_position_t position, std::string_view channel,
                              std::string_view object_id, std::string path) {
    const auto measure = chart.find_measure(position.measure);
    if (measure == nullptr)
        fail(bms_write_diagnostic_code_t::invalid_geometry,
             "timing event references a measure outside the chart", path);
    const auto measure_index = static_cast<std::size_t>(measure - chart.measures.data());
    const auto [numerator, denominator] = fraction_at(index, position, path);
    const auto key = std::pair{measure_index, std::string(channel)};
    auto [line, inserted] = lines.try_emplace(
        key, channel_line_t{.measure = measure_index, .channel = std::string(channel)});
    (void)inserted;
    line->second.notes.push_back({numerator, denominator, std::string(object_id), std::move(path)});
}

auto ordered_bpm_events(const chart_document_t& chart, const measure_index_t& index)
    -> std::vector<positioned_bms_bpm_t> {
    std::vector<positioned_bms_bpm_t> result;
    result.reserve(chart.bpms.size());
    for (const auto& bpm : chart.bpms) {
        const auto absolute = index.row_of(bpm.position);
        if (!absolute)
            fail(bms_write_diagnostic_code_t::invalid_geometry,
                 "BPM event is outside the chart's measure geometry", "$.charts[].bpms");
        (void)exact_decimal(bpm.beats_per_minute, "$.charts[].bpms[].beats_per_minute");
        result.emplace_back(&bpm, *absolute);
    }
    std::ranges::stable_sort(result, [](const auto& left, const auto& right) {
        return std::tie(left.row, left.event->provenance.source_order, left.event->id.value) <
               std::tie(right.row, right.event->provenance.source_order, right.event->id.value);
    });
    return result;
}

void append_projected_bpms(const chart_document_t& chart, const measure_index_t& index,
                            std::map<std::pair<std::size_t, std::string>, channel_line_t>& lines,
                            bms_timing_projection_t& result) {
    auto ordered = ordered_bpm_events(chart, index);
    timing_identifier_registry_t ids{.directive = "BPM", .path = "$.charts[].bpms[].beats_per_minute"};
    std::optional<std::uint64_t> previous_row;
    for (const auto& [bpm, absolute] : ordered) {
        if (previous_row == absolute)
            fail(bms_write_diagnostic_code_t::duplicate_event,
                 "multiple BPM events share one BMS channel position and cannot be exported without changing their ordering",
                 "$.charts[].bpms");
        previous_row = absolute;
        if (absolute == 0) {
            result.initial_bpm = bpm;
            continue;
        }
        const auto identifier = timing_identifier(ids, bpm->beats_per_minute, result.declarations);
        add_timing_channel_event(chart, index, lines, bpm->position, "08", identifier,
                                 "$.charts[].bpms[" + std::to_string(bpm->id.value) + "]");
    }
}

void append_projected_pauses(const chart_document_t& chart, const measure_index_t& index,
                              std::map<std::pair<std::size_t, std::string>, channel_line_t>& lines,
                              bms_timing_projection_t& result) {
    timing_identifier_registry_t ids{.directive = "STOP", .path = "$.charts[].pauses[].duration"};
    for (const auto& pause : chart.pauses) {
        const auto path = "$.charts[].pauses[" + std::to_string(pause.id.value) + "]";
        if (pause.kind != pause_kind_t::stop || pause.source_unit != pause_unit_t::bms_stop_ticks)
            fail(bms_write_diagnostic_code_t::unsupported_feature,
                 "BMS timing export supports BMS STOP ticks only; delay and other pause units cannot be converted without a timing approximation",
                 path);
        (void)exact_decimal(pause.duration, "$.charts[].pauses[].duration");
        if (!index.row_of(pause.position))
            fail(bms_write_diagnostic_code_t::invalid_geometry,
                 "STOP event is outside the chart's measure geometry", "$.charts[].pauses");
        const auto identifier = timing_identifier(ids, pause.duration, result.declarations);
        add_timing_channel_event(chart, index, lines, pause.position, "09", identifier, path);
    }
}

void append_projected_scrolls(const chart_document_t& chart, const measure_index_t& index,
    std::map<std::pair<std::size_t, std::string>, channel_line_t>& lines,
    bms_timing_projection_t& result) {
    timing_identifier_registry_t ids{.directive = "SCROLL", .path = "$.charts[].scrolls[].multiplier"};
    for (const auto& scroll : chart.scrolls) {
        const auto identifier = timing_identifier(ids, scroll.multiplier, result.declarations);
        add_timing_channel_event(chart, index, lines, scroll.position, "SC", identifier,
                                "$.charts[].scrolls[" + std::to_string(scroll.id.value) + "]");
    }
}

auto bms_timing_projection_t::from(
    const chart_document_t& chart, const measure_index_t& index,
    std::map<std::pair<std::size_t, std::string>, channel_line_t>& lines)
    -> bms_timing_projection_t {
    bms_timing_projection_t result;
    append_projected_bpms(chart, index, lines, result);
    append_projected_pauses(chart, index, lines, result);
    append_projected_scrolls(chart, index, lines, result);
    return result;
}

struct note_export_context_t {
    const song_document_t& song;
    const chart_document_t& chart;
    const branch_tree_analysis_t& tree;
    const lane_layout_t& layout;
    const measure_index_t& index;
    branch_event_edit_state_t& branch_edits;
    const std::map<std::uint64_t, std::string>& lane_channels;
    const std::map<std::uint64_t, std::string>& long_note_channels;
    const resource_slots_t& audio_ids;
    const std::set<std::uint64_t>& branch_resource_ids;
    std::map<std::pair<std::size_t, std::string>, channel_line_t>& channel_lines;
    std::map<std::uint64_t, std::vector<hold_endpoint_t>>& hold_endpoints;
};

auto exported_audio_id(const note_export_context_t& context, resource_id_t resource,
                       std::string_view path) -> bms_slot_t {
    const auto wav = context.audio_ids.find(resource.value);
    if (wav == context.audio_ids.end())
        fail(bms_write_diagnostic_code_t::unresolved_resource,
             "note refers to a resource that is not exported as WAV", std::string(path));
    return wav->second;
}

void append_note_slot(note_export_context_t& context, std::size_t measure,
                      std::string_view channel, std::uint64_t numerator,
                      std::uint64_t denominator, std::string object_id, std::string path) {
    const auto key = std::pair{measure, std::string(channel)};
    auto [line, inserted] = context.channel_lines.try_emplace(
        key, channel_line_t{.measure = measure, .channel = std::string(channel)});
    (void)inserted;
    line->second.notes.push_back(
        {numerator, denominator, std::move(object_id), std::move(path)});
}

auto root_note_channel(const note_t& note, const note_export_context_t& context,
                       std::string_view path) -> std::string {
    if (note.kind != note_kind_t::tap && note.kind != note_kind_t::hold)
        fail(bms_write_diagnostic_code_t::unsupported_feature,
             "normalized BMS writer supports playable taps and holds only", std::string(path));
    if (note.kind == note_kind_t::tap && note.end)
        fail(bms_write_diagnostic_code_t::unsupported_feature,
             "normalized BMS writer supports playable taps and holds only", std::string(path));
    if (note.branch)
        fail(bms_write_diagnostic_code_t::unsupported_feature,
             "branch-local notes require an explicit branch export policy", std::string(path));
    const auto& channels = note.kind == note_kind_t::hold ? context.long_note_channels
                                                          : context.lane_channels;
    const auto channel = channels.find(note.lane.value);
    if (channel == channels.end())
        fail(bms_write_diagnostic_code_t::missing_profile,
             note.kind == note_kind_t::hold
                 ? "hold lane has no authored long-note BMS channel in the selected lane map"
                 : "note lane has no visible BMS channel in the selected lane map",
             std::string(path));
    return channel->second;
}

void append_root_hold_tail(const note_t& note, note_export_context_t& context,
                           std::string_view channel,
                           std::string_view object_id, std::uint64_t absolute_start,
                           std::string_view path) {
    if (!note.end)
        fail(bms_write_diagnostic_code_t::invalid_document,
             "hold note has no tail position", std::string(path) + ".end");
    const auto [numerator, denominator] = fraction_at(context.index, *note.end,
                                                       std::string(path) + ".end");
    const auto end_measure = context.chart.find_measure(note.end->measure);
    if (end_measure == nullptr)
        fail(bms_write_diagnostic_code_t::invalid_geometry,
             "hold tail is outside the chart's measure geometry", std::string(path) + ".end");
    const auto end_measure_index = static_cast<std::size_t>(
        end_measure - context.chart.measures.data());
    append_note_slot(context, end_measure_index, channel, numerator, denominator,
                     std::string(object_id), std::string(path) + ".end");
    const auto absolute_end = context.index.row_of(*note.end);
    if (!absolute_end)
        fail(bms_write_diagnostic_code_t::invalid_geometry,
             "hold tail is outside the chart's measure geometry", std::string(path) + ".end");
    context.hold_endpoints[note.lane.value].push_back(
        {absolute_start, note.id.value, false, std::string(path)});
    context.hold_endpoints[note.lane.value].push_back(
        {*absolute_end, note.id.value, true, std::string(path) + ".end"});
}

void export_root_note(const note_t& note, note_export_context_t& context,
                      std::size_t measure, std::string_view path) {
    const auto channel = root_note_channel(note, context, path);
    if (!note.sound)
        fail(bms_write_diagnostic_code_t::unresolved_resource,
             "BMS playable taps require a WAV resource binding", std::string(path) + ".sound");
    if (context.branch_resource_ids.contains(note.sound->value))
        fail(bms_write_diagnostic_code_t::branch_provenance,
             "a root note refers to a resource declared only inside a branch",
             std::string(path) + ".sound");
    const auto wav = context.audio_ids.find(note.sound->value);
    if (wav == context.audio_ids.end())
        fail(bms_write_diagnostic_code_t::unresolved_resource,
             "tap refers to a resource that is not exported as WAV", std::string(path) + ".sound");
    const auto [numerator, denominator] = fraction_at(context.index, note.position,
                                                       std::string(path) + ".position");
    append_note_slot(context, measure, channel, numerator, denominator, wav->second.to_text(),
                     std::string(path));
    const auto absolute_start = context.index.row_of(note.position);
    if (!absolute_start)
        fail(bms_write_diagnostic_code_t::invalid_geometry,
             "hold endpoint is outside the chart's measure geometry", std::string(path));
    if (note.kind == note_kind_t::hold)
        append_root_hold_tail(note, context, channel, wav->second.to_text(), *absolute_start, path);
}

void export_branch_hold_note(const note_t& note, note_export_context_t& context,
                             const long_note_source_field_t& source_field,
                             std::string_view path) {
    const auto start = context.tree.branch_channel_lines.find(note.provenance.source_order);
    const auto end = context.tree.branch_channel_lines.find(source_field.end_source_order);
    if (start == context.tree.branch_channel_lines.end() ||
        end == context.tree.branch_channel_lines.end() ||
        note.provenance.source_spelling != start->second.text + "\n" + end->second.text ||
        note.kind != note_kind_t::hold || !note.end)
        fail(bms_write_diagnostic_code_t::branch_provenance,
             "branch hold does not identify its retained start and end channel lines",
             std::string(path));
    auto start_provenance = note.provenance;
    start_provenance.source_spelling = start->second.text;
    (void)claim_retained_channel_slot(context.branch_edits, start_provenance, source_field.start, path);
    auto end_provenance = note.provenance;
    end_provenance.source_order = source_field.end_source_order;
    end_provenance.source_spelling = end->second.text;
    (void)claim_retained_channel_slot(context.branch_edits, end_provenance, source_field.end,
                                      std::string(path) + ".end");
    const auto start_position = expected_retained_branch_slot_position(
        context.branch_edits, start->second, source_field.start.slot);
    const auto end_position = expected_retained_branch_slot_position(
        context.branch_edits, end->second, source_field.end.slot);
    if (!start_position || !end_position)
        fail(bms_write_diagnostic_code_t::branch_provenance,
             "branch hold endpoints do not map to valid retained source slots", std::string(path));
    const auto lane = context.layout.find(note.lane);
    if (lane == nullptr || !lane->bms_channels.long_note ||
        ascii_upper(*lane->bms_channels.long_note) != source_field.start.channel ||
        source_field.end.channel != source_field.start.channel)
        fail(bms_write_diagnostic_code_t::branch_provenance,
             "branch hold lane no longer matches its retained BMS channel", std::string(path));
    auto object_id = source_field.start.object_id;
    if (note.sound) object_id = exported_audio_id(context, *note.sound,
                                                  std::string(path) + ".sound");
    const auto target_start = *start_position == note.position
                                  ? source_field.start.slot
                                  : map_position_to_branch_slot(context.branch_edits, start->second,
                                                                note.position,
                                                                std::string(path) + ".position");
    const auto target_end = *end_position == *note.end
                                ? source_field.end.slot
                                : map_position_to_branch_slot(context.branch_edits, end->second,
                                                              *note.end,
                                                              std::string(path) + ".end");
    if (target_start != source_field.start.slot || object_id != source_field.start.object_id)
        apply_branch_channel_slot_edit(context.branch_edits, note.provenance.source_order,
                                       start->second, source_field.start.slot, target_start,
                                       object_id, path);
    if (target_end != source_field.end.slot)
        apply_branch_channel_slot_edit(context.branch_edits, source_field.end_source_order,
                                       end->second, source_field.end.slot, target_end,
                                       source_field.end.object_id, std::string(path) + ".end");
}

void export_branch_plain_note(const note_t& note, note_export_context_t& context,
                              std::string_view path) {
    const auto field = bms_source_slot_t::from(note.provenance.source_field);
    if (!field)
        fail(bms_write_diagnostic_code_t::branch_provenance,
             "branch note does not identify one retained channel slot", std::string(path));
    const auto* source = claim_retained_channel_slot(context.branch_edits, note.provenance,
                                                      *field, path);
    const auto original_position = expected_retained_branch_slot_position(
        context.branch_edits, *source, field->slot);
    if (!original_position)
        fail(bms_write_diagnostic_code_t::branch_provenance,
             "branch note slot does not map to a valid retained source position",
             std::string(path));
    const auto lane = context.layout.find(note.lane);
    std::optional<std::string> expected_channel;
    if (lane != nullptr) {
        if (note.kind == note_kind_t::tap) expected_channel = lane->bms_channels.visible;
        if (note.kind == note_kind_t::invisible) expected_channel = lane->bms_channels.invisible;
        if (note.kind == note_kind_t::mine) expected_channel = lane->bms_channels.mine;
    }
    if (!expected_channel || ascii_upper(*expected_channel) != field->channel || note.end)
        fail(bms_write_diagnostic_code_t::branch_provenance,
             "branch note lane or kind no longer matches its retained BMS channel",
             std::string(path));
    auto object_id = field->object_id;
    if (note.kind != note_kind_t::mine && note.sound)
        object_id = exported_audio_id(context, *note.sound, std::string(path) + ".sound");
    else if (note.kind != note_kind_t::mine) {
        const auto source_object_resolves = std::ranges::any_of(
            context.song.resources, [&](const auto& resource) {
                return bms_identity(resource, "WAV") ==
                       field->object_id;
            });
        if (source_object_resolves || note.position != *original_position)
            fail(bms_write_diagnostic_code_t::branch_provenance,
                 "an unbound branch note cannot be safely edited from its raw source slot",
                 std::string(path));
    }
    const auto target = note.position == *original_position
                            ? field->slot
                            : map_position_to_branch_slot(context.branch_edits, *source,
                                                          note.position,
                                                          std::string(path) + ".position");
    if (target != field->slot || object_id != field->object_id)
        apply_branch_channel_slot_edit(context.branch_edits, note.provenance.source_order,
                                       *source, field->slot, target, object_id, path);
}

void export_branch_note(const note_t& note, note_export_context_t& context,
                        std::string_view path) {
    const auto hold = parse_long_note_source_field(note.provenance.source_field);
    if (hold) export_branch_hold_note(note, context, *hold, path);
    else export_branch_plain_note(note, context, path);
}

struct bgm_export_context_t {
    const chart_document_t& chart;
    const branch_tree_analysis_t& tree;
    const measure_index_t& index;
    branch_event_edit_state_t& branch_edits;
    const resource_slots_t& audio_ids;
    const std::set<std::uint64_t>& branch_resource_ids;
    std::map<std::pair<std::size_t, std::uint64_t>, channel_line_t>& lines;
    const bms_write_options_t& options;
};

auto exported_bgm_audio_id(const bgm_export_context_t& context, resource_id_t resource,
                           std::string_view path) -> bms_slot_t;

void clear_converted_branch_slot(const source_provenance_t& provenance,
                                 const bms_source_slot_t& field,
                                 bgm_export_context_t& context, std::string_view path) {
    const auto* source = claim_retained_channel_slot(context.branch_edits, provenance, field, path);
    apply_branch_channel_slot_edit(context.branch_edits, provenance.source_order, *source,
                                   field.slot, field.slot, *bms_slot_t::from(0), path);
}

void export_converted_branch_bgm(const bgm_event_t& event, bgm_export_context_t& context,
                                  std::string_view path) {
    if (const auto hold = parse_long_note_source_field(event.provenance.source_field)) {
        const auto& spelling = event.provenance.source_spelling.read();
        const auto separator = spelling.find('\n');
        if (!event.end || separator == std::string::npos)
            fail(bms_write_diagnostic_code_t::branch_provenance,
                 "converted branch hold must retain both source endpoints", std::string(path));
        auto start = event.provenance;
        start.source_spelling = spelling.substr(0, separator);
        clear_converted_branch_slot(start,
            hold->start, context, path);
        auto end = event.provenance;
        end.source_order = hold->end_source_order;
        end.source_spelling = spelling.substr(separator + 1);
        clear_converted_branch_slot(end,
            hold->end, context,
            std::string(path) + ".end");
    } else {
        const auto field = bms_source_slot_t::from(event.provenance.source_field);
        if (!field || field->channel == "01" || field->channel.size() != 2 ||
            (field->channel.front() != '1' && field->channel.front() != '2'))
            fail(bms_write_diagnostic_code_t::branch_provenance,
                 "converted branch BGM has no retained playable source", std::string(path));
        clear_converted_branch_slot(event.provenance, *field, context, path);
    }
    const auto measure = std::ranges::find(context.index.entries, event.position.measure,
                                           &measure_index_entry_t::id);
    if (measure == context.index.entries.end())
        fail(bms_write_diagnostic_code_t::invalid_geometry,
             "converted branch BGM has an unknown measure", std::string(path));
    const auto [numerator, denominator] = fraction_at(context.index, event.position, std::string(path));
    const auto id = event.sound ? exported_bgm_audio_id(context, *event.sound, path).to_text() : "00";
    channel_line_t line{.measure = static_cast<std::size_t>(measure - context.index.entries.begin()),
                        .channel = "01", .notes = {}};
    line.notes.push_back({numerator, denominator, id, std::string(path)});
    context.branch_edits.converted_bgm_lines[event.provenance.source_order].push_back(
        encode_bms_channel_line(line, context.options));
}

void export_branch_bgm_event(const bgm_event_t& event, bgm_export_context_t& context,
                             std::string_view path) {
    const auto field = bms_source_slot_t::from(event.provenance.source_field);
    if (!field || field->channel != "01") {
        export_converted_branch_bgm(event, context, path);
        return;
    }
    if (event.structural_slot != field->slot)
        fail(bms_write_diagnostic_code_t::branch_provenance,
             "branch BGM event does not identify its retained source slot", std::string(path));
    const auto* source = claim_retained_channel_slot(context.branch_edits, event.provenance,
                                                      *field, path);
    const auto lane = std::ranges::find(context.chart.bgm_source_lanes, event.source_lane,
                                         &bgm_source_lane_t::id);
    // BGM lanes are per-measure columns shared by many source lines, so the
    // retained line is identified by the claimed slot, not by the lane.
    if (lane == context.chart.bgm_source_lanes.end() || event.branch)
        fail(bms_write_diagnostic_code_t::branch_provenance,
             "branch BGM event source lane no longer matches its retained source line",
             std::string(path));
    const auto original = expected_retained_branch_slot_position(context.branch_edits, *source,
                                                                  field->slot);
    if (!original)
        fail(bms_write_diagnostic_code_t::branch_provenance,
             "branch BGM slot does not map to a valid retained source position", std::string(path));
    auto object_id = event.sound ? exported_bgm_audio_id(context, *event.sound,
                                                         std::string(path) + ".sound")
                                 : *bms_slot_t::from(0);
    const auto target = event.position == *original
                            ? field->slot
                            : map_position_to_branch_slot(context.branch_edits, *source,
                                                          event.position,
                                                          std::string(path) + ".position");
    if (target != field->slot || object_id != field->object_id)
        apply_branch_channel_slot_edit(context.branch_edits, event.provenance.source_order,
                                       *source, field->slot, target, object_id, path);
}

auto exported_bgm_audio_id(const bgm_export_context_t& context, resource_id_t resource,
                           std::string_view path) -> bms_slot_t {
    const auto wav = context.audio_ids.find(resource.value);
    if (wav == context.audio_ids.end())
        fail(bms_write_diagnostic_code_t::unresolved_resource,
             "BGM event refers to a resource that is not exported as WAV", std::string(path));
    return wav->second;
}

// Slot count of the `#mmmCC:payload` line an imported event came from.
auto source_line_slot_count(std::string_view spelling) -> std::optional<std::uint64_t> {
    const auto colon = spelling.find(':');
    if (colon == std::string_view::npos) return std::nullopt;
    auto payload = spelling.substr(colon + 1);
    const auto end = payload.find_first_of(" \t\r\n");
    if (end != std::string_view::npos) payload = payload.substr(0, end);
    if (payload.empty() || payload.size() % 2 != 0) return std::nullopt;
    return payload.size() / 2;
}

void export_root_bgm_event(const bgm_event_t& event, std::size_t measure,
                           bgm_export_context_t& context, std::string_view path) {
    if (event.branch)
        fail(bms_write_diagnostic_code_t::unsupported_feature,
             "branch-local BGM events require an explicit branch export policy", std::string(path));
    const auto source_lane = std::ranges::find(context.chart.bgm_source_lanes, event.source_lane,
                                                &bgm_source_lane_t::id);
    if (source_lane == context.chart.bgm_source_lanes.end())
        fail(bms_write_diagnostic_code_t::invalid_document,
             "BGM event refers to an unknown source lane", std::string(path) + ".source_lane");
    std::string object_id = "00";
    if (event.sound) {
        if (context.branch_resource_ids.contains(event.sound->value))
            fail(bms_write_diagnostic_code_t::branch_provenance,
                 "a root BGM event refers to a resource declared only inside a branch",
                 std::string(path) + ".sound");
        object_id = exported_bgm_audio_id(context, *event.sound, std::string(path) + ".sound").to_text();
    }
    const auto [numerator, denominator] = fraction_at(context.index, event.position,
                                                       std::string(path) + ".position");
    const auto key = std::pair{measure, event.source_lane.value};
    auto [line, inserted] = context.lines.try_emplace(
        key, channel_line_t{.measure = measure, .channel = "01"});
    (void)inserted;
    if (const auto slots = source_line_slot_count(event.provenance.source_spelling))
        line->second.minimum_slots =
            checked_lcm(line->second.minimum_slots, *slots).value_or(line->second.minimum_slots);
    line->second.notes.push_back({numerator, denominator, std::move(object_id), std::string(path)});
}

void export_bgm_events_for_measure(const chart_document_t& chart, std::size_t measure,
                                   bgm_export_context_t& context) {
    for (const auto& event : chart.measures[measure].bgm_events) {
        const auto path = "$.charts[].measures[" + std::to_string(measure) + "].bgm_events[]";
        if (is_branch_source(context.tree, event.provenance))
            export_branch_bgm_event(event, context, path);
        else
            export_root_bgm_event(event, measure, context, path);
    }
}

void export_chart_notes_and_bgm(const chart_document_t& chart,
                                const branch_tree_analysis_t& tree,
                                note_export_context_t& notes,
                                bgm_export_context_t& bgm) {
    for (std::size_t measure = 0; measure < chart.measures.size(); ++measure) {
        for (const auto& note : chart.measures[measure].notes) {
            const auto path = "$.charts[].measures[" + std::to_string(measure) + "].notes[]";
            if (is_branch_source(tree, note.provenance))
                export_branch_note(note, notes, path);
            else
                export_root_note(note, notes, measure, path);
        }
        export_bgm_events_for_measure(chart, measure, bgm);
    }
}

void validate_hold_endpoints(
    std::map<std::uint64_t, std::vector<hold_endpoint_t>>& hold_endpoints) {
    for (auto& [lane, endpoints] : hold_endpoints) {
        (void)lane;
        std::ranges::sort(endpoints, {}, &hold_endpoint_t::row);
        for (std::size_t index = 0; index < endpoints.size(); index += 2)
            if (index + 1 >= endpoints.size() || endpoints[index].is_end ||
                !endpoints[index + 1].is_end ||
                endpoints[index].note_id != endpoints[index + 1].note_id)
                fail(bms_write_diagnostic_code_t::unsupported_feature,
                     "overlapping holds on one lane cannot be paired safely by BMS long-note channels",
                     index < endpoints.size() ? endpoints[index].path
                                              : "$.charts[].measures[].notes[]");
    }
}

struct bga_export_context_t {
    const chart_document_t& chart;
    const branch_tree_analysis_t& tree;
    const measure_index_t& index;
    branch_event_edit_state_t& branch_edits;
    const resource_slots_t& visual_ids;
    const std::set<std::uint64_t>& branch_resource_ids;
    std::map<std::pair<std::size_t, std::string>, channel_line_t>& lines;
    std::map<std::pair<std::size_t, std::string>, std::size_t>& line_orders;
    std::map<std::pair<std::size_t, std::uint64_t>, std::size_t> layer_counts;
    std::map<std::pair<std::size_t, std::uint64_t>, std::size_t> layer2_counts;
};

void export_branch_bga_event(const bga_event_t& event, bga_export_context_t& context) {
    const auto field = bms_source_slot_t::from(event.provenance.source_field);
    if (!field || (field->channel != "04" && field->channel != "06" &&
                   field->channel != "07" && field->channel != "0A"))
        fail(bms_write_diagnostic_code_t::branch_provenance,
             "branch BGA event does not identify one retained visual channel slot",
             "$.charts[].bga_events[]");
    const auto* source = claim_retained_channel_slot(context.branch_edits, event.provenance,
                                                      *field, "$.charts[].bga_events[]");
    const bool kind_matches =
        (field->channel == "04" && event.kind == visual_event_kind_t::background) ||
        (field->channel == "06" && event.kind == visual_event_kind_t::poor) ||
        (field->channel == "07" && event.kind == visual_event_kind_t::layer) ||
        (field->channel == "0A" && event.kind == visual_event_kind_t::layer2);
    if (!kind_matches)
        fail(bms_write_diagnostic_code_t::branch_provenance,
             "branch BGA kind no longer matches its retained BMS channel",
             "$.charts[].bga_events[]");
    const auto original = expected_retained_branch_slot_position(context.branch_edits, *source,
                                                                  field->slot);
    if (!original)
        fail(bms_write_diagnostic_code_t::branch_provenance,
             "branch BGA slot does not map to a valid retained source position",
             "$.charts[].bga_events[]");
    const auto bmp = context.visual_ids.find(event.resource.value);
    if (bmp == context.visual_ids.end())
        fail(bms_write_diagnostic_code_t::unresolved_resource,
             "branch BGA event refers to a resource that is not exported as BMP",
             "$.charts[].bga_events[].resource");
    const auto target = event.position == *original
                            ? field->slot
                            : map_position_to_branch_slot(context.branch_edits, *source,
                                                          event.position,
                                                          "$.charts[].bga_events[].position");
    if (target != field->slot || bmp->second != field->object_id)
        apply_branch_channel_slot_edit(context.branch_edits, event.provenance.source_order,
                                       *source, field->slot, target, bmp->second,
                                       "$.charts[].bga_events[]");
}

auto root_bga_channel(const bga_event_t& event, bga_export_context_t& context,
                      std::string_view path) -> std::string {
    switch (event.kind) {
    case visual_event_kind_t::background: return "04";
    case visual_event_kind_t::poor: return "06";
    case visual_event_kind_t::layer: {
        const auto absolute = context.index.row_of(event.position);
        if (!absolute)
            fail(bms_write_diagnostic_code_t::invalid_geometry,
                 "BGA event is outside the chart's measure geometry", std::string(path) + ".position");
        auto& count = context.layer_counts[{event.position.measure.value, *absolute}];
        const auto key = std::pair{static_cast<std::size_t>(event.position.measure.value), *absolute};
        const auto limit = context.layer2_counts.contains(key) ? 1U : 2U;
        if (count >= limit)
            fail(bms_write_diagnostic_code_t::duplicate_event,
                 "more than two layer events share a position; BMS channels 07 and 0A cannot "
                 "represent the collision",
                 std::string(path));
        return count++ == 0 ? "07" : "0A";
    }
    case visual_event_kind_t::layer2:
        return "0A";
    case visual_event_kind_t::video:
    case visual_event_kind_t::storyboard:
        fail(bms_write_diagnostic_code_t::unsupported_feature,
             "BMS BGA channels cannot represent video or storyboard events", std::string(path));
    }
    return {};
}

void reserve_explicit_layer2_slots(const chart_document_t& chart,
                                   bga_export_context_t& context) {
    std::map<std::pair<std::size_t, std::uint64_t>, std::size_t> legacy_counts;
    for (const auto& event : chart.bga_events) {
        if (is_branch_source(context.tree, event.provenance) ||
            (event.kind != visual_event_kind_t::layer && event.kind != visual_event_kind_t::layer2))
            continue;
        const auto absolute = context.index.row_of(event.position);
        if (!absolute)
            fail(bms_write_diagnostic_code_t::invalid_geometry,
                 "BGA event is outside the chart's measure geometry",
                 "$.charts[].bga_events[].position");
        const auto key = std::pair{static_cast<std::size_t>(event.position.measure.value), *absolute};
        if (event.kind == visual_event_kind_t::layer2) {
            if (++context.layer2_counts[key] > 1)
                fail(bms_write_diagnostic_code_t::duplicate_event,
                     "more than one Layer 2 event shares a position; BMS channel 0A cannot "
                     "represent the collision",
                     "$.charts[].bga_events[]");
        } else {
            ++legacy_counts[key];
        }
    }
    for (const auto& [key, count] : legacy_counts) {
        if (count > 1 && context.layer2_counts.contains(key))
            fail(bms_write_diagnostic_code_t::duplicate_event,
                 "two layer events collide with an explicit Layer 2 event at one position",
                 "$.charts[].bga_events[]");
    }
}

void export_root_bga_event(const bga_event_t& event, bga_export_context_t& context) {
    const std::string path = "$.charts[].bga_events[]";
    const auto channel = root_bga_channel(event, context, path);
    const auto bmp = context.visual_ids.find(event.resource.value);
    if (context.branch_resource_ids.contains(event.resource.value))
        fail(bms_write_diagnostic_code_t::branch_provenance,
             "a root BGA event refers to a resource declared only inside a branch", path + ".resource");
    if (bmp == context.visual_ids.end())
        fail(bms_write_diagnostic_code_t::unresolved_resource,
             "BGA event refers to a resource that is not exported as BMP", path + ".resource");
    const auto [numerator, denominator] = fraction_at(context.index, event.position,
                                                       path + ".position");
    const auto measure = context.chart.find_measure(event.position.measure);
    if (measure == nullptr)
        fail(bms_write_diagnostic_code_t::invalid_geometry,
             "BGA event is outside the chart's measure geometry", path + ".position");
    const auto measure_index = static_cast<std::size_t>(
        measure - context.chart.measures.data());
    const auto key = std::pair{measure_index, channel};
    auto [line, inserted] = context.lines.try_emplace(
        key, channel_line_t{.measure = measure_index, .channel = channel});
    (void)inserted;
    line->second.notes.push_back({numerator, denominator, bmp->second.to_text(), path});
    auto [order, order_inserted] = context.line_orders.try_emplace(key, event.provenance.source_order);
    if (!order_inserted) order->second = std::min(order->second, event.provenance.source_order);
}

void export_bga_events(const chart_document_t& chart, bga_export_context_t& context) {
    reserve_explicit_layer2_slots(chart, context);
    auto ordered = chart.bga_events;
    std::ranges::stable_sort(ordered, [](const auto& left, const auto& right) {
        return std::tie(left.position.measure.value, left.position.row,
                        left.provenance.source_order, left.id.value) <
               std::tie(right.position.measure.value, right.position.row,
                        right.provenance.source_order, right.id.value);
    });
    for (const auto& event : ordered) {
        if (is_branch_source(context.tree, event.provenance))
            export_branch_bga_event(event, context);
        else
            export_root_bga_event(event, context);
    }
}

void append_bms_bpm_header(const chart_document_t& chart, bool can_project_timing,
                           const bpm_event_t* projected_initial_bpm,
                           const branch_tree_analysis_t& tree, const measure_index_t& index,
                           std::vector<std::string>& output) {
    if (can_project_timing) {
        if (projected_initial_bpm)
            output.emplace_back("#BPM " + exact_decimal(
                projected_initial_bpm->beats_per_minute, "$.charts[].bpms[].beats_per_minute"));
        return;
    }
    std::vector<const bpm_event_t*> root_bpms;
    for (const auto& bpm : chart.bpms)
        if (!is_branch_source(tree, bpm.provenance) &&
            !is_retained_timing_source(tree, bpm.provenance))
            root_bpms.push_back(&bpm);
    if (root_bpms.size() > 1 ||
        (!root_bpms.empty() &&
         index.row_of(root_bpms.front()->position) != std::optional<std::uint64_t>{0}))
        fail(bms_write_diagnostic_code_t::unsupported_feature,
             "this writer slice can export only one direct BPM at chart position zero",
             "$.charts[].bpms");
    if (!root_bpms.empty())
        output.emplace_back("#BPM " + exact_decimal(root_bpms.front()->beats_per_minute,
                                                      "$.charts[].bpms[0].bpm"));
}

void append_measure_ratio_lines(const chart_document_t& chart,
                                const branch_tree_analysis_t& tree,
                                std::vector<bms_write_diagnostic_t>& diagnostics,
                                std::vector<std::string>& output) {
    bool warned_meter = false;
    for (std::size_t measure = 0; measure < chart.measures.size(); ++measure) {
        const auto& definition = chart.measures[measure].definition;
        if (tree.branch_measure_indices.contains(measure)) continue;
        if (definition.meter && !warned_meter) {
            warn(diagnostics, bms_write_diagnostic_code_t::lossy_transform,
                 "BMS measure ratios preserve duration but not authored beat grouping",
                 "$.charts[].measures[].definition.meter");
            warned_meter = true;
        }
        if (definition.length != rational_t{1, 1}) {
            const auto prefix = measure < 10 ? std::string("00")
                               : measure < 100 ? std::string("0")
                                               : std::string();
            output.emplace_back("#" + prefix + std::to_string(measure) + "02:" +
                                exact_decimal(definition.length.numerator,
                                              definition.length.denominator,
                                              "$.charts[].measures[].definition.length"));
        }
    }
    for (const auto& line : tree.root_measure_ratio_lines) {
        if (!tree.branch_measure_indices.contains(line.measure_index)) continue;
        if (has_line_break_or_nul(line.text) || !is_valid_utf8(line.text))
            fail(bms_write_diagnostic_code_t::branch_provenance,
                 "retained BMS measure-ratio statements must be valid UTF-8 single lines",
                 "$.charts[].bms_control_tree");
        output.push_back(line.text);
    }
}

void append_ordered_channel_lines(
    const std::map<std::pair<std::size_t, std::string>, channel_line_t>& channel_lines,
    const std::map<std::pair<std::size_t, std::string>, std::size_t>& bga_line_order,
    const std::map<std::pair<std::size_t, std::uint64_t>, channel_line_t>& bgm_lines,
    const chart_document_t& chart, const bms_write_options_t& options,
    std::vector<std::string>& output) {
    std::vector<const channel_line_t*> ordered_channels;
    ordered_channels.reserve(channel_lines.size());
    for (const auto& [key, line] : channel_lines) {
        (void)key;
        ordered_channels.push_back(&line);
    }
    std::ranges::stable_sort(ordered_channels, [&](const auto* left, const auto* right) {
        const auto left_key = std::pair{left->measure, left->channel};
        const auto right_key = std::pair{right->measure, right->channel};
        const auto left_order = bga_line_order.contains(left_key) ? bga_line_order.at(left_key) : 0;
        const auto right_order = bga_line_order.contains(right_key) ? bga_line_order.at(right_key) : 0;
        return std::tie(left->measure, left_order, left->channel) <
               std::tie(right->measure, right_order, right->channel);
    });
    for (const auto* line : ordered_channels)
        output.push_back(encode_bms_channel_line(*line, options));

    struct bgm_line_t {
        std::size_t measure{};
        std::uint64_t lane{};
        const channel_line_t* line{};
        auto operator==(const bgm_line_t&) const -> bool = default;
    };
    std::vector<bgm_line_t> ordered_bgm;
    ordered_bgm.reserve(bgm_lines.size());
    for (const auto& [key, line] : bgm_lines) {
        const auto& [measure, lane] = key;
        ordered_bgm.emplace_back(measure, lane, &line);
    }
    std::ranges::stable_sort(ordered_bgm, [&](const auto& left, const auto& right) {
        const auto left_lane = std::ranges::find(chart.bgm_source_lanes, left.lane,
                                                 [](const auto& lane) { return lane.id.value; });
        const auto right_lane = std::ranges::find(chart.bgm_source_lanes, right.lane,
                                                  [](const auto& lane) { return lane.id.value; });
        const auto left_order = left_lane == chart.bgm_source_lanes.end()
                                    ? std::numeric_limits<std::size_t>::max()
                                    : left_lane->source_order;
        const auto right_order = right_lane == chart.bgm_source_lanes.end()
                                     ? std::numeric_limits<std::size_t>::max()
                                     : right_lane->source_order;
        return std::tie(left.measure, left_order, left.lane) <
               std::tie(right.measure, right_order, right.lane);
    });
    for (const auto& entry : ordered_bgm)
        output.push_back(encode_bms_channel_line(*entry.line, options));
}

struct branch_tree_emission_context_t {
    const branch_tree_analysis_t& tree;
    std::map<std::size_t, branch_channel_edit_t>& channel_edits;
    const std::map<std::pair<std::size_t, std::size_t>, std::string>& slot_claims;
    const std::map<std::size_t, std::string>& metadata_edits;
    const std::map<std::size_t, std::string>& resource_edits;
    const std::map<std::size_t, std::string>& ratio_edits;
    const std::map<std::size_t, std::string>& bpm_edits;
    const std::map<std::size_t, std::string>& timing_edits;
    std::vector<std::string> output;
    std::set<std::size_t> emitted_metadata;
    std::set<std::size_t> emitted_resources;
    std::set<std::size_t> emitted_ratios;
    std::set<std::size_t> emitted_bpms;
    std::set<std::size_t> emitted_timing;
    std::set<std::size_t> emitted_channels;
};

void append_branch_channel_patch(std::size_t order, std::string_view line,
                                 branch_tree_emission_context_t& context,
                                 const branch_event_edit_state_t& branch_edits) {
    auto& patch = context.channel_edits.at(order);
    if (!patch.source || patch.text != line || patch.payload_begin > patch.text.size() ||
        patch.payload.size() > patch.text.size() - patch.payload_begin)
        fail(bms_write_diagnostic_code_t::branch_provenance,
             "edited branch channel line does not match its retained control-tree line",
             "$.charts[].bms_control_tree");
    auto payload = patch.payload;
    for (const auto slot : patch.cleared_slots) {
        if (slot >= payload.size() / 2)
            fail(bms_write_diagnostic_code_t::branch_provenance,
                 "edited branch channel clear operation is outside its retained line",
                 "$.charts[].bms_control_tree");
        payload.replace(slot * 2, 2, "00");
    }
    for (const auto& [slot, object_id] : patch.written_slots) {
        if (slot >= payload.size() / 2)
            fail(bms_write_diagnostic_code_t::branch_provenance,
                 "edited branch channel write operation is outside its retained line",
                 "$.charts[].bms_control_tree");
        const auto origin = patch.written_slot_origins.find(slot);
        const auto original = patch.payload.substr(slot * 2, 2);
        if (origin == patch.written_slot_origins.end() ||
            (slot != origin->second && !patch.cleared_slots.contains(slot) &&
             (original != "00" || branch_edits.slot_claims.contains({order, slot}))))
            fail(bms_write_diagnostic_code_t::branch_provenance,
                 "edited branch channel event would overwrite another retained source slot",
                 "$.charts[].bms_control_tree");
        payload.replace(slot * 2, 2, object_id.to_text());
    }
    patch.text.replace(patch.payload_begin, patch.payload.size(), payload);
    context.output.push_back(std::move(patch.text));
    if (!context.emitted_channels.insert(order).second)
        fail(bms_write_diagnostic_code_t::branch_provenance,
             "edited branch channel line appears more than once in the retained tree",
             "$.charts[].bms_control_tree");
}

auto edited_branch_resource_line(std::size_t order, std::string_view line,
                                 std::string_view replacement,
                                 branch_tree_emission_context_t& context) -> std::string {
    const auto source = context.tree.branch_resource_fields.find(order);
    if (source == context.tree.branch_resource_fields.end())
        fail(bms_write_diagnostic_code_t::branch_provenance,
             "edited branch resource has no retained source identity", "$.charts[].bms_control_tree");
    const auto value = replace_retained_header_value(line, source->second.token,
                                                      source->second.value, replacement);
    if (!value || !context.emitted_resources.insert(order).second)
        fail(bms_write_diagnostic_code_t::branch_provenance,
             "edited branch resource does not identify one unambiguous retained source statement",
             "$.charts[].bms_control_tree");
    return *value;
}

auto edited_branch_statement(std::size_t order, std::string_view line,
                             branch_tree_emission_context_t& context) -> std::string {
    const auto metadata = context.metadata_edits.find(order);
    const auto resource = context.resource_edits.find(order);
    const auto ratio = context.ratio_edits.find(order);
    const auto bpm = context.bpm_edits.find(order);
    const auto timing = context.timing_edits.find(order);
    const auto count = static_cast<unsigned>(metadata != context.metadata_edits.end()) +
                       static_cast<unsigned>(resource != context.resource_edits.end()) +
                       static_cast<unsigned>(ratio != context.ratio_edits.end()) +
                       static_cast<unsigned>(bpm != context.bpm_edits.end()) +
                       static_cast<unsigned>(timing != context.timing_edits.end());
    if (count != 1)
        fail(bms_write_diagnostic_code_t::branch_provenance,
             "one retained branch statement is ambiguously claimed by multiple edits",
             "$.charts[].bms_control_tree");
    if (metadata != context.metadata_edits.end()) {
        const auto source = context.tree.branch_metadata_fields.find(order);
        if (source == context.tree.branch_metadata_fields.end())
            fail(bms_write_diagnostic_code_t::branch_provenance,
                 "edited branch metadata has no retained source identity", "$.charts[].bms_control_tree");
        const auto replaced = replace_retained_header_value(line, source->second.token,
                                                             source->second.value, metadata->second);
        if (!replaced || !context.emitted_metadata.insert(order).second)
            fail(bms_write_diagnostic_code_t::branch_provenance,
                 "edited branch metadata does not identify one unambiguous retained source statement",
                 "$.charts[].bms_control_tree");
        return *replaced;
    }
    if (bpm != context.bpm_edits.end()) {
        const auto source = context.tree.branch_direct_bpm_lines.find(order);
        if (source == context.tree.branch_direct_bpm_lines.end())
            fail(bms_write_diagnostic_code_t::branch_provenance,
                 "edited branch BPM has no retained source identity", "$.charts[].bms_control_tree");
        const auto replaced = replace_retained_header_value(line, "BPM", source->second.raw_value,
                                                             bpm->second);
        if (!replaced || !context.emitted_bpms.insert(order).second)
            fail(bms_write_diagnostic_code_t::branch_provenance,
                 "edited branch BPM does not identify one unambiguous retained source statement",
                 "$.charts[].bms_control_tree");
        return *replaced;
    }
    if (timing != context.timing_edits.end()) {
        const auto source = context.tree.timing_declarations.find(order);
        if (source == context.tree.timing_declarations.end())
            fail(bms_write_diagnostic_code_t::branch_provenance,
                 "edited extended BPM or STOP value has no retained source declaration",
                 "$.charts[].bms_control_tree");
        const auto replaced = replace_retained_header_value(line, source->second.token,
            source->second.raw_value, timing->second);
        if (!replaced || !context.emitted_timing.insert(order).second)
            fail(bms_write_diagnostic_code_t::branch_provenance,
                 "edited timing declaration does not identify one unambiguous retained source statement",
                 "$.charts[].bms_control_tree");
        return *replaced;
    }
    if (ratio != context.ratio_edits.end()) {
        const auto source = context.tree.branch_measure_ratio_lines.find(order);
        if (source == context.tree.branch_measure_ratio_lines.end())
            fail(bms_write_diagnostic_code_t::branch_provenance,
                 "edited branch measure length has no retained source identity",
                 "$.charts[].bms_control_tree");
        const auto replaced = replace_retained_measure_length(line, source->second.measure_index,
                                                               source->second.raw_value,
                                                               ratio->second);
        if (!replaced || !context.emitted_ratios.insert(order).second)
            fail(bms_write_diagnostic_code_t::branch_provenance,
                 "edited branch measure length does not identify one unambiguous retained source statement",
                 "$.charts[].bms_control_tree");
        return *replaced;
    }
    return edited_branch_resource_line(order, line, resource->second, context);
}

auto emit_preserved_branch_lines(const branch_tree_analysis_t& tree,
                                 branch_tree_emission_context_t& context,
                                 const branch_event_edit_state_t& branch_edits)
    -> std::vector<std::string> {
    context.output.reserve(tree.preserved_lines.size());
    for (const auto& [order, line] : tree.preserved_lines) {
        if (has_line_break_or_nul(line) || !is_valid_utf8(line))
            fail(bms_write_diagnostic_code_t::branch_provenance,
                 "retained BMS control-tree statements must be valid UTF-8 single lines",
                 "$.charts[].bms_control_tree");
        if (context.channel_edits.contains(order)) {
            append_branch_channel_patch(order, line, context, branch_edits);
            if (const auto added = branch_edits.converted_bgm_lines.find(order);
                added != branch_edits.converted_bgm_lines.end())
                context.output.insert(context.output.end(), added->second.begin(), added->second.end());
            continue;
        }
        const auto has_edit = context.metadata_edits.contains(order) ||
                              context.resource_edits.contains(order) ||
                              context.ratio_edits.contains(order) ||
                              context.bpm_edits.contains(order) ||
                              context.timing_edits.contains(order);
        context.output.push_back(has_edit ? edited_branch_statement(order, line, context)
                                          : line);
    }
    return context.output;
}

void validate_branch_tree_edits_emitted(const branch_tree_emission_context_t& context,
                                        const branch_event_edit_state_t& branch_edits) {
    if (context.emitted_metadata.size() != context.metadata_edits.size())
        fail(bms_write_diagnostic_code_t::branch_provenance,
             "one or more edited branch metadata statements are absent from the retained tree",
             "$.charts[].bms_control_tree");
    if (context.emitted_resources.size() != context.resource_edits.size())
        fail(bms_write_diagnostic_code_t::branch_provenance,
             "one or more edited branch resource statements are absent from the retained tree",
             "$.charts[].bms_control_tree");
    if (context.emitted_ratios.size() != context.ratio_edits.size())
        fail(bms_write_diagnostic_code_t::branch_provenance,
             "one or more edited branch measure lengths are absent from the retained tree",
             "$.charts[].bms_control_tree");
    if (context.emitted_bpms.size() != context.bpm_edits.size())
        fail(bms_write_diagnostic_code_t::branch_provenance,
             "one or more edited branch BPM statements are absent from the retained tree",
             "$.charts[].bms_control_tree");
    if (context.emitted_timing.size() != context.timing_edits.size())
        fail(bms_write_diagnostic_code_t::branch_provenance,
             "one or more edited extended BPM or STOP declarations are absent from the retained tree",
             "$.charts[].bms_control_tree");
    if (context.emitted_channels.size() != branch_edits.channel_edits.size())
        fail(bms_write_diagnostic_code_t::branch_provenance,
             "one or more edited branch channel lines are absent from the retained tree",
             "$.charts[].bms_control_tree");
}

void append_preserved_branch_tree(const branch_tree_analysis_t& tree,
                                 std::vector<std::string>& output,
                                 std::vector<std::string> preserved_lines) {
    if (!tree.has_control_flow || preserved_lines.empty()) return;
    if (!tree.branch_source_begin || !tree.branch_source_end)
        fail(bms_write_diagnostic_code_t::branch_provenance,
             "retained BMS branch tree has no source-order span",
             "$.charts[].bms_control_tree");
    bool root_before_tree = true;
    bool root_after_tree = !tree.root_source_orders.empty();
    for (const auto source_order : tree.root_source_orders) {
        root_before_tree = root_before_tree && source_order < *tree.branch_source_begin;
        root_after_tree = root_after_tree && source_order > *tree.branch_source_end;
    }
    if (!tree.root_source_orders.empty() && !root_before_tree && !root_after_tree)
        fail(bms_write_diagnostic_code_t::branch_provenance,
             "root semantic statements occur on both sides of retained branch source; this writer cannot interleave normalized lines without changing override order",
             "$.charts[].bms_control_tree");
    if (root_after_tree)
        output.insert(output.begin(), preserved_lines.begin(), preserved_lines.end());
    else
        output.insert(output.end(), preserved_lines.begin(), preserved_lines.end());
}

auto normalized_write(const song_document_t& song, const chart_document_t& chart,
                      const bms_write_options_t& options,
                      std::vector<bms_write_diagnostic_t>& diagnostics) -> std::string {
    validate_normalized_write_input(song, chart);
    const auto branch_state = branch_write_state_t::from(song, chart, options, diagnostics);
    const auto& branch_tree = branch_state.tree;
    const auto can_project_timing = branch_state.can_project_timing;
    const auto& active_branch_orders = branch_state.active_orders;
    const auto& branch_measure_ratio_edits = branch_state.measure_ratio_edits;
    const auto branch_source_bytes = source_provenance_bytes(song, chart);
    auto branch_direct_bpm_edits = collect_branch_direct_bpm_edits(
        chart, branch_tree, active_branch_orders, branch_source_bytes);
    validate_retained_pauses(chart, branch_tree);
    if (!can_project_timing && !chart.scrolls.empty())
        fail(bms_write_diagnostic_code_t::unsupported_branch_policy,
             "normalized scroll export in a retained BMS program requires explicit flatten_active",
             "$.charts[].scrolls");

    validate_unsupported_chart_features(chart, can_project_timing, branch_tree,
                                        diagnostics);
    const auto labels = metadata_labels_t::from(song.metadata, chart.metadata);

    const auto layout = layout_for_export(chart, options, diagnostics);
    auto lane_channels = export_lane_channels(layout);
    auto& long_note_channels = lane_channels.long_note;

    auto resource_state = resource_export_state_t::from(song, chart, branch_tree, diagnostics);
    auto& audio_ids = resource_state.audio_ids;
    auto& visual_ids = resource_state.visual_ids;
    auto& branch_resource_ids = resource_state.branch_resource_ids;
    auto& branch_resource_edits = resource_state.branch_resource_edits;

    const auto measure_index_result = measure_index_t::from(chart);
    if (!measure_index_result.has_value()) {
        fail(bms_write_diagnostic_code_t::invalid_geometry,
             "chart measure geometry cannot be represented safely", "$.charts[].measures");
    }
    const auto& index = measure_index_result.value();

    branch_event_edit_state_t branch_edits{chart, branch_tree, active_branch_orders,
                                           branch_source_bytes, index, {}, {}, {}, {}};
    auto& branch_channel_edits = branch_edits.channel_edits;
    auto& branch_timing_declaration_edits = branch_edits.timing_declaration_edits;
    apply_branch_bpm_edits(chart, branch_edits);
    apply_branch_pause_edits(chart, branch_edits);

    std::map<std::pair<std::size_t, std::string>, channel_line_t> channel_lines;
    std::map<std::pair<std::size_t, std::uint64_t>, channel_line_t> bgm_lines;
    std::map<std::pair<std::size_t, std::string>, std::size_t> bga_line_order;
    std::vector<std::string> projected_timing_declarations;
    const bpm_event_t* projected_initial_bpm{};
    if (can_project_timing) {
        auto projection = bms_timing_projection_t::from(chart, index, channel_lines);
        projected_timing_declarations = std::move(projection.declarations);
        projected_initial_bpm = projection.initial_bpm;
    }
    std::map<std::uint64_t, std::vector<hold_endpoint_t>> hold_endpoints;
    note_export_context_t note_context{song, chart, branch_tree, layout, index, branch_edits,
                                       lane_channels.visible, long_note_channels, audio_ids,
                                       branch_resource_ids, channel_lines, hold_endpoints};
    bgm_export_context_t bgm_context{chart, branch_tree, index, branch_edits, audio_ids,
                                     branch_resource_ids, bgm_lines, options};
    export_chart_notes_and_bgm(chart, branch_tree, note_context, bgm_context);

    validate_hold_endpoints(hold_endpoints);

    for (const auto& source_lane : chart.bgm_source_lanes) {
        if (branch_tree.branch_source_orders.contains(source_lane.source_order))
            continue;
        if (std::ranges::none_of(bgm_lines, [&](const auto& entry) {
                return entry.first.second == source_lane.id.value;
            })) {
            warn(diagnostics, bms_write_diagnostic_code_t::lossy_transform,
                 "empty editor BGM source lanes have no BMS representation and are omitted",
                 "$.charts[].bgm_source_lanes");
        }
    }

    bga_export_context_t bga_context{chart, branch_tree, index, branch_edits, visual_ids,
                                     branch_resource_ids, channel_lines, bga_line_order, {}, {}};
    export_bga_events(chart, bga_context);

    auto metadata = metadata_header_t::from(song, chart, layout, branch_state, labels, diagnostics);
    auto& output = metadata.lines;

    append_bms_bpm_header(chart, can_project_timing, projected_initial_bpm,
                          branch_tree, index, output);

    resource_state.append_declarations(output);
    output.insert(output.end(), projected_timing_declarations.begin(),
                  projected_timing_declarations.end());

    append_measure_ratio_lines(chart, branch_tree, diagnostics, output);

    append_ordered_channel_lines(channel_lines, bga_line_order, bgm_lines, chart, options, output);

    branch_tree_emission_context_t tree_emission{branch_tree,
                                                  branch_channel_edits,
                                                  branch_edits.slot_claims,
                                                  metadata.branch_edits,
                                                  branch_resource_edits,
                                                  branch_measure_ratio_edits,
                                                  branch_direct_bpm_edits,
                                                  branch_timing_declaration_edits,
                                                  {}, {}, {}, {}, {}, {}, {}};
    auto preserved_tree_lines = emit_preserved_branch_lines(branch_tree, tree_emission, branch_edits);
    validate_branch_tree_edits_emitted(tree_emission, branch_edits);
    append_preserved_branch_tree(branch_tree, output, std::move(preserved_tree_lines));

    std::string bytes = "\xef\xbb\xbf";
    for (const auto& line : output) {
        bytes += line;
        bytes.push_back('\n');
    }
    return bytes;
}

} // namespace

auto bms_write_options_t::from_profile(std::string_view name) -> std::optional<bms_write_options_t> {
    constexpr std::array profiles{
        std::pair{std::string_view{"beatoraja"}, bms_export_profile_t::beatoraja},
        std::pair{std::string_view{"lr2_compatible"}, bms_export_profile_t::lr2_compatible}};
    const auto found = std::ranges::find(profiles, name, &decltype(profiles)::value_type::first);
    if (found == profiles.end()) return std::nullopt;
    return bms_write_options_t{.profile = found->second};
}

auto write_bms_legacy_witness(const song_document_t& song, bms_write_options_t options) -> bms_write_outcome_t {
    bms_write_outcome_t result{};
    try {
        const chart_document_t* chart{};
        if (options.chart.has_value()) {
            const auto found =
                song.find_chart(*options.chart);
            if (found == nullptr) {
                fail(bms_write_diagnostic_code_t::missing_chart,
                     "requested chart ID does not exist", "$.charts");
            }
            chart = &*found;
        } else if (song.charts.size() == 1) {
            chart = &song.charts.front();
        } else {
            fail(bms_write_diagnostic_code_t::missing_chart,
                 "select one chart explicitly when the song does not contain exactly one chart",
                 "$.charts");
        }
        const auto override_diagnostics = validate_metadata_overrides(chart->metadata.overrides, format_family_t::bms);
        if (!override_diagnostics.empty()) fail(bms_write_diagnostic_code_t::unsupported_feature,
            override_diagnostics.front().message, "$.charts[].metadata.overrides");
        const auto writes_computed_sv = chart->normalize_bpm_speed || std::ranges::any_of(
            chart->sv_recipes, [](const auto& recipe) { return recipe.enabled; });
        auto baked_chart = bake_sv_for_export(*chart);
        if (!baked_chart.value || !baked_chart.diagnostics.empty()) {
            fail(bms_write_diagnostic_code_t::unrepresentable_number,
                 "SV recipe export bake failed: " + baked_chart.diagnostics.front().message,
                 "$.charts[].sv_recipes");
        }
        chart = &*baked_chart.value;
        validate_bms_profile(song, *chart, options);

        if (!options.output_encoding.has_value() && options.preserve_unchanged_source &&
            song.charts.size() == 1 && !writes_computed_sv && !chart->metadata.overrides.has_values() &&
            chart->beat_zero_audio_offset_seconds.numerator == 0 &&
            options.branch_policy == bms_branch_policy_t::preserve_tree) {
            if (const auto source = bms_source_t::from(song, *chart, true)) {
                result.value = write_retained_bms_source(*source, options);
                return result;
            }
        }
        auto normalized = normalized_write(song, *chart, options, result.diagnostics);
        const auto encoding = options.output_encoding.value_or(
            options.profile == bms_export_profile_t::beatoraja ? text_encoding_t::utf8 : text_encoding_t::cp932);
        result.value = encode_bms_text(normalized, encoding);
    } catch (const write_failure_t& failure) {
        result.diagnostics.push_back(
            {diagnostic_severity_t::error, failure.code, failure.message, failure.path});
    }
    return result;
}

} // namespace wormedit
