#pragma once

#include <wormedit/formats/bmson.h>
#include <wormedit/formats/bms.h>
#include <wormedit/formats/conversion.h>
#include <wormedit/formats/text_source_location.h>

#include <cstddef>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace wormedit {

inline void add_conversion_diagnostic(conversion_outcome_t& result, diagnostic_severity_t severity,
                                      conversion_diagnostic_code_t code, conversion_stage_t stage,
                                      format_family_t target, std::optional<chart_id_t> chart,
                                      std::string message, std::string path = {}, bool loss = false) {
    result.diagnostics.push_back({severity, code, stage, target, chart, loss, std::move(message),
                                  std::move(path), {}, {}});
}

// Where a target diagnostic points, in the terms a conversion record keeps: a textual path for
// JSON and writer locations, and the one-based source line for line-based formats.
struct target_diagnostic_location_t {
    std::string path;
    std::optional<std::size_t> source_line;

    auto operator==(const target_diagnostic_location_t&) const -> bool = default;
};

inline auto target_location_of(const std::string& path) -> target_diagnostic_location_t {
    return {.path = path};
}

inline auto target_location_of(const bms_source_location_t& location)
    -> target_diagnostic_location_t {
    return {.source_line = location.line == 0 ? std::nullopt : std::optional{location.line}};
}

inline auto target_location_of(const text_source_location_t& location)
    -> target_diagnostic_location_t {
    return {.source_line = location.source_order == 0 ? std::nullopt
                                                      : std::optional{location.source_order}};
}

inline auto target_location_of(const bmson_source_location_t& location)
    -> target_diagnostic_location_t {
    return {.path = location.json_path};
}

// Which conversion stage and code a target's diagnostics are recorded under.
struct target_diagnostic_route_t {
    conversion_stage_t stage;
    conversion_diagnostic_code_t code;
};

inline constexpr target_diagnostic_route_t serialize_route{
    conversion_stage_t::serialize, conversion_diagnostic_code_t::target_diagnostic};
// A parse failure while validating reimport is the reimport failure the conversion layer records.
inline constexpr target_diagnostic_route_t reimport_route{
    conversion_stage_t::reimport, conversion_diagnostic_code_t::reimport_failed};

template <typename Diagnostic>
void append_routed_diagnostics(conversion_outcome_t& result,
                               const std::vector<Diagnostic>& diagnostics,
                               target_diagnostic_route_t route, format_family_t target,
                               std::optional<chart_id_t> chart, loss_policy_t loss_policy) {
    for (const auto& diagnostic : diagnostics) {
        const bool loss = diagnostic.severity == diagnostic_severity_t::warning;
        auto severity = diagnostic.severity;
        if (loss && loss_policy == loss_policy_t::allow)
            severity = diagnostic_severity_t::info;
        auto location = target_location_of(diagnostic.location);
        add_conversion_diagnostic(result, severity, route.code, route.stage, target, chart,
                                  diagnostic.message, std::move(location.path), loss);
        result.diagnostics.back().source_line = location.source_line;
    }
}

} // namespace wormedit
