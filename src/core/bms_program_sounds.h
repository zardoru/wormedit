#pragma once
#include <wormedit/core/bms_program_edit.h>
#include <wormedit/core/resource_assignment.h>

#include <set>

namespace wormedit {

// How many notes, BGM events and pictures of a program use each resource, in all of its branches.
// A resource that is only declared, or only has layers, is not used.
[[nodiscard]] auto count_program_uses(const bms_program_t& program) -> resource_reference_counts_t;

// The sounds that notes play, in all branches.
[[nodiscard]] auto sounds_of_notes(const bms_program_document_t& program) -> std::set<resource_id_t>;

// The same program without some resources: their declarations and layers, and the BGM events that
// play them. No note may play them.
[[nodiscard]] auto without_resources(const bms_program_document_t& program, const std::set<resource_id_t>& resources)
    -> result_t<std::shared_ptr<const bms_program_document_t>, std::string>;

} // namespace wormedit
