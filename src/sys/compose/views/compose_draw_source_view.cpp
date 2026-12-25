#include "sys/project/workspace_view.h"
#include "ui/frontend/compose_sounds_view.h"
#include "core/text_util.h"
#include "ui/compose_draw_source_labels.h"
#include "sys/compose/actions/compose_area_actions.h"
#include "sys/compose/actions/compose_note_to_bgm.h"
#include "sys/compose/views/compose_resource_presenter.h"
#include "sys/compose/compose_sound_selection.h"
#include "sys/resources/bms_catalog_bindings.h"
#include "sys/compose/views/compose_view.h"
#include "sys/app/frame_timing.h"
#include "sys/compose/views/recipe_form.h"
#include "ui/nuklear/render/arrow_glyph.h"
#include <wormedit/core/dead_span_rules.h>
#include <wormedit/core/sv_recipe.h>

#include <wormedit/core/editor_scene.h>
#include <wormedit/core/lane_profile_switch.h>
#include <wormedit/core/lane_profiles.h>
#include <wormedit/core/measure_editor.h>
#include <wormedit/core/rational.h>
#include <wormedit/core/semantic_layer_editor.h>
#include <wormedit/core/snap.h>
#include <wormedit/core/sound_pieces.h>
#include <wormedit/core/timing.h>
#include <wormedit/core/virtual_canvas.h>

#include <SDL3/SDL_scancode.h>

#include <algorithm>
#include <limits>
#include <functional>
#include <array>
#include <atomic>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <iterator>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>
#include "ui/frontend/compose_bga_catalog_view.h"

