#pragma once

#include <wormedit/formats/stepmania.h>

#include <string>
#include <vector>

namespace wormedit::stepmania_detail {

struct stepmania_timing_field_t {
    std::string key, value;
    auto operator==(const stepmania_timing_field_t&) const -> bool = default;
};

// The chart's timing as tag fields, in the order they are written.
auto make_timing_fields(const chart_document_t& chart, const stepmania_write_options_t& options,
                        std::vector<stepmania_write_diagnostic_t>& diagnostics)
    -> std::vector<stepmania_timing_field_t>;

} // namespace wormedit::stepmania_detail
