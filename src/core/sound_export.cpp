#include <wormedit/core/sound_export.h>

#include "bms_program_sounds.h"
#include <wormedit/core/metadata_inheritance.h>
#include <wormedit/core/resource_assignment.h>

#include <algorithm>
#include <set>
#include <utility>

namespace wormedit {
namespace {

using sounds_t = std::set<resource_id_t>;

// The audio that a chart names in its metadata, such as its preview.
auto metadata_audio(const song_document_t& song) -> std::set<asset_id_t> {
    std::set<asset_id_t> result;
    const auto include = [&](const metadata_overrides_t& overrides) {
        const auto references = metadata_audio_references_t::from(song, overrides);
        result.insert(references.value.assets.begin(), references.value.assets.end());
    };
    for (const auto& chart : song.charts) include(chart.metadata.overrides);
    for (const auto& program : song.prepared_bms_programs) include(program->prepared().settings.overrides);
    return result;
}

struct kept_back_t {
    sounds_t local;   // not exported, unless a note plays it
    sounds_t unplayed; // a slice or a sliced recording that nothing plays

    [[nodiscard]] static auto from(const song_document_t& song) -> kept_back_t {
        std::set<std::filesystem::path> sliced_files;
        for (const auto& asset : song.audio_assets)
            if (asset.part) sliced_files.insert(asset.part->file);
        const auto uses = count_resource_references(song);
        const auto named = metadata_audio(song);
        kept_back_t result;
        for (const auto& resource : song.resources) {
            const auto* asset = song.find_audio_asset(resource.asset);
            if (!asset || resource.has_role(resource_role_t::music) || named.contains(asset->id)) continue;
            const auto count = uses.find(resource.id.value);
            const bool is_played = count != uses.end() && count->second != 0;
            if (!is_played && sliced_files.contains(asset->file_path())) result.unplayed.insert(resource.id);
            else if (!resource.is_exported) result.local.insert(resource.id);
        }
        return result;
    }
    // What a chart leaves out when its notes play `notes`.
    [[nodiscard]] auto without(const sounds_t& notes) const -> sounds_t {
        auto result = unplayed;
        std::ranges::set_difference(local, notes, std::inserter(result, result.end()));
        return result;
    }
};

auto sounds_of_notes(const chart_document_t& chart) -> sounds_t {
    sounds_t result;
    for (const auto& measure : chart.measures)
        for (const auto& note : measure.notes)
            if (note.sound) result.insert(*note.sound);
    return result;
}

void remove_sounds(chart_document_t& chart, const song_document_t& song, const sounds_t& sounds) {
    const auto is_removed = [&](resource_id_t sound) { return sounds.contains(sound); };
    for (auto& measure : chart.measures)
        std::erase_if(measure.bgm_events, [&](const auto& event) { return event.sound && is_removed(*event.sound); });
    std::erase_if(chart.sound_layer_defaults, [&](const auto& entry) { return is_removed(entry.resource); });
    std::set<asset_id_t> assets;
    for (const auto& resource : song.resources)
        if (is_removed(resource.id)) assets.insert(resource.asset);
    std::erase_if(chart.sound_channels, [&](const auto& channel) {
        if (!assets.contains(channel.source_clip.source)) return false;
        for (auto& lane : chart.bgm_source_lanes)
            if (lane.stem_channel == channel.id) lane.stem_channel.reset();
        return true;
    });
}

// Removes the sounds that no chart kept, and the files that only they would write.
void remove_from_catalog(song_document_t& song, const sounds_t& sounds) {
    std::set<asset_id_t> assets;
    for (const auto& resource : song.resources)
        if (sounds.contains(resource.id)) assets.insert(resource.asset);
    std::erase_if(song.resources, [&](const auto& resource) { return sounds.contains(resource.id); });
    for (const auto& resource : song.resources) assets.erase(resource.asset);
    std::erase_if(song.audio_assets, [&](const auto& asset) { return asset.part && assets.contains(asset.id); });
    std::erase_if(song.sound_groups, [&](const auto& group) {
        return !std::ranges::contains(song.resources, std::optional{group.id}, &resource_entry_t::sound_group);
    });
}

} // namespace

auto song_for_export(song_document_t song) -> result_t<song_document_t, std::string> {
    const auto kept_back = kept_back_t::from(song);
    if (kept_back.local.empty() && kept_back.unplayed.empty()) return song;
    const auto original = song;
    auto removed = kept_back.without({});
    for (auto& chart : song.charts) {
        const auto notes = sounds_of_notes(chart);
        remove_sounds(chart, original, kept_back.without(notes));
        std::erase_if(removed, [&](resource_id_t sound) { return notes.contains(sound); });
    }
    for (auto& program : song.prepared_bms_programs) {
        const auto notes = sounds_of_notes(*program);
        auto exported = without_resources(*program, kept_back.without(notes));
        if (!exported) return std::unexpected(std::move(exported.error()));
        program = std::move(*exported);
        std::erase_if(removed, [&](resource_id_t sound) { return notes.contains(sound); });
    }
    remove_from_catalog(song, removed);
    if (const auto diagnostics = reconcile_bms_program_catalogs(original, song); !diagnostics.empty())
        return std::unexpected(diagnostics.front().message);
    return song;
}

} // namespace wormedit
