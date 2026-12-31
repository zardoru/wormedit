#include <wormedit/core/bms_program_edit.h>
#include <wormedit/core/metadata_inheritance.h>
#include "bms_native_content_internal.h"
#include <algorithm>
#include <unordered_set>

namespace wormedit {
namespace {
// The project's entries that one program keeps a copy of.
template<class Value>
class program_catalog_t {
  public:
    program_catalog_t(std::vector<Value>& cached, const std::vector<Value>& canonical)
        : cached_(cached), canonical_(document_id_index_t<Value>::from(canonical)) {
        for (auto& value : cached_) {
            known_.insert(value.id.value);
            if (const auto* found = canonical_.find(value.id)) value = *found;
        }
    }
    void include(decltype(Value::id) id) {
        if (!id || !known_.insert(id.value).second) return;
        if (const auto* found = canonical_.find(id)) cached_.push_back(*found);
    }
  private:
    std::vector<Value>& cached_;
    document_id_index_t<Value> canonical_;
    std::unordered_set<std::uint64_t> known_;
};
template<class Value>
void remove_retired_catalog(std::vector<Value>& cached, const std::vector<Value>& before,
    const std::vector<Value>& canonical) {
    if (before == canonical) return;
    const auto old = document_id_index_t<Value>::from(before);
    const auto current = document_id_index_t<Value>::from(canonical);
    std::erase_if(cached, [&](const auto& value) { return old.has_entry(value.id) && !current.has_entry(value.id); });
}
auto has_same_catalogs(const song_document_t& left, const song_document_t& right) -> bool {
    return left.resources == right.resources && left.audio_assets == right.audio_assets &&
        left.visual_assets == right.visual_assets;
}
}

auto bms_prepared_program_t::with_catalog(const song_document_t& song) const -> bms_prepared_program_t {
    auto result = *this;
    program_catalog_t resources(result.resources, song.resources);
    program_catalog_t audio(result.audio_assets, song.audio_assets);
    program_catalog_t visuals(result.visual_assets, song.visual_assets);
    for (const auto& node : program.nodes()) {
        const auto* chart = std::get_if<bms_chart_content_t>(&node.value);
        if (!chart) continue;
        for (const auto& item : chart->items) {
            if (const auto* declaration = std::get_if<bms_resource_declaration_t>(&item.value))
                resources.include(declaration->resource);
            const auto* native = std::get_if<bms_native_content_t>(&item.value);
            if (!native) continue;
            if (const auto id = event_resource(native->payload())) resources.include(*id);
            if (const auto* channel = std::get_if<sound_channel_t>(&native->payload()))
                audio.include(channel->source_clip.source);
        }
    }
    const auto references = metadata_audio_references_t::from(song, settings.overrides);
    for (const auto id : references.value.assets) audio.include(id);
    for (const auto& defaults : sound_layer_defaults) resources.include(defaults.resource);
    for (const auto& resource : result.resources) {
        audio.include(resource.asset);
        visuals.include(resource.asset);
    }
    return result;
}

namespace {
template<class Asset>
void record_asset_resolutions(std::vector<bms_asset_resolution_t>& records,
    const std::vector<Asset>& before, const std::vector<Asset>& after) {
    for (const auto& asset : before) {
        const auto found = std::ranges::find(after, asset.id, &Asset::id);
        if (found == after.end() || found->source_path == asset.source_path) continue;
        const auto record = bms_asset_resolution_t{asset.source_path, found->source_path};
        if (std::ranges::find(records, record) == records.end()) records.push_back(record);
    }
}
}
auto bms_prepared_program_t::with_resolved_catalog(const song_document_t& song) const -> bms_prepared_program_t {
    auto result = with_catalog(song);
    record_asset_resolutions(result.resolved_asset_paths, audio_assets, result.audio_assets);
    record_asset_resolutions(result.resolved_asset_paths, visual_assets, result.visual_assets);
    return result;
}

auto reconcile_bms_program_catalogs(const song_document_t& before_document, song_document_t& document) -> diagnostic_list_t {
    const auto is_catalog_unchanged = has_same_catalogs(before_document, document);
    for (auto& owner : document.prepared_bms_programs) {
        if (!owner) continue;
        // Every commit ends here, so an owner it left alone already agrees with these catalogs.
        if (is_catalog_unchanged && before_document.find_bms_program(owner->difficulty()) == owner.get()) continue;
        auto prepared = owner->prepared().with_catalog(document);
        remove_retired_catalog(prepared.resources, before_document.resources, document.resources);
        remove_retired_catalog(prepared.audio_assets, before_document.audio_assets, document.audio_assets);
        remove_retired_catalog(prepared.visual_assets, before_document.visual_assets, document.visual_assets);
        const auto& before = owner->prepared();
        if (prepared.resources == before.resources && prepared.audio_assets == before.audio_assets &&
            prepared.visual_assets == before.visual_assets) continue;
        auto replacement = bms_program_document_t::from(owner->difficulty(), std::move(prepared), owner->evaluation());
        if (!replacement.value || !replacement.ok()) {
            diagnostic_list_t diagnostics;
            for (const auto& item : replacement.diagnostics)
                diagnostics.push_back(error(diagnostic_code_t::invalid_binding, item.message));
            return diagnostics;
        }
        owner = std::move(*replacement.value);
    }
    return {};
}
} // namespace wormedit
