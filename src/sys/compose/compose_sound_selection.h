#pragma once

#include "sys/compose/views/compose_view.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <span>
#include <variant>
#include <wormedit/core/sound_selection.h>

namespace wormedit::sys {
inline auto compose_sound_selection_keys(const wormedit::song_document_t& song,
                                         const wormedit::chart_document_t& chart,
                                         const wormedit::editor_interaction_state_t& state,
                                         const application_command_state_t& application)
    -> std::vector<wormedit::sound_selection_key_t> {
    using namespace wormedit;
    std::vector<sound_selection_key_t> keys;
    const auto add = [&keys](std::optional<sound_selection_key_t> key) {
        if (key && std::ranges::find(keys, *key) == keys.end())
            keys.push_back(*key);
    };
    if (application.project.sound_selection.sound_selection_chart == chart.id &&
        application.project.sound_selection.sound_selection_revision == song.revision &&
        application.project.sound_selection.sound_selection_hover) {
        add(sound_selection_object_key(song, chart, *application.project.sound_selection.sound_selection_hover));
        return keys;
    }
    std::vector<object_id_t> sources = state.selected_note_ids();
    for (const auto& object : state.selected_object_ids())
        if (object.kind == editor_selection_object_kind_t::note ||
            object.kind == editor_selection_object_kind_t::bgm_event)
            sources.push_back(object.id);
    keys = sound_selection_object_keys(song, chart, sources);
    if (!keys.empty())
        return keys;
    if (application.project.sound_selection.sound_selection_chart == chart.id &&
        application.project.sound_selection.sound_selection_revision == song.revision)
        for (const auto resource : application.project.sound_selection.sound_selection_dock)
            add(sound_selection_resource_key(song, chart, resource));
    return keys;
}
inline auto compose_sound_selection_available(const wormedit::song_document_t& song,
                                              const wormedit::chart_document_t& chart,
                                              const wormedit::editor_interaction_state_t& state,
                                              const application_command_state_t& application)
    -> bool {
    return !state.is_pending() && !application.project.clipboard.paste_session &&
           !compose_sound_selection_keys(song, chart, state, application).empty();
}
// Reads the layer filters and solo in application.project.semantic_layer, which keeps that slice's
// header out of this one.
auto compose_same_sound_objects(const wormedit::song_document_t& song,
                                const wormedit::chart_document_t& chart,
                                const wormedit::editor_interaction_state_t& state,
                                const application_command_state_t& application,
                                std::span<const wormedit::sound_selection_key_t> keys,
                                bool visible)
    -> std::vector<wormedit::editor_selection_object_t>;
// A Sounds-dock menu row stands for the whole dock selection when it is one of the selected
// sounds, and for itself otherwise.
inline auto compose_sound_menu_keys(const song_document_t& song, const chart_document_t& chart,
    const application_command_state_t& application, resource_id_t clicked)
    -> std::vector<sound_selection_key_t> {
    const auto& selection = application.project.sound_selection;
    const bool current = selection.sound_selection_chart == chart.id && selection.sound_selection_revision == song.revision;
    const bool in_selection = current && std::ranges::find(selection.sound_selection_dock, clicked) != selection.sound_selection_dock.end();
    const std::span<const resource_id_t> resources = in_selection
        ? std::span<const resource_id_t>{selection.sound_selection_dock} : std::span<const resource_id_t>{&clicked, 1};
    std::vector<sound_selection_key_t> keys;
    for (const auto resource : resources) {
        const auto key = sound_selection_resource_key(song, chart, resource);
        if (key && std::ranges::find(keys, *key) == keys.end()) keys.push_back(*key);
    }
    return keys;
}
// The menu supplies its clicked source; shortcuts use hover/selection/dock order.
// Scope changes the query range, never the guards or empty-source behavior.
inline auto compose_same_sound_request(const song_document_t& song, const chart_document_t& chart,
    const editor_interaction_state_t& state, const application_command_state_t& application,
    bool visible, editor_area_selection_mode_t mode, std::optional<object_id_t> object = std::nullopt,
    std::optional<resource_id_t> resource = std::nullopt)
    -> std::variant<select_editor_objects_action_t, std::string> {
    if (state.is_pending() || application.project.clipboard.paste_session)
        return "Finish or cancel the active Compose gesture before selecting sounds.";
    std::vector<sound_selection_key_t> keys;
    if (resource) {
        keys = compose_sound_menu_keys(song, chart, application, *resource);
    } else if (object) {
        if (const auto key = sound_selection_object_key(song, chart, *object)) keys.push_back(*key);
    } else {
        keys = compose_sound_selection_keys(song, chart, state, application);
    }
    if (keys.empty()) return "Hover a note or select a sound first";
    return select_editor_objects_action_t{
        compose_same_sound_objects(song, chart, state, application, keys, visible), mode, false};
}

} // namespace wormedit::sys