namespace wormedit::sys {
void build_draw_stem_sources(const wormedit::song_document_t& document,
                             const wormedit::chart_document_t& chart,
                             compose_scene_cache_t::draw_stem_source_data_t& sources) {
    sources = {};
    sources.is_bmson = chart.source_family == wormedit::format_family_t::bmson;
    for (std::size_t index = 0; index < document.resources.size(); ++index) {
        sources.resource_indices.emplace(document.resources[index].id.value, index);
        if (document.resources[index].sound_kind == wormedit::sound_kind_t::stem)
            sources.explicit_stem_resources.emplace(document.resources[index].id.value, index);
    }
    std::unordered_map<std::uint64_t, std::size_t> channel_lanes;
    for (std::size_t index = 0; index < chart.bgm_source_lanes.size(); ++index) {
        const auto& lane = chart.bgm_source_lanes[index];
        if (lane.stem_channel)
            channel_lanes.emplace(lane.stem_channel->value, index);
    }
    for (const auto& channel : chart.sound_channels)
        if (channel_lanes.contains(channel.id.value))
            sources.channel_continues.emplace(
                channel.id.value, std::ranges::any_of(channel.events, [](const auto& event) {
                    return event.continuation;
                }));
    for (const auto& binding : wormedit::bmson_channel_resource_bindings(document, chart.id)) {
        if (!binding.channel || binding.ambiguous)
            continue;
        const auto lane = channel_lanes.find(binding.channel->value);
        if (lane != channel_lanes.end())
            sources.resource_lanes.emplace(binding.resource.value, lane->second);
    }
}

void prepare_draw_stem_sources(compose_scene_cache_t& cache,
                               const wormedit::song_document_t& document,
                               const wormedit::chart_document_t& chart) {
    static_cast<void>(cache.stems.draw_stem_sources.get_or_build(
        std::tuple{&document, &chart, document.revision},
        std::bind_front(build_draw_stem_sources, std::cref(document), std::cref(chart))));
}


// "0A kick.wav", or the name alone while the chart has no BMS ID for it.
auto bounded_draw_source_label(const wormedit::resource_entry_t& resource, const bms_catalog_bindings_t& bindings)
    -> std::string {
    auto text = resource.name.empty() ? std::string{"unnamed source"} : resource.name;
    const auto identities = bindings.identities(resource);
    const auto identity = std::ranges::find(identities, wormedit::format_family_t::bms,
                                            &wormedit::target_resource_identity_t::family);
    if (identity != identities.end() && !identity->identifier.empty()) text = identity->identifier + " " + text;
    constexpr std::size_t limit = 512;
    if (text.size() <= limit)
        return text;
    text.resize(wormedit::text_util::truncate_utf8(text, limit - 3).size());
    text += "…";
    return text;
}

auto compose_scene_cache_t::draw_stem_source_data_t::label_t::from(
    const draw_stem_source_data_t& source, const wormedit::song_document_t& document,
    const wormedit::chart_document_t& chart, ui::draw_source_t draw_source) -> label_t {
    const auto found = source.resource_indices.find(draw_source.id.value);
    const bool missing = !draw_source.is_none() && found == source.resource_indices.end();
    label_t label{.text = draw_source.is_none() ? ui::no_draw_sound_resource_label : missing ? "missing source"
                              : bounded_draw_source_label(document.resources[found->second], bms_catalog_bindings_t{document, &chart}),
                  .is_missing = missing};
    if (!draw_source.is_sound() || missing) return label;
    const auto& sound = document.resources[found->second];
    if (source.resource_lanes.contains(sound.id.value))
        label.piece_count = sound.cut_frames.empty() ? 0 : sound.cut_frames.size() + 1;
    else if (!source.is_bmson) label.piece_count = wormedit::find_sound_pieces(document, sound.id).size();
    return label;
}

void populate_draw_source_label(frontend_workspace_view_t& flattened, compose_scene_cache_t& cache,
                                const wormedit::song_document_t& document, const wormedit::chart_document_t& chart) {
    auto& view = flattened.view.compose;
    const auto& source = cache.stems.draw_stem_sources.value();
    const auto& label = source.label.get_or_build(view.draw_source,
        [&source, &document, &chart, &view] {
            return compose_scene_cache_t::draw_stem_source_data_t::label_t::from(
                source, document, chart, view.draw_source);
        });
    view.draw_source_label = view.draw_source.is_none() ? ui::no_draw_sound_resource_label
                             : label.is_missing ? "missing source"
                             : label.text;
    view.draw_source_missing = label.is_missing;
    view.draw_source_piece_count = label.piece_count;
    if (label.is_missing) {
        view.sounds->draw_sound_resource.reset();
        view.bga_catalog->draw_bga_resource.reset();
    }
}

// Draw on a BGM lane needs a resource, independently of armed note hitsounds.
// BMSON lanes use stem and packed-column drawing, which have their own source
// tooltips.
void populate_bgm_draw_hint(wormedit::ui::compose_view_t& view, const wormedit::chart_document_t& chart) {
    if (!view.draw_source.is_none() || chart.bgm_source_lanes.empty() ||
        chart.source_family == wormedit::format_family_t::bmson)
        return;
    view.draw_source_label = ui::no_draw_bgm_resource_hint;
}

auto retained_bmson_source_geometry(const wormedit::document_history_t& history,
    const compose_scene_cache_t& cache, const wormedit::chart_document_t& chart,
    wormedit::asset_id_t asset) -> std::optional<wormedit::bmson_source_geometry_t> {
    const auto& index = cache.stems.stem_index;
    if (!cache.is_scene_key_current(history.document, chart, compose_scene_key_policy_t::stem_geometry)) return std::nullopt;
    const auto binding = std::ranges::find(index.key()->bindings, asset,
        &wormedit::audio::decoded_source_binding_t::asset);
    if (binding == index.key()->bindings.end() || !binding->source_sample_rate || !binding->source_frame_count)
        return std::nullopt;
    return wormedit::bmson_source_geometry_t{asset, binding->source_sample_rate, *binding->source_frame_count};
}


auto compose_sound_is_stem(const compose_scene_cache_t& cache, std::uint64_t resource) -> bool {
    return cache.stems.draw_stem_sources.value().resource_lanes.contains(resource) ||
           cache.stems.draw_stem_sources.value().explicit_stem_resources.contains(resource);
}

auto compose_sound_missing(const compose_scene_cache_t& cache,
                           const wormedit::song_document_t& document, std::uint64_t resource)
    -> bool {
    const auto found = cache.stems.draw_stem_sources.value().resource_indices.find(resource);
    return found == cache.stems.draw_stem_sources.value().resource_indices.end() ||
           document.resources[found->second].missing;
}

void populate_note_stem_sources(frontend_workspace_view_t& flattened,
                                const compose_scene_cache_t& cache,
                                const wormedit::song_document_t& document) {
    for (auto& note : flattened.view.compose.note_endpoints) {
        note.sound_is_stem = compose_sound_is_stem(cache, note.sound_resource_id.value);
        note.sound_missing = compose_sound_missing(cache, document, note.sound_resource_id.value);
    }
    for (auto& event : flattened.view.compose.bgm_events)
        event.armable_stem = event.has_sound && compose_sound_is_stem(cache, event.sound_id.value) &&
                             !compose_sound_missing(cache, document, event.sound_id.value);
}

void populate_draw_stem_sources(frontend_workspace_view_t& flattened, compose_scene_cache_t& cache,
                                const wormedit::song_document_t& document,
                                const wormedit::chart_document_t& chart) {
    prepare_draw_stem_sources(cache, document, chart);
    auto& view = flattened.view.compose;
    view.draw_source_is_stem = false;
    view.draw_source_stem_lane_id.value = 0;
    view.draw_source_stem_lane_name = "";
    for (auto& row : view.sounds->keysounds) {
        row.stem_source_lane_id = {};
        row.stem_lane_name.clear();
        const auto found = cache.stems.draw_stem_sources.value().resource_lanes.find(row.resource_id.value);
        if (found == cache.stems.draw_stem_sources.value().resource_lanes.end())
            continue;
        const auto& lane = chart.bgm_source_lanes[found->second];
        row.stem_source_lane_id = lane.id;
        row.stem_lane_name = lane.name;
        if (view.draw_source.is_sound() && view.draw_source.id == row.resource_id) {
            view.draw_source_is_stem = true;
            view.draw_source_stem_lane_id.value = row.stem_source_lane_id.value;
            view.draw_source_stem_lane_name = lane.name;
        }
    }
    if (!view.draw_source.is_sound() || view.draw_source_is_stem)
        return;
    const auto found = cache.stems.draw_stem_sources.value().resource_lanes.find(view.draw_source.id.value);
    if (found != cache.stems.draw_stem_sources.value().resource_lanes.end()) {
        const auto& lane = chart.bgm_source_lanes[found->second];
        view.draw_source_is_stem = true;
        view.draw_source_stem_lane_id.value = lane.id.value;
        view.draw_source_stem_lane_name = lane.name;
        return;
    }
    const auto explicit_source =
        cache.stems.draw_stem_sources.value().explicit_stem_resources.find(view.draw_source.id.value);
    if (explicit_source != cache.stems.draw_stem_sources.value().explicit_stem_resources.end()) {
        view.draw_source_is_stem = true;
        view.draw_source_stem_lane_name =
            document.resources[explicit_source->second].name;
    }
}

void populate_compose_keysound_fallbacks(frontend_workspace_view_t& flattened,
                                         const wormedit::document_history_t& history,
                                         const std::filesystem::path& asset_base) {
    auto& view = *flattened.view.compose.sounds;
    if (asset_base.empty()) { view.keysound_fallbacks.clear(); return; }
    const auto found = build_keysound_fallbacks_view(history.document, asset_base,
                                                  std::numeric_limits<std::size_t>::max(),
                                                  flattened.query_session_generation);
    view.keysound_fallbacks.resize(found.size());
    for (std::size_t index = 0; index < found.size(); ++index) {
        const auto& entry = found[index];
        auto& row = view.keysound_fallbacks[index];
        row.resource_id = entry.resource;
        row.outcome = entry.result.outcome;
        row.candidates.resize(entry.candidate_paths.size());
        for (std::size_t candidate = 0; candidate < entry.candidate_paths.size(); ++candidate)
            row.candidates[candidate] = entry.candidate_paths[candidate];
    }
}

} // namespace wormedit::sys
