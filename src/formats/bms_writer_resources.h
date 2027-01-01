#pragma once
#include "bms_writer_branches.h"

namespace wormedit::bms_writer_detail {

struct resource_declaration_t {
    std::string name_space;
    const resource_entry_t* resource{};
    bool branch_scoped{};
};

using resource_slots_t = std::map<std::uint64_t, bms_slot_t>;

struct resource_export_state_t {
    resource_slots_t audio_ids;
    resource_slots_t visual_ids;
    std::set<std::uint64_t> branch_resource_ids;
    std::map<std::size_t, std::string> branch_resource_edits;
    std::vector<resource_declaration_t> declarations;

    [[nodiscard]] static auto from(const song_document_t& song, const chart_document_t& chart,
                                   const branch_tree_analysis_t& tree,
                                   std::vector<bms_write_diagnostic_t>& diagnostics) -> resource_export_state_t;
    void append_declarations(std::vector<std::string>& output) const;
};

auto bms_identity(const resource_entry_t& resource, std::string_view name_space)
    -> std::optional<bms_slot_t>;

} // namespace wormedit::bms_writer_detail
