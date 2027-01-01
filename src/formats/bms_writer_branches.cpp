#include "bms_writer_branches.h"
#include <wormedit/core/catalogs.h>
#include "bms_writer_internal.h"
#include "../core/text_util.h"

#include "bms_timing_directive.h"
#include <wormedit/core/bms_branch_view.h>
#include <algorithm>
#include <charconv>
#include <utility>

namespace wormedit::bms_writer_detail {

auto is_safe_metadata_token(std::string_view token) -> bool {
    if (token.empty() || !((token.front() >= 'A' && token.front() <= 'Z') ||
                           (token.front() >= 'a' && token.front() <= 'z'))) {
        return false;
    }
    return std::ranges::all_of(token, [](char character) {
        return (character >= 'A' && character <= 'Z') || (character >= 'a' && character <= 'z') ||
               (character >= '0' && character <= '9') || character == '_';
    });
}

using text_util::ascii_upper;

auto trim_ascii_whitespace(std::string_view text) -> std::string_view {
    return text_util::trim(text, text_util::ascii_whitespace);
}

using text_util::is_valid_utf8;

auto source_provenance_bytes(const song_document_t& song, const chart_document_t& chart)
    -> std::shared_ptr<const std::vector<std::byte>> {
    const auto source = bms_source_t::from(song, chart, false);
    return source ? source->bytes : nullptr;
}

auto is_source_measure_line_current(const source_measure_line_t& source,
                                       std::span<const std::byte> original_bytes) -> bool {
    if (source.source_span.byte_end <= source.source_span.byte_begin ||
        source.source_span.byte_end > original_bytes.size() ||
        !std::ranges::all_of(source.text, [](char character) {
            return static_cast<unsigned char>(character) <= 0x7fU;
        })) {
        return false;
    }
    const auto ending = bms_line_ending_bytes(source.line_ending);
    const auto span_size = source.source_span.byte_end - source.source_span.byte_begin;
    if (span_size != source.text.size() + ending.size()) {
        return false;
    }
    for (std::size_t index = 0; index < source.text.size(); ++index) {
        if (std::to_integer<unsigned char>(original_bytes[source.source_span.byte_begin + index]) !=
            static_cast<unsigned char>(source.text[index])) {
            return false;
        }
    }
    for (std::size_t index = 0; index < ending.size(); ++index) {
        if (std::to_integer<unsigned char>(
                original_bytes[source.source_span.byte_begin + source.text.size() + index]) !=
            static_cast<unsigned char>(ending[index])) {
            return false;
        }
    }
    return true;
}

auto is_measure_length_command(std::string_view token) -> std::optional<std::size_t> {
    if (token.size() != 5 || token.substr(3) != "02" ||
        !std::ranges::all_of(token.substr(0, 3),
                             [](char character) { return character >= '0' && character <= '9'; })) {
        return std::nullopt;
    }
    return static_cast<std::size_t>((token[0] - '0') * 100 + (token[1] - '0') * 10 +
                                    (token[2] - '0'));
}

auto can_emit_unmodeled_root_line(const std::string& text) -> bool {
    return !text.empty() && !has_line_break_or_nul(text) && is_valid_utf8(text);
}

auto has_bms_source_provenance(const source_provenance_t& provenance) -> bool {
    return provenance.family == format_family_t::bms && !provenance.source_spelling.empty();
}

auto is_branch_source(const branch_tree_analysis_t& tree,
                     const source_provenance_t& provenance) -> bool {
    return has_bms_source_provenance(provenance) &&
           tree.branch_source_orders.contains(provenance.source_order);
}

namespace {

struct retained_measure_length_t {
    std::size_t source_order{};
    rational_t length;
    auto operator==(const retained_measure_length_t&) const -> bool = default;
};

auto is_timing_command(std::string_view token) -> bool {
    if (token == "BPM" || bms_timing_directive_t::from(token)) return true;
    return token.size() == 5 && token[0] >= '0' && token[0] <= '9' && token[1] >= '0' &&
           token[1] <= '9' && token[2] >= '0' && token[2] <= '9' &&
           (token.substr(3) == "03" || std::ranges::any_of(bms_timing_directives,
               [token](const auto& directive) { return token.substr(3) == directive.channel; }));
}

auto is_timing_declaration(std::string_view token) -> bool {
    return bms_timing_directive_t::from(token) != nullptr;
}

auto source_line_for_node(const bms_control_node_t& node,
                          std::size_t measure = 0)
    -> source_measure_line_t {
    return {
        .source_order = node.source_order,
        .measure_index = measure,
        .text = node.original_text,
        .raw_value = node.raw_value,
        .source_span = node.source_span,
        .line_ending = node.line_ending,
    };
}

void record_timing_declaration(const bms_control_node_t& node, std::string_view token,
                               branch_tree_analysis_t& result) {
    if (is_timing_declaration(token)) {
        result.timing_declarations.emplace(
            node.source_order,
            retained_timing_declaration_t{node.source_order, std::string(token), node.raw_value,
                                          node.original_text, node.source_span, node.line_ending});
    }
}

auto branch_channel_line(const bms_control_node_t& node, std::string_view token)
    -> std::optional<retained_channel_line_t> {
    if (is_measure_length_command(token) || token.size() != 5 || token[0] < '0' || token[0] > '9' ||
        token[1] < '0' || token[1] > '9' || token[2] < '0' || token[2] > '9' ||
        !bms_slot_t::from(token.substr(3), bms36_case_policy_t::uppercase_only) || node.original_text.size() < 7 ||
        node.original_text[6] != ':') {
        return std::nullopt;
    }
    return retained_channel_line_t{
        node.source_order,
        static_cast<std::size_t>((token[0] - '0') * 100 + (token[1] - '0') * 10 +
                                 (token[2] - '0')),
        std::string(token.substr(3, 2)), node.original_text, node.raw_value, node.source_span,
        node.line_ending};
}

void analyze_branch_raw_statement(const bms_control_node_t& node, std::string_view token,
                                  branch_tree_analysis_t& result) {
    result.branch_source_orders.insert(node.source_order);
    if (is_safe_metadata_token(token) &&
        (!generated_or_channel_token(token) || token == "PLAYER")) {
        result.metadata_fields.emplace(node.source_order,
                                       retained_bms_field_t{std::string(token), node.raw_value});
        result.branch_metadata_fields.emplace(node.source_order,
                                              retained_bms_field_t{std::string(token), node.raw_value});
    }
    if (const auto measure = is_measure_length_command(token); measure) {
        result.branch_measure_indices.insert(*measure);
        result.branch_measure_ratio_lines.emplace(node.source_order,
                                                  source_line_for_node(node, *measure));
    }
    if (is_timing_command(token)) {
        result.has_branch_timing = true;
        result.retained_timing_source_orders.insert(node.source_order);
        record_timing_declaration(node, token, result);
        if (token == "BPM") {
            result.branch_direct_bpm_lines.emplace(node.source_order, source_line_for_node(node));
        }
    }
    const auto resource_slot = token.size() == 5 && (token.starts_with("WAV") || token.starts_with("BMP"))
        ? bms_slot_t::from(token.substr(3), bms36_case_policy_t::uppercase_only) : std::nullopt;
    if (resource_slot) {
        result.branch_resource_ids.emplace(std::string(token.substr(0, 3)), *resource_slot);
        result.branch_resource_fields.emplace(
            node.source_order, retained_bms_field_t{std::string(token), node.raw_value});
        result.branch_resource_source_lines.emplace(node.source_order, node.original_text);
    }
    if (auto channel = branch_channel_line(node, token); channel) {
        result.branch_channel_lines.emplace(node.source_order, std::move(*channel));
    }
    result.preserved_lines.emplace_back(node.source_order, node.original_text);
}

void analyze_root_raw_statement(const bms_control_node_t& node, std::string_view token,
                                branch_tree_analysis_t& result) {
    if (is_safe_metadata_token(token)) {
        result.metadata_fields.emplace(node.source_order,
                                       retained_bms_field_t{std::string(token), node.raw_value});
    }
    if (const auto measure = is_measure_length_command(token); measure) {
        result.root_measure_ratio_lines.push_back(source_line_for_node(node, *measure));
    }
    if (is_timing_command(token)) {
        result.root_timing_lines.emplace_back(node.source_order, node.original_text);
        record_timing_declaration(node, token, result);
        if (token == "BPM") {
            result.root_direct_bpm_lines.push_back(source_line_for_node(node));
        }
    } else if (is_safe_metadata_token(token) || generated_or_channel_token(token) ||
               is_measure_length_command(token)) {
        result.root_source_orders.insert(node.source_order);
    }
    if (!is_safe_metadata_token(token) && !generated_or_channel_token(token)) {
        result.has_unmodeled_root_statement = true;
        result.root_unmodeled_lines.emplace_back(node.source_order, node.original_text);
    }
}

void visit_branch_tree(const bms_control_node_t& node, bool inside_branch,
                       branch_tree_analysis_t& result) {
    if (is_branch_boundary(node.kind)) {
        result.has_branches = true;
    }
    const auto synthetic = node.kind == bms_control_kind_t::root ||
                           node.kind == bms_control_kind_t::if_group;
    const auto control_statement = !synthetic && node.kind != bms_control_kind_t::raw_statement;
    if (!synthetic && node.source_order < std::numeric_limits<std::size_t>::max()) {
        if (inside_branch) {
            result.branch_source_orders.insert(node.source_order);
        }
        if (control_statement && !node.original_text.empty()) {
            result.preserved_lines.emplace_back(node.source_order, node.original_text);
        } else if (node.kind == bms_control_kind_t::raw_statement && !node.original_text.empty()) {
            const auto token = ascii_upper(node.command_token);
            if (inside_branch) {
                analyze_branch_raw_statement(node, token, result);
            } else {
                analyze_root_raw_statement(node, token, result);
            }
        }
    }
    if (node.close_text && node.close_source_order) {
        result.preserved_lines.emplace_back(*node.close_source_order, *node.close_text);
    }
    const auto child_scope = inside_branch || is_branch_boundary(node.kind);
    for (const auto& child : node.children) {
        visit_branch_tree(child, child_scope, result);
    }
}

auto analyze_branch_tree(const bms_control_node_t& root) -> branch_tree_analysis_t {
    branch_tree_analysis_t result;
    result.has_control_flow = root.has_control_flow();
    visit_branch_tree(root, false, result);
    if (!result.preserved_lines.empty()) {
        const auto [first, last] = std::minmax_element(
            result.preserved_lines.begin(), result.preserved_lines.end(),
            [](const auto& left, const auto& right) { return left.source_order < right.source_order; });
        result.branch_source_begin = first->source_order;
        result.branch_source_end = last->source_order;
    }
    if (result.has_branches && result.has_branch_timing) {
        result.preserved_lines.insert(result.preserved_lines.end(),
                                      result.root_timing_lines.begin(),
                                      result.root_timing_lines.end());
        for (const auto& [source_order, line] : result.root_timing_lines) {
            (void)line;
            result.retained_timing_source_orders.insert(source_order);
        }
    } else {
        result.retained_timing_source_orders.clear();
    }
    std::ranges::stable_sort(result.preserved_lines, {},
                             &retained_bms_line_t::source_order);
    std::ranges::stable_sort(result.root_unmodeled_lines, {},
                             &retained_bms_line_t::source_order);
    return result;
}

auto active_branch_orders_for_write(const branch_tree_analysis_t& tree,
                                    const chart_document_t& chart,
                                    const bms_write_options_t& options)
    -> std::optional<std::set<std::size_t>> {
    if (!tree.has_branches || options.branch_policy != bms_branch_policy_t::preserve_tree) {
        return std::nullopt;
    }
    const auto projection =
        bms_branch_view_result_t::from(*chart.bms_control_tree, chart.active_branch_selection);
    if (!projection) {
        return std::nullopt;
    }
    return std::set<std::size_t>(projection.active_statement_source_orders.begin(),
                                 projection.active_statement_source_orders.end());
}

auto effective_measure_length_sources(const branch_tree_analysis_t& tree,
                                      const std::optional<std::set<std::size_t>>& active_orders)
    -> std::map<std::size_t, retained_measure_length_t> {
    auto sources = std::map<std::size_t, retained_measure_length_t>{};
    const auto retain = [&](const source_measure_line_t& line, bool active) {
        if (!active) {
            return;
        }
        const auto parsed = parse_measure_length(line.raw_value);
        if (!parsed) {
            return;
        }
        auto& current = sources[line.measure_index];
        if (current.source_order <= line.source_order) {
            current = {line.source_order, *parsed};
        }
    };
    for (const auto& line : tree.root_measure_ratio_lines) {
        retain(line, true);
    }
    if (active_orders) {
        for (const auto& [order, line] : tree.branch_measure_ratio_lines) {
            retain(line, active_orders->contains(order));
        }
    }
    return sources;
}

auto branch_measure_length_edits(
    const chart_document_t& chart, const branch_tree_analysis_t& tree,
    const std::optional<std::set<std::size_t>>& active_orders,
    const std::shared_ptr<const std::vector<std::byte>>& source_bytes)
    -> std::map<std::size_t, std::string> {
    const auto effective_sources = effective_measure_length_sources(tree, active_orders);
    auto edits = std::map<std::size_t, std::string>{};
    for (const auto measure_index : tree.branch_measure_indices) {
        if (measure_index >= chart.measures.size()) {
            continue;
        }
        const auto projection = std::ranges::find(chart.bms_measure_length_projections,
                                                  measure_index,
                                                  &bms_measure_length_projection_t::measure_index);
        if (projection == chart.bms_measure_length_projections.end()) {
            fail(bms_write_diagnostic_code_t::branch_provenance,
                 "a branch-controlled measure length has no unique import baseline",
                 "$.charts[].measures[" + std::to_string(measure_index) +
                     "].definition.length");
        }
        const auto& current = chart.measures[measure_index].definition.length;
        if (current == projection->imported_length) {
            continue;
        }
        const auto line = tree.branch_measure_ratio_lines.find(projection->source_order);
        const auto effective = effective_sources.find(measure_index);
        if (!active_orders || line == tree.branch_measure_ratio_lines.end() ||
            line->second.measure_index != measure_index ||
            !active_orders->contains(projection->source_order) ||
            effective == effective_sources.end() ||
            effective->second.source_order != projection->source_order ||
            effective->second.length != projection->imported_length || !source_bytes ||
            !is_source_measure_line_current(line->second, *source_bytes)) {
            fail(bms_write_diagnostic_code_t::branch_provenance,
                 "an edited branch-controlled measure length does not map to one unchanged "
                 "active source statement",
                 "$.charts[].measures[" + std::to_string(measure_index) +
                     "].definition.length");
        }
        edits.emplace(projection->source_order,
                      exact_decimal(current.numerator, current.denominator,
                                    "$.charts[].measures[" + std::to_string(measure_index) +
                                        "].definition.length"));
    }
    return edits;
}

// Comments and unknown headers are copied byte for byte, so only single-line
// UTF-8 text is safe to place in the normalized (UTF-8) output.

} // namespace

auto branch_write_state_t::from(const song_document_t& song, const chart_document_t& chart,
                                const bms_write_options_t& options,
                                std::vector<bms_write_diagnostic_t>& diagnostics)
    -> branch_write_state_t {
    auto retained = chart.bms_control_tree ? analyze_branch_tree(*chart.bms_control_tree)
                                          : branch_tree_analysis_t{};
    const auto flatten = options.branch_policy == bms_branch_policy_t::flatten_active;
    if (retained.has_branches && flatten && chart.active_branch_selection.empty()) {
        fail(bms_write_diagnostic_code_t::unsupported_branch_policy,
             "active-projection flattening requires explicit or fixed choices for the retained "
             "branch tree",
             "$.charts[].active_branch_selection");
    }
    if (retained.has_control_flow && flatten) {
        warn(diagnostics, bms_write_diagnostic_code_t::lossy_transform,
             "the active BMS projection is flattened and retained control flow is omitted",
             "$.charts[].bms_control_tree");
    }
    if (!chart.active_branch_selection.empty() && !retained.has_branches) {
        fail(bms_write_diagnostic_code_t::branch_provenance,
             "active branch selections have no retained source tree to preserve",
             "$.charts[].active_branch_selection");
    }
    auto state = branch_write_state_t{};
    // Preserving a program is not a request to freeze ordinary semantic timing.
    // Only actual control flow requires source-attributed timing preservation.
    state.can_project_timing = flatten || !retained.has_control_flow;
    state.retained_tree = retained;
    state.tree = flatten ? branch_tree_analysis_t{} : std::move(retained);
    state.active_orders = active_branch_orders_for_write(state.tree, chart, options);
    state.measure_ratio_edits = branch_measure_length_edits(
        chart, state.tree, state.active_orders, source_provenance_bytes(song, chart));
    if (state.tree.has_branches) {
        warn(diagnostics, bms_write_diagnostic_code_t::lossy_transform,
             "branch content remains source-backed; only uniquely attributable active event and "
             "timing edits are applied in place",
             "$.charts[].bms_control_tree");
    }
    if (std::ranges::any_of(state.tree.root_unmodeled_lines, [](const auto& line) {
            return !can_emit_unmodeled_root_line(line.text);
        })) {
        warn(diagnostics, bms_write_diagnostic_code_t::lossy_transform,
             "unmodeled root-level raw source lines that are not single-line UTF-8 were "
             "omitted from normalized BMS output",
             "$.charts[].bms_control_tree");
    }
    return state;
}

} // namespace wormedit::bms_writer_detail
