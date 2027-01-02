#include "stepmania_resources.h"

#include "../core/text_util.h"
#include "id_source.h"
#include "stepmania_source.h"
#include "stepmania_text.h"
#include <wormedit/core/relative_path.h>
#include <wormedit/formats/stepmania.h>

#include <system_error>
#include <utility>

namespace wormedit::stepmania_detail {

using format_detail::id_source_t;

auto add_audio_resource(song_document_t& song, id_source_t& ids,
                        const stepmania_parse_options_t& options, const std::string& name,
                        const std::filesystem::path& path, resource_role_t role,
                        std::string source_field, std::size_t source_order) -> resource_id_t {
    std::error_code error;
    const bool missing = !options.asset_base_directory ||
                         !std::filesystem::exists(*options.asset_base_directory / path, error) ||
                         error;
    const auto asset = ids.take<asset_id_t>();
    const auto resource = ids.take<resource_id_t>();
    song.audio_assets.push_back({.id = asset, .source_path = path});
    song.resources.push_back({.id = resource,
                              .name = name,
                              .asset = asset,
                              .roles = {role},
                              .target_identities = {{format_family_t::stepmania, name,
                                                     "audio-path"}},
                              .missing = missing,
                              .provenance = {format_family_t::stepmania,
                                             options.profile == stepmania_profile_t::sm
                                                 ? "sm" : "ssc",
                                             std::move(source_field), name, source_order}});
    return resource;
}

void add_stepmania_music(const std::vector<field_t>& fields,
                         const stepmania_parse_options_t& options,
                         song_document_t& song, id_source_t& ids) {
    const auto* music = last_field(fields, "MUSIC");
    if (!music || trim(music->value).empty())
        return;
    const auto name = std::string(trim(music->value));
    const auto path = relative_path_from_chart_text(name);
    if (!path)
        return;
    add_audio_resource(song, ids, options, name, *path, resource_role_t::music, "MUSIC",
                       music->order);
}

namespace {

void remove_retained_background(song_document_t& song) {
    for (auto& group : song.metadata.format_groups) {
        if (group.family != format_family_t::stepmania) continue;
        for (std::size_t index = group.ordered_fields.size(); index-- > 0;) {
            if (!text_util::ascii_iequal(group.ordered_fields[index].first, "BACKGROUND")) continue;
            group.ordered_fields.erase(group.ordered_fields.begin() + static_cast<std::ptrdiff_t>(index));
            if (index < group.ordered_field_source_orders.size())
                group.ordered_field_source_orders.erase(
                    group.ordered_field_source_orders.begin() + static_cast<std::ptrdiff_t>(index));
        }
    }
}

} // namespace

// A static song background uses the same editable image/event owners as osu! and BMS.
void add_stepmania_background(const std::vector<field_t>& fields,
                              const stepmania_parse_options_t& options,
                              song_document_t& song, id_source_t& ids,
                              std::size_t& total_events) {
    const auto* field = last_field(fields, "BACKGROUND");
    if (!field) return;
    const auto name = std::string(trim(field->value));
    const auto path = relative_path_from_chart_text(name);
    if (!path) return;
    remove_retained_background(song);
    const auto asset = ids.take<asset_id_t>();
    const auto resource = ids.take<resource_id_t>();
    std::error_code error;
    const bool missing = !options.asset_base_directory ||
        !std::filesystem::exists(*options.asset_base_directory / *path, error) || error;
    song.visual_assets.push_back({.id = asset, .source_path = *path});
    song.resources.push_back({.id = resource, .name = name, .asset = asset,
        .roles = {resource_role_t::bga}, .missing = missing});
    for (auto& chart : song.charts) {
        if (++total_events > options.max_events)
            fail(stepmania_parse_diagnostic_code_t::event_limit,
                 "StepMania background exceeds the configured event limit", field->order);
        chart.bga_events.push_back({.id = ids.take<object_id_t>(),
            .position = {chart.measures.front().id, 0}, .resource = resource,
            .provenance = {.family = format_family_t::stepmania,
                .source_field = "BACKGROUND", .source_spelling = name,
                .source_order = field->order}});
    }
}

} // namespace wormedit::stepmania_detail
