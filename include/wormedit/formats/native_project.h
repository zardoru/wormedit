#pragma once

#include <wormedit/core/document.h>

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace wormedit {
struct document_history_t;

enum class native_project_diagnostic_code_t {
    malformed_json,
    unsupported_version,
    resource_limit,
    invalid_document,
    serialization_failure,
};

using native_project_diagnostic_t =
    format_diagnostic_t<native_project_diagnostic_code_t, std::string>;

struct native_project_limits_t {
    static constexpr std::size_t default_source_bytes = 1536U * 1024U * 1024U;
    // Everything but the large arrays is held as JSON while a project is read or replayed, at
    // about 100 bytes a value: a million SV changes, or half a million generated notes.
    static constexpr std::size_t maximum_materialized_json_nodes = 16'000'000;

    std::size_t maximum_source_bytes{default_source_bytes};
    std::size_t maximum_json_nodes{110'000'000};
    std::size_t maximum_nesting_depth{128};
    auto operator==(const native_project_limits_t&) const -> bool = default;
};

using native_project_write_outcome_t = attempt_t<std::string, std::vector<native_project_diagnostic_t>>;

using native_project_parse_outcome_t = attempt_t<song_document_t, std::vector<native_project_diagnostic_t>>;

// The codec is independent of project packaging and filesystem publication. It
// emits one deterministic, versioned, compact UTF-8 JSON payload containing the complete
// editable song document, including scoped BMS programs and read-only source provenance.
[[nodiscard]] auto write_native_project(const song_document_t& song,
                                        native_project_limits_t limits = {})
    -> native_project_write_outcome_t;

// Parsing is all-or-error: bounded JSON is decoded into a temporary document,
// enum domains and the complete document graph are validated, and only then is
// legacy BMS ownership migrates atomically before the document enters the result.
[[nodiscard]] auto parse_native_project(std::string_view bytes, native_project_limits_t limits = {})
    -> native_project_parse_outcome_t;

// One-way legacy BMS migration returns a detached proposal;
// unsupported or unprovable legacy state leaves the complete original untouched.
[[nodiscard]] auto prepare_native_bms_migration(const song_document_t& document,
    chart_id_t chart, native_project_limits_t limits = {}) -> native_project_parse_outcome_t;
[[nodiscard]] auto prepare_native_bms_migration(document_history_t& history,
    chart_id_t chart, native_project_limits_t limits = {}) -> native_project_parse_outcome_t;

} // namespace wormedit
