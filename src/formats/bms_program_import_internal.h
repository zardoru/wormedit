#pragma once
#include <wormedit/formats/bms.h>

namespace wormedit {
// Read-only decoder for proving legacy native migrations; never a public editor owner.
auto parse_bms_legacy_witness(std::span<const std::byte> bytes, bms_parse_options_t options = {})
    -> bms_parse_outcome_t;
auto materialize_bms_legacy_witness(bms_parse_outcome_t source, const bms_parse_options_t& options,
    id_allocator_t ids) -> bms_parse_outcome_t;
// Shared legacy source decoder seam. T-744 removes the legacy document adapter;
// lexical, codec and numeric policies remain shared by scoped import.
auto parse_bms_source(std::span<const std::byte> bytes, const bms_parse_options_t& options,
    id_allocator_t& ids) -> bms_parse_outcome_t;
auto prepare_bms_program_from_source(const bms_parse_outcome_t& source, std::span<const std::byte> bytes,
    const bms_parse_options_t& options, bms_program_limits_t limits, id_allocator_t ids)
    -> bms_program_import_outcome_t;
auto ensure_bms_source_measure(chart_document_t& chart, std::size_t index,
    id_allocator_t& ids) -> measure_chunk_t&;
struct bms_measure_channel_t {
    std::size_t measure{};
    std::string channel;

    auto operator==(const bms_measure_channel_t&) const -> bool = default;
    [[nodiscard]] static auto from(std::string_view token) -> std::optional<bms_measure_channel_t>;
};

struct bms_source_statement_t {
    std::string token;
    std::string value;
    char separator{};
    std::optional<bms_measure_channel_t> measure_channel;
    [[nodiscard]] static auto from(const bms_control_node_t& node) -> bms_source_statement_t;
    [[nodiscard]] static auto from(std::string_view line) -> bms_source_statement_t;
    [[nodiscard]] auto positive_number() const -> std::optional<signed_rational_t>;
    // A tempo may be negative, never zero.
    [[nodiscard]] auto tempo() const -> std::optional<signed_rational_t>;
    [[nodiscard]] auto measure_length() const -> std::optional<rational_t>;
    [[nodiscard]] auto is_control() const -> bool;
    [[nodiscard]] auto is_playable() const -> bool;
    [[nodiscard]] auto is_builtin_channel() const -> bool;
    [[nodiscard]] auto bga_kind() const -> std::optional<visual_event_kind_t>;
};
} // namespace wormedit
