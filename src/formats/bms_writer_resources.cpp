#include "bms_writer_resources.h"
#include "bms_writer_internal.h"
#include "../core/text_util.h"
#include <wormedit/core/resource_assignment.h>
#include <algorithm>
#include <utility>

namespace wormedit::bms_writer_detail {

using text_util::is_valid_utf8;

auto bms_identity(const resource_entry_t& resource, std::string_view name_space)
    -> std::optional<bms_slot_t> {
    const auto identity =
        std::ranges::find_if(resource.target_identities, [&](const auto& candidate) {
            return candidate.family == format_family_t::bms &&
                   candidate.namespace_name == name_space;
        });
    if (identity == resource.target_identities.end()) return std::nullopt;
    const auto slot = bms_slot_t::from(identity->identifier);
    if (!slot || slot->is_zero()) return std::nullopt;
    return slot;
}

namespace {

auto resource_namespace(const song_document_t& song, const resource_entry_t& resource)
    -> std::pair<std::string, bool> {
    const auto audio = song.find_audio_asset(resource.asset);
    const auto visual = std::ranges::find(song.visual_assets, resource.asset, &visual_asset_t::id);
    const bool is_audio = audio != nullptr;
    const bool is_visual = visual != song.visual_assets.end();
    if (is_audio == is_visual || resource.missing)
        fail(bms_write_diagnostic_code_t::unresolved_resource,
             "resource must refer to exactly one available audio or visual asset", "$.resources[]");
    if (resource.name.empty() || has_line_break_or_nul(resource.name) ||
        has_edge_whitespace(resource.name) || !is_valid_utf8(resource.name))
        fail(bms_write_diagnostic_code_t::unresolved_resource,
             "resource path must be a valid UTF-8 single-line value without edge whitespace",
             "$.resources[].name");
    return {is_audio ? "WAV" : "BMP", is_audio};
}

void retain_branch_resource(const resource_entry_t& resource, std::string_view name_space,
                            const std::optional<bms_slot_t>& identifier,
                            const branch_tree_analysis_t& tree,
                            std::map<std::string, std::set<bms_slot_t>>& assigned_ids,
                            std::map<std::size_t, std::string>& edits) {
    const auto retained = tree.branch_resource_fields.find(resource.provenance.source_order);
    const auto line = tree.branch_resource_source_lines.find(resource.provenance.source_order);
    const auto token = identifier ? std::string(name_space) + identifier->to_text() : std::string{};
    if (!identifier || retained == tree.branch_resource_fields.end() ||
        line == tree.branch_resource_source_lines.end() || retained->second.token != token ||
        text_util::ascii_upper(resource.provenance.source_field) != token ||
        resource.provenance.source_spelling != line->second ||
        !tree.branch_resource_ids.contains({std::string(name_space), *identifier}) ||
        assigned_ids[std::string(name_space)].contains(*identifier))
        fail(bms_write_diagnostic_code_t::branch_provenance,
             "branch resources must retain one matching source statement, namespace, and identifier",
             "$.resources[].target_identities");
    if (resource.name != trim_ascii_whitespace(retained->second.value))
        edits.emplace(resource.provenance.source_order, resource.name);
}

// Slot bookkeeping for one export: identifiers already declared, the identifiers that declared
// resources carry from their source (kept free for them), and the next free slot to try.
struct resource_id_allocator_t {
    std::map<std::string, std::size_t> next_ids{{"WAV", 1}, {"BMP", 1}};
    std::map<std::string, std::set<bms_slot_t>> assigned_ids;
    std::map<std::string, std::set<bms_slot_t>> reserved_ids;

