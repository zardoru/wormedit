#pragma once

#include <wormedit/core/bms_slot.h>
#include <wormedit/formats/bms_writer.h>

#include <map>
#include <set>
#include <span>

namespace wormedit::bms_writer_detail {

struct source_measure_line_t {
    std::size_t source_order{};
    std::size_t measure_index{};
    std::string text;
    std::string raw_value;
    bms_source_span_t source_span;
    bms_line_ending_t line_ending{bms_line_ending_t::none};
};

struct retained_channel_line_t {
    std::size_t source_order{};
    std::size_t measure_index{};
    std::string channel;
    std::string text;
    std::string raw_value;
    bms_source_span_t source_span;
    bms_line_ending_t line_ending{bms_line_ending_t::none};
};

struct retained_timing_declaration_t {
    std::size_t source_order{};
    std::string token;
    std::string raw_value;
    std::string text;
    bms_source_span_t source_span;
    bms_line_ending_t line_ending{bms_line_ending_t::none};
};

struct retained_bms_line_t {
    std::size_t source_order{};
    std::string text;
    auto operator==(const retained_bms_line_t&) const -> bool = default;
};

struct retained_bms_field_t {
    std::string token, value;
    auto operator==(const retained_bms_field_t&) const -> bool = default;
};

struct branch_tree_analysis_t {
    bool has_control_flow{};
    bool has_branches{};
    bool has_branch_timing{};
    bool has_unmodeled_root_statement{};
    // Root comments and unknown headers (source order, exact source text) that no
    // model field owns; normalized output re-emits them verbatim in source order.
    std::vector<retained_bms_line_t> root_unmodeled_lines;
    std::set<std::size_t> branch_source_orders;
    std::set<std::size_t> root_source_orders;
    std::set<std::size_t> retained_timing_source_orders;
    std::set<std::size_t> branch_measure_indices;
    std::set<std::pair<std::string, bms_slot_t>> branch_resource_ids;
    std::map<std::size_t, retained_bms_field_t> metadata_fields;
    std::map<std::size_t, retained_bms_field_t> branch_metadata_fields;
    std::map<std::size_t, retained_bms_field_t> branch_resource_fields;
    std::map<std::size_t, std::string> branch_resource_source_lines;
    std::map<std::size_t, retained_channel_line_t> branch_channel_lines;
    std::map<std::size_t, retained_timing_declaration_t> timing_declarations;
    std::map<std::size_t, source_measure_line_t> branch_measure_ratio_lines;
    std::map<std::size_t, source_measure_line_t> branch_direct_bpm_lines;
    std::vector<source_measure_line_t> root_measure_ratio_lines;
    std::vector<source_measure_line_t> root_direct_bpm_lines;
    std::vector<retained_bms_line_t> root_timing_lines;
    std::vector<retained_bms_line_t> preserved_lines;
    std::optional<std::size_t> branch_source_begin;
    std::optional<std::size_t> branch_source_end;
};

struct branch_write_state_t {
    branch_tree_analysis_t retained_tree;
    branch_tree_analysis_t tree;
    bool can_project_timing{};
    std::optional<std::set<std::size_t>> active_orders;
    std::map<std::size_t, std::string> measure_ratio_edits;

    [[nodiscard]] static auto from(const song_document_t& song, const chart_document_t& chart,
                                   const bms_write_options_t& options,
                                   std::vector<bms_write_diagnostic_t>& diagnostics) -> branch_write_state_t;
};

auto is_safe_metadata_token(std::string_view token) -> bool;
auto trim_ascii_whitespace(std::string_view text) -> std::string_view;
auto source_provenance_bytes(const song_document_t& song, const chart_document_t& chart)
    -> std::shared_ptr<const std::vector<std::byte>>;
auto is_source_measure_line_current(const source_measure_line_t& source,
                                       std::span<const std::byte> original_bytes) -> bool;
auto is_measure_length_command(std::string_view token) -> std::optional<std::size_t>;
auto can_emit_unmodeled_root_line(const std::string& text) -> bool;
auto has_bms_source_provenance(const source_provenance_t& provenance) -> bool;
auto is_branch_source(const branch_tree_analysis_t& tree,
                     const source_provenance_t& provenance) -> bool;

} // namespace wormedit::bms_writer_detail
