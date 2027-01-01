#pragma once
#include "bms_writer_branches.h"

namespace wormedit::bms_writer_detail {

struct metadata_labels_t {
    std::string title;
    std::string artist;

    [[nodiscard]] static auto from(const song_metadata_t& song, const chart_metadata_t& chart) -> metadata_labels_t;
};

struct metadata_header_t {
    std::vector<std::string> lines;
    std::map<std::size_t, std::string> branch_edits;

    [[nodiscard]] static auto from(const song_document_t& song, const chart_document_t& chart,
                                   const lane_layout_t& layout, const branch_write_state_t& branches,
                                   const metadata_labels_t& labels, std::vector<bms_write_diagnostic_t>& diagnostics)
        -> metadata_header_t;
};

} // namespace wormedit::bms_writer_detail