    [[nodiscard]] auto is_free(const std::string& name_space, bms_slot_t identifier,
                               const branch_tree_analysis_t& tree) const -> bool {
        const auto taken = [&](const auto& ids) {
            const auto found = ids.find(name_space);
            return found != ids.end() && found->second.contains(identifier);
        };
        return !taken(assigned_ids) && !taken(reserved_ids) &&
               !tree.branch_resource_ids.contains({name_space, identifier});
    }
};

auto allocate_resource_identifier(const resource_entry_t& resource, std::string_view name_space,
                                  const branch_tree_analysis_t& tree,
                                  resource_id_allocator_t& allocator,
                                  std::vector<bms_write_diagnostic_t>& diagnostics)
    -> bms_slot_t {
    const std::string space(name_space);
    auto identifier = bms_identity(resource, name_space);
    if (identifier && !allocator.assigned_ids[space].contains(*identifier) &&
        !tree.branch_resource_ids.contains({space, *identifier}))
        return *identifier;
    const bool had_identifier = identifier.has_value();
    auto& next = allocator.next_ids[space];
    while (next < bms_slot_count && !allocator.is_free(space, *bms_slot_t::from(next), tree)) ++next;
    if (next >= bms_slot_count)
        fail(bms_write_diagnostic_code_t::resource_limit,
             "BMS resource namespace exceeds 1295 nonzero two-digit identifiers", "$.resources");
    const auto allocated = *bms_slot_t::from(next++);
    if (had_identifier)
        warn(diagnostics, bms_write_diagnostic_code_t::lossy_transform,
             "colliding BMS resource identifier was reassigned deterministically",
             "$.resources[].target_identities");
    return allocated;
}

// Charts of one song share its catalog, but each file declares only what its own chart uses, so
// a sound another chart plays takes no slot here. Branch programs keep every declaration: their
// retained source lines may name resources that the active projection does not.
auto declared_resource_filter(const song_document_t& song, const chart_document_t& chart,
                              const branch_tree_analysis_t& tree)
    -> std::optional<resource_reference_counts_t> {
    if (song.charts.size() <= 1 || tree.has_control_flow) return std::nullopt;
    auto used = count_chart_resource_references(chart);
    for (const auto& resource : song.resources)
        if (std::ranges::find(resource.roles, resource_role_t::music) != resource.roles.end())
            ++used[resource.id.value];
    return used;
}

auto is_declared_resource(const resource_entry_t& resource,
                          const std::optional<resource_reference_counts_t>& used,
                          const branch_tree_analysis_t& tree) -> bool {
    return !used || is_branch_source(tree, resource.provenance) || used->contains(resource.id.value);
}

// Identifiers that declared resources bring from their source stay theirs, so a resource
// without one never takes a slot that a later one in the catalog needs to keep.
auto reserve_source_identifiers(const song_document_t& song,
                                const std::optional<resource_reference_counts_t>& used,
                                const branch_tree_analysis_t& tree)
    -> std::map<std::string, std::set<bms_slot_t>> {
    std::map<std::string, std::set<bms_slot_t>> reserved;
    for (const auto& resource : song.resources) {
        if (!is_declared_resource(resource, used, tree)) continue;
        const auto [name_space, is_audio] = resource_namespace(song, resource);
        if (const auto identifier = bms_identity(resource, name_space))
            reserved[name_space].insert(*identifier);
    }
    return reserved;
}

} // namespace

auto resource_export_state_t::from(const song_document_t& song, const chart_document_t& chart,
                      const branch_tree_analysis_t& tree,
                      std::vector<bms_write_diagnostic_t>& diagnostics) -> resource_export_state_t {
    resource_export_state_t state;
    const auto used = declared_resource_filter(song, chart, tree);
    resource_id_allocator_t allocator{.reserved_ids = reserve_source_identifiers(song, used, tree)};
    state.declarations.reserve(song.resources.size());
    for (const auto& resource : song.resources) {
        if (!is_declared_resource(resource, used, tree)) continue;
        const bool branch_scoped = is_branch_source(tree, resource.provenance);
        const auto [name_space, is_audio] = resource_namespace(song, resource);
        auto identifier = bms_identity(resource, name_space);
        if (branch_scoped)
            retain_branch_resource(resource, name_space, identifier, tree, allocator.assigned_ids,
                                  state.branch_resource_edits);
        else
            identifier = allocate_resource_identifier(resource, name_space, tree, allocator,
                                                       diagnostics);
        allocator.assigned_ids[name_space].insert(*identifier);
        if (is_audio) state.audio_ids.emplace(resource.id.value, *identifier);
        else state.visual_ids.emplace(resource.id.value, *identifier);
        if (branch_scoped) state.branch_resource_ids.insert(resource.id.value);
        state.declarations.push_back({name_space, &resource, branch_scoped});
    }
    return state;
}

void resource_export_state_t::append_declarations(std::vector<std::string>& output) const {
    for (const auto& declaration : declarations) {
        if (declaration.branch_scoped) continue;
        const auto& ids = declaration.name_space == "WAV" ? audio_ids : visual_ids;
        const auto identity = ids.find(declaration.resource->id.value);
        if (identity != ids.end())
            output.emplace_back("#" + declaration.name_space + identity->second.to_text() + " " +
                                declaration.resource->name);
    }
}

} // namespace wormedit::bms_writer_detail
