#pragma once

#include <wormedit/formats/stepmania.h>

#include <cstddef>
#include <memory>
#include <vector>

namespace wormedit {
namespace format_detail { struct id_source_t; }
}

namespace wormedit::stepmania_detail {

struct keysound_context_t;

// What every chart of one source shares while it is read.
struct stepmania_parse_state_t {
    const stepmania_parse_options_t& options;
    format_detail::id_source_t& ids;
    std::size_t& total_events;
    keysound_context_t& keysounds;
    std::vector<stepmania_parse_diagnostic_t>& diagnostics;
    const stepmania_profile_t& profile;
    const std::shared_ptr<const std::vector<std::byte>>& source_bytes;
};

} // namespace wormedit::stepmania_detail
