#include <wormedit/formats/osu_mania.h>
#include <wormedit/core/catalogs.h>
#include "../core/text_util.h"
#include <wormedit/formats/native_project.h>

#include <wormedit/core/lane_profiles.h>
#include <wormedit/core/bms_program_edit.h>
#include <wormedit/core/storyboard_types.h>
#include <wormedit/core/timing_links.h>
#include "../core/bms_native_content_internal.h"

#include "native_project_migrations.h"
#include "native_project_value_codec.h"
#include <wormedit/formats/bms.h>
#include "bms_program_import_internal.h"
#include "bms_writer_internal.h"
#include "../core/id_ceiling.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <future>
#include <istream>
#include <limits>
#include <ranges>
#include <set>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <type_traits>
#include <utility>

namespace nlohmann {

template <typename value_t> struct adl_serializer<std::optional<value_t>> {
    static void to_json(json& output, const std::optional<value_t>& value) {
        output = value.has_value() ? json(*value) : json(nullptr);
    }

    static void from_json(const json& input, std::optional<value_t>& value) {
        if (input.is_null()) {
            value.reset();
        } else {
            value = input.get<value_t>();
        }
    }
};

template <typename enum_t> struct adl_serializer<enum_t, std::enable_if_t<std::is_enum_v<enum_t>>> {
    static void to_json(json& output, enum_t value) {
        using underlying_t = std::underlying_type_t<enum_t>;
        output = static_cast<underlying_t>(value);
    }

    static void from_json(const json& input, enum_t& value) {
        using underlying_t = std::underlying_type_t<enum_t>;
        if constexpr (std::is_signed_v<underlying_t>) {
            if (input.is_number_unsigned()) {
                const auto number = input.get<json::number_unsigned_t>();
                if (number > static_cast<json::number_unsigned_t>(
                                 std::numeric_limits<underlying_t>::max())) {
                    throw std::out_of_range("enum value exceeds its underlying integer range");
                }
                value = static_cast<enum_t>(static_cast<underlying_t>(number));
            } else if (input.is_number_integer()) {
                const auto number = input.get<json::number_integer_t>();
                if (number < static_cast<json::number_integer_t>(
                                 std::numeric_limits<underlying_t>::min()) ||
                    number > static_cast<json::number_integer_t>(
                                 std::numeric_limits<underlying_t>::max())) {
                    throw std::out_of_range("enum value exceeds its underlying integer range");
                }
                value = static_cast<enum_t>(static_cast<underlying_t>(number));
            } else {
                throw std::invalid_argument("enum value must be an integer");
            }
        } else {
            if (!input.is_number_unsigned()) {
                throw std::invalid_argument("enum value must be an unsigned integer");
            }
            const auto number = input.get<json::number_unsigned_t>();
            if (number >
                static_cast<json::number_unsigned_t>(std::numeric_limits<underlying_t>::max())) {
                throw std::out_of_range("enum value exceeds its underlying integer range");
            }
            value = static_cast<enum_t>(static_cast<underlying_t>(number));
        }
    }
};

} // namespace nlohmann

namespace wormedit {

using json = nlohmann::json;

void to_json(json& value, const format_metadata_t& metadata);
void from_json(const json& value, format_metadata_t& metadata);

template <typename tag_t> void to_json(json& value, const stable_id_t<tag_t>& id) {
    value = id.value;
}

template <typename unsigned_t> auto strict_unsigned(const json& value) -> unsigned_t {
    static_assert(std::is_unsigned_v<unsigned_t>);
    if (!value.is_number_unsigned()) {
        throw std::invalid_argument("value must be an unsigned integer");
    }
    const auto number = value.get<json::number_unsigned_t>();
    if (number > static_cast<json::number_unsigned_t>(std::numeric_limits<unsigned_t>::max())) {
        throw std::out_of_range("unsigned integer is outside its destination range");
    }
    return static_cast<unsigned_t>(number);
}

auto strict_signed_64(const json& value) -> std::int64_t {
    if (value.is_number_integer() && !value.is_number_unsigned()) {
        return value.get<json::number_integer_t>();
    }
    if (value.is_number_unsigned()) {
        const auto number = value.get<json::number_unsigned_t>();
        if (number <=
            static_cast<json::number_unsigned_t>(std::numeric_limits<std::int64_t>::max())) {
            return static_cast<std::int64_t>(number);
        }
    }
    throw std::out_of_range("value must fit a signed 64-bit integer");
}

template <typename tag_t> void from_json(const json& value, stable_id_t<tag_t>& id) {
    id.value = strict_unsigned<std::uint64_t>(value);
}

void to_json(json& value, const rational_t& rational) {
    value = json{{"numerator", rational.numerator}, {"denominator", rational.denominator}};
}

void from_json(const json& value, rational_t& rational) {
    rational.numerator = strict_unsigned<std::uint64_t>(value.at("numerator"));
    rational.denominator = strict_unsigned<std::uint64_t>(value.at("denominator"));
}

void to_json(json& value, const meter_t& meter) {
    value = json{{"numerator", meter.numerator}, {"denominator", meter.denominator}};
}

void from_json(const json& value, meter_t& meter) {
    meter.numerator = strict_unsigned<std::uint32_t>(value.at("numerator"));
    meter.denominator = strict_unsigned<std::uint32_t>(value.at("denominator"));
}

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(measure_definition_t, length, meter)

void to_json(json& value, const signed_rational_t& rational) {
    value = json{{"numerator", rational.numerator}, {"denominator", rational.denominator}};
}

void from_json(const json& value, signed_rational_t& rational) {
    rational.numerator = strict_signed_64(value.at("numerator"));
    rational.denominator = strict_unsigned<std::uint64_t>(value.at("denominator"));
}

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(color_rgba_t, red, green, blue, alpha)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(source_provenance_t, family, profile, source_field,
                                   source_spelling, source_order)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(local_position_t, measure, row)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(position_span_t, begin, end)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(midi_destination_t, channel, note)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(bms_channel_map_t, visible, invisible, long_note, mine)
void to_json(json& value, const lane_definition_t& lane) {
    value = json{{"id", lane.id},
                 {"name", lane.name},
                 {"role", lane.role},
                 {"stage", lane.stage},
                 {"display_order", lane.display_order},
                 {"glyph", lane.glyph},
                 {"bms_channels", lane.bms_channels},
                 {"midi_destination", lane.midi_destination},
                 {"key_color", lane.key_color}};
}

// `key_color` is optional so projects saved before it existed still load.
void from_json(const json& value, lane_definition_t& lane) {
    value.at("id").get_to(lane.id);
    value.at("name").get_to(lane.name);
    value.at("role").get_to(lane.role);
    value.at("stage").get_to(lane.stage);
    value.at("display_order").get_to(lane.display_order);
    value.at("glyph").get_to(lane.glyph);
    value.at("bms_channels").get_to(lane.bms_channels);
    value.at("midi_destination").get_to(lane.midi_destination);
    if (value.contains("key_color")) {
        value.at("key_color").get_to(lane.key_color);
    }
}

void to_json(json& value, const lane_layout_t& layout) {
    value = json{{"profile_id", layout.profile_id},
                 {"display_name", layout.display_name},
                 {"lanes", layout.lanes},
                 {"split_stage", layout.split_stage},
                 {"split_after_column", layout.split_after_column},
                 {"bmson_generic_keys_only", layout.bmson_generic_keys_only}};
}

auto bmson_beat_key_count(std::string_view profile_id) -> std::optional<std::uint32_t> {
    if (profile_id == "bmson-beat-5k" || profile_id == "bmson-beat-10k") return 5;
    if (profile_id == "bmson-beat-7k" || profile_id == "bmson-beat-14k") return 7;
    return std::nullopt;
}

auto is_bmson_default_color_profile(std::string_view profile_id) -> bool {
    return profile_id.starts_with("bmson-beat-") || profile_id.starts_with("bmson-popn-");
}

auto is_legacy_bmson_beat_lane(const lane_definition_t& lane, std::uint32_t key_count,
                               bool double_play, std::array<bool, 17>& seen) -> bool {
    if (lane.id.value < 100001 || lane.id.value > 100016) return false;
    const auto x = static_cast<std::uint32_t>(lane.id.value - 100000);
    const auto right = double_play && x >= 9;
    const auto expected_role = x == 8 || (double_play && x == 16)
                                   ? lane_role_t::scratch
                                   : lane_role_t::playable;
    const auto valid_x = x == 8 || (double_play && x == 16) || (x >= 1 && x <= key_count) ||
                         (double_play && x >= 9 && x <= 8 + key_count);
    if (!valid_x || seen[x] || lane.role != expected_role ||
        lane.stage != (right ? stage_group_t::right : stage_group_t::left) ||
        lane.display_order != x - 1)
        return false;
    seen[x] = true;
    return true;
}

auto has_legacy_bmson_beat_order(const lane_layout_t& layout, std::uint32_t key_count,
                                 bool double_play) -> bool {
    const auto expected_count = static_cast<std::size_t>(key_count) * (double_play ? 2U : 1U) +
                                (double_play ? 2U : 1U);
    if (layout.lanes.size() != expected_count) return false;
    std::array<bool, 17> seen{};
    for (const auto& lane : layout.lanes)
        if (!is_legacy_bmson_beat_lane(lane, key_count, double_play, seen)) return false;
    return true;
}

// Older imports used x-1 as the display order. Repair only the exact generated
// lane identity/role/stage pattern, so a custom lane order remains authored.
void repair_legacy_bmson_beat_order(lane_layout_t& layout) {
    const auto key_count = bmson_beat_key_count(layout.profile_id);
    if (!key_count) return;
    const auto double_play = layout.profile_id == "bmson-beat-10k" ||
                             layout.profile_id == "bmson-beat-14k";
    if (!has_legacy_bmson_beat_order(layout, *key_count, double_play)) return;
    for (auto& lane : layout.lanes) {
        const auto x = static_cast<std::uint32_t>(lane.id.value - 100000);
        if (lane.stage == stage_group_t::right) {
            lane.display_order = x == 16 ? 2 * *key_count + 1 : *key_count + x - 8;
        } else {
            lane.display_order = x == 8 ? 0 : x;
        }
    }
}

void from_json(const json& value, lane_layout_t& layout) {
    value.at("profile_id").get_to(layout.profile_id);
    value.at("display_name").get_to(layout.display_name);
    value.at("lanes").get_to(layout.lanes);
    value.at("split_stage").get_to(layout.split_stage);
    value.at("split_after_column").get_to(layout.split_after_column);
    value.at("bmson_generic_keys_only").get_to(layout.bmson_generic_keys_only);
    const auto& lanes = value.at("lanes");
    const auto missing_color = std::ranges::any_of(
        lanes, [](const json& lane) { return !lane.contains("key_color"); });
    // osu!mania layouts gained semantic key classes after projects were already saved
    // with every lane generic. Derive those defaults again; retain explicit classes.
    const auto needs_osu_colors =
        (layout.profile_id.starts_with("osu-mania-") || layout.profile_id == "bms-10k-scratchless") &&
        std::ranges::all_of(layout.lanes, [](const lane_definition_t& lane) {
            return lane.key_color == lane_key_color_t::generic;
        });
    const auto needs_bmson_colors =
        is_bmson_default_color_profile(layout.profile_id) &&
        std::ranges::all_of(layout.lanes, [](const lane_definition_t& lane) {
            return lane.key_color == lane_key_color_t::generic;
        });
    if (missing_color || needs_bmson_colors) repair_legacy_bmson_beat_order(layout);
    if (missing_color || needs_osu_colors || needs_bmson_colors) {
        assign_lane_key_colors(layout);
    }
}
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(lane_layout_segment_t, id, position, layout)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(lane_binding_t, key, lane, focused_stage)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(input_profile_t, profile_id, bindings, stage_count,
                                   requires_focused_stage)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(semantic_layer_t, id, name, color, visible, locked)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(osu_hitsample_t, whistle, finish, clap, normal_set,
                                  addition_set, custom_index, volume, filename)
void to_json(json& value, const note_t& note) {
    value = json{{"id", note.id},
                 {"position", note.position},
                 {"lane", note.lane},
                 {"kind", note.kind},
                 {"end", note.end},
                 {"sound", note.sound},
                 {"semantic_layers", note.semantic_layers},
                 {"label", note.label},
                 {"branch", note.branch},
                 {"provenance", note.provenance}};
    if (note.sound_channel_event.has_value()) {
        value["sound_channel_event"] = *note.sound_channel_event;
    }
    if (note.osu_hitsample) value["osu_hitsample"] = *note.osu_hitsample;
}

void from_json(const json& value, note_t& note) {
    value.at("id").get_to(note.id);
    value.at("position").get_to(note.position);
    value.at("lane").get_to(note.lane);
    value.at("kind").get_to(note.kind);
    value.at("end").get_to(note.end);
    value.at("sound").get_to(note.sound);
    value.at("semantic_layers").get_to(note.semantic_layers);
    value.at("label").get_to(note.label);
    value.at("branch").get_to(note.branch);
    value.at("provenance").get_to(note.provenance);
    note.osu_hitsample = value.value("osu_hitsample", std::optional<osu_hitsample_t>{});
    note.sound_channel_event.reset();
    if (const auto linked = value.find("sound_channel_event"); linked != value.end()) {
        linked->get_to(note.sound_channel_event);
    }
}

void to_json(json& value, const bgm_event_t& event) {
    value = json{{"id", event.id},
                 {"position", event.position},
                 {"source_lane", event.source_lane},
                 {"sound", event.sound},
                 {"structural_slot", event.structural_slot},
                 {"branch", event.branch},
                 {"provenance", event.provenance}};
    value["end"] = event.end;
    if (event.sound_channel_event.has_value()) {
        value["sound_channel_event"] = *event.sound_channel_event;
    }
    if (!event.semantic_layers.empty()) value["semantic_layers"] = event.semantic_layers;
}

void from_json(const json& value, bgm_event_t& event) {
    value.at("id").get_to(event.id);
    value.at("position").get_to(event.position);
    value.at("source_lane").get_to(event.source_lane);
    value.at("sound").get_to(event.sound);
    event.semantic_layers = value.value("semantic_layers", std::vector<layer_id_t>{});
    value.at("structural_slot").get_to(event.structural_slot);
    value.at("branch").get_to(event.branch);
    value.at("provenance").get_to(event.provenance);
    event.end.reset();
    if (const auto end = value.find("end"); end != value.end()) end->get_to(event.end);
    event.sound_channel_event.reset();
    if (const auto linked = value.find("sound_channel_event"); linked != value.end()) {
        linked->get_to(event.sound_channel_event);
    }
}
template<class Owner> auto encode_native_owner(const Owner& owner, std::string_view deferred = {}) -> json {
    auto value = native_project_internal::encode_native_fields(owner);
    native_project_internal::visit_native_collections(owner, [&](std::string_view key, auto member, bool optional) {
        const auto& entries = owner.*member;
        if (key == deferred) value[key] = json::array();
        else if (!optional || !entries.empty()) value[key] = entries;
    });
    return value;
}
void to_json(json& value, const measure_chunk_t& measure) { value = encode_native_owner(measure); }
void from_json(const json& value, measure_chunk_t& measure) {
    value.at("id").get_to(measure.id);
    value.at("definition").get_to(measure.definition);
    const auto notes = value.at("notes").get<std::vector<note_t>>();
    measure.notes.clear();
    measure.notes.reserve(notes.size());
    for (const auto& note : notes) measure.notes.push_back(note);
    value.at("bgm_events").get_to(measure.bgm_events);
}
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(bms_measure_length_projection_t, measure_index, source_order,
                                   imported_length)
void to_json(json& value, const bgm_source_lane_t& lane) {
    value = json{{"id", lane.id}, {"name", lane.name}, {"source_order", lane.source_order}};
    if (lane.stem_channel) value["stem_channel"] = *lane.stem_channel;
}
void from_json(const json& value, bgm_source_lane_t& lane) {
    value.at("id").get_to(lane.id);
    value.at("name").get_to(lane.name);
    value.at("source_order").get_to(lane.source_order);
    lane.stem_channel.reset();
    if (const auto linked = value.find("stem_channel"); linked != value.end())
        linked->get_to(lane.stem_channel);
}
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(bpm_event_t, id, position, beats_per_minute, provenance)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(pause_event_t, id, position, kind, duration, source_unit,
                                   provenance)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(bms_bpm_projection_t, event, source_order, imported_position,
                                   imported_beats_per_minute)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(bms_pause_projection_t, event, source_order, imported_position,
                                   imported_kind, imported_duration, imported_source_unit)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(warp_event_t, id, span, source_encoding, provenance)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(volume_event_t, id, position, value, provenance)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(sample_set_event_t, id, position, value, provenance)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(scroll_event_t, id, position, multiplier, provenance)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(speed_event_t, id, position, multiplier, transition_beats,
                                   transition_is_seconds, provenance)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(sv_recipe_parameters_t, value_from, value_to, shape, bump_start,
                                   bump_length, bump_x, bump_y)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(sv_recipe_sampling_t, mode, fixed_point_count, fixed_step_rows,
                                   tolerance, max_points)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(sv_recipe_postprocess_t, kind, mode, solve, value)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(sv_recipe_lua_parameter_t, name, value)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(sv_recipe_lua_input_t, asset, content_hash)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(sv_recipe_lua_cycle_t, emission_count)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(sv_recipe_lua_t, api_version, entry_point, source_reference,
                                   source_hash, parameters, inputs, seed, mode, cycles)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(sv_recipe_impulse_t, at, area)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(sv_recipe_repeat_t, kind, beats)
// expression_source is schema 2; schema 1 documents gain an empty one in migrate_v1_to_v2.
void to_json(json& value, const sv_recipe_t& recipe) {
    if (recipe.definition) {
        value = json{{"id", recipe.id}, {"range", recipe.range},
            {"enabled", recipe.enabled}, {"definition", recipe.definition}};
        return;
    }
    value = json{{"id", recipe.id},
        {"name", recipe.name},
        {"range", recipe.range},
        {"output", recipe.output},
        {"curve", recipe.curve},
        {"parameters", recipe.parameters},
        {"sampling", recipe.sampling},
        {"expression_source", recipe.expression_source},
        {"lua", recipe.lua},
        {"transition_duration", recipe.transition_duration},
        {"transition_is_seconds", recipe.transition_is_seconds},
        {"enabled", recipe.enabled},
        {"postprocess", recipe.postprocess},
        {"impulses", recipe.impulses},
        {"finite_box_width_milliseconds", recipe.finite_box_width_milliseconds}};
    if (recipe.repeat.is_active()) value["repeat"] = recipe.repeat;
    if (recipe.after_end != sv_recipe_after_end_t::chart_sv) value["after_end"] = recipe.after_end;
}

void from_json(const json& value, sv_recipe_t& recipe) {
    recipe = {};
    recipe.definition = value.value("definition", recipe_id_t{});
    value.at("id").get_to(recipe.id);
    value.at("range").get_to(recipe.range);
    value.at("enabled").get_to(recipe.enabled);
    if (recipe.definition) return;
    value.at("name").get_to(recipe.name);
    value.at("output").get_to(recipe.output);
    value.at("curve").get_to(recipe.curve);
    value.at("parameters").get_to(recipe.parameters);
    value.at("sampling").get_to(recipe.sampling);
    value.at("expression_source").get_to(recipe.expression_source);
    value.at("lua").get_to(recipe.lua);
    value.at("transition_duration").get_to(recipe.transition_duration);
    value.at("transition_is_seconds").get_to(recipe.transition_is_seconds);
    value.at("postprocess").get_to(recipe.postprocess);
    value.at("impulses").get_to(recipe.impulses);
    value.at("finite_box_width_milliseconds").get_to(recipe.finite_box_width_milliseconds);
    recipe.repeat = value.value("repeat", sv_recipe_repeat_t{});
    recipe.after_end = value.value("after_end", sv_recipe_after_end_t::chart_sv);
}
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(sv_recipe_definition_t, id, value)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(kiai_event_t, id, position, enabled, retained_effect_bits,
                                   provenance)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(timing_anchor_t, id, position, source_sample_frame, locked)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(bookmark_t, id, label, anchor, position, audio_milliseconds)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(section_t, id, label, anchor, beat_span, audio_millisecond_span)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(bga_event_t, id, position, resource, kind, provenance)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(audio_stream_info_t, sample_rate, channels, frame_count,
                                   seekable)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(target_resource_identity_t, family, identifier, namespace_name)
} // namespace wormedit

namespace wormedit {
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(sound_group_t, id, name)
// sound_kind, tags, cuts and their start are written only when set, so projects that never use
// them keep their previous bytes and older files load with the defaults.
void to_json(nlohmann::json& value, const resource_entry_t& resource) {
    value = nlohmann::json{{"id", resource.id},
                           {"name", resource.name},
                           {"asset", resource.asset},
                           {"roles", resource.roles},
                           {"target_identities", resource.target_identities},
                           {"missing", resource.missing},
                           {"provenance", resource.provenance}};
    if (resource.sound_kind != sound_kind_t::unspecified) {
        value["sound_kind"] = static_cast<std::uint8_t>(resource.sound_kind);
    }
    if (!resource.tags.empty()) value["tags"] = resource.tags;
    if (resource.sound_group) value["sound_group"] = *resource.sound_group;
    if (!resource.cut_frames.empty()) value["cuts"] = resource.cut_frames;
    if (resource.start_frame) value["cuts_start"] = resource.start_frame;
    if (!resource.is_exported) value["exported"] = false;
}

void from_json(const nlohmann::json& value, resource_entry_t& resource) {
    value.at("id").get_to(resource.id);
    value.at("name").get_to(resource.name);
    value.at("asset").get_to(resource.asset);
    value.at("roles").get_to(resource.roles);
    value.at("target_identities").get_to(resource.target_identities);
    value.at("missing").get_to(resource.missing);
    value.at("provenance").get_to(resource.provenance);
    resource.sound_kind = static_cast<sound_kind_t>(value.value("sound_kind", std::uint8_t{0}));
    resource.tags = value.value("tags", std::vector<std::string>{});
    if (value.contains("sound_group")) {
        resource.sound_group = value.at("sound_group").get<sound_group_id_t>();
    } else {
        resource.sound_group.reset();
    }
    resource.cut_frames = value.value("cuts", std::vector<std::uint64_t>{});
    resource.start_frame = value.value("cuts_start", std::uint64_t{0});
    resource.is_exported = value.value("exported", true);
}
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(sound_layer_default_t, resource, layers)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(audio_clip_t, id, source, begin_frame, end_frame)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(sound_channel_event_t, id, position, end, lane, continuation,
                                   playable, provenance)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(sound_channel_t, id, name, source_clip, events)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(bms_source_span_t, byte_begin, byte_end)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(bms_control_node_t, id, kind, value, original_text,
                                   command_token, raw_value, source_span, source_order, line_ending,
                                   close_source_span, close_text, close_source_order,
                                   close_line_ending, children)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(branch_selection_t, branch, selected_value)
void to_json(json& value, const metadata_overrides_t& overrides) { value = overrides.values; }
void from_json(const json& value, metadata_overrides_t& overrides) {
    if (!value.is_array() || value.size() != inherited_metadata_field_count)
        throw std::invalid_argument("metadata overrides must contain exactly six slots");
    value.get_to(overrides.values);
}
void to_json(json& value, const export_cut_t& cut) {
    value = {{"id", cut.id}, {"label", cut.label},
        {"begin_milliseconds", cut.begin_milliseconds}, {"end_milliseconds", cut.end_milliseconds}};
}
void from_json(const json& value, export_cut_t& cut) {
    value.at("id").get_to(cut.id);
    value.at("label").get_to(cut.label);
    cut.begin_milliseconds = strict_signed_64(value.at("begin_milliseconds"));
    cut.end_milliseconds = strict_signed_64(value.at("end_milliseconds"));
}
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(song_preview_t, start_milliseconds, length_milliseconds)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(chart_metadata_t, name, author, rating, format_groups, overrides,
                                   preview_override)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(storyboard_command_t, opcode, easing, start_time_ms, end_time_ms,
                                   from, to, value_count, source_order)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(storyboard_node_t, kind, command, loop_start_time_ms,
                                   loop_iteration_count, source_order, retained_line, children)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(storyboard_sprite_t, stable_id, source_order, layer, origin,
                                   path, x, y, nodes)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(storyboard_top_level_line_t, source_order, text)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(storyboard_document_model_t, sprites, retained_top_level_lines)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(song_metadata_t, title, artist, ordered_search_tags,
                                   format_groups, preview)

void to_json(json& value, const storyboard_document_t& storyboard) {
    value = json{{"id", storyboard.id},
                 {"name", storyboard.name},
                 {"retained_source_lines", storyboard.retained_source_lines},
                 {"model", storyboard.model}};
}

void from_json(const json& value, storyboard_document_t& storyboard) {
    value.at("id").get_to(storyboard.id);
    value.at("name").get_to(storyboard.name);
    value.at("retained_source_lines").get_to(storyboard.retained_source_lines);
    if (value.contains("model")) {
        value.at("model").get_to(storyboard.model);
    } else {
        // Version-1 projects written before structured storyboard support contain
        // only the retained source-line bag.
        storyboard.model.reset();
    }
}

namespace {

constexpr std::string_view native_project_format = "wormedit-project";
// The envelope (`format`, `format_version`, `document`) and the document schema evolve separately:
// the envelope is still version 1; older document schemas migrate on
// load; see native_project_migrations.cpp).
constexpr std::uint32_t native_project_format_version = 1;
constexpr std::uint32_t native_project_schema_version = current_document_schema_version;

auto path_to_utf8(const std::filesystem::path& path) -> std::string {
    return text_util::path_utf8(path);
}

auto path_from_utf8(const std::string& path) -> std::filesystem::path {
    return text_util::path_from_utf8(path);
}

constexpr std::string_view hex_digits = "0123456789abcdef";

auto bytes_to_hex(const std::vector<std::byte>& bytes) -> std::string {
    if (bytes.size() > std::numeric_limits<std::size_t>::max() / 2) {
        throw std::length_error("retained byte stream is too large to encode");
    }
    std::string encoded;
    encoded.reserve(bytes.size() * 2);
    for (const auto item : bytes) {
        const auto value = std::to_integer<std::uint8_t>(item);
        encoded.push_back(hex_digits[value >> 4U]);
        encoded.push_back(hex_digits[value & 0x0fU]);
    }
    return encoded;
}

auto hex_nibble(char value) -> std::optional<std::uint8_t> {
    if (value >= '0' && value <= '9') {
        return static_cast<std::uint8_t>(value - '0');
    }
    if (value >= 'a' && value <= 'f') {
        return static_cast<std::uint8_t>(value - 'a' + 10);
    }
    if (value >= 'A' && value <= 'F') {
        return static_cast<std::uint8_t>(value - 'A' + 10);
    }
    return std::nullopt;
}

auto hex_to_bytes(std::string_view encoded) -> std::vector<std::byte> {
    if ((encoded.size() % 2) != 0) {
        throw std::invalid_argument("hex byte stream has odd length");
    }
    std::vector<std::byte> result;
    result.reserve(encoded.size() / 2);
    for (std::size_t index = 0; index < encoded.size(); index += 2) {
        const auto high = hex_nibble(encoded[index]);
        const auto low = hex_nibble(encoded[index + 1]);
        if (!high.has_value() || !low.has_value()) {
            throw std::invalid_argument("hex byte stream contains a non-hexadecimal digit");
        }
        result.push_back(static_cast<std::byte>((*high << 4U) | *low));
    }
    return result;
}

} // namespace

void to_json(json& value, const encoding_provenance_t& provenance) {
    value = json{{"detected", provenance.detected},
                 {"user_override", provenance.user_override},
                 {"unchanged_since_import", provenance.unchanged_since_import}};
    value["original_bytes_hex"] =
        provenance.original_bytes ? json(bytes_to_hex(*provenance.original_bytes)) : json(nullptr);
}

void from_json(const json& value, encoding_provenance_t& provenance) {
    value.at("detected").get_to(provenance.detected);
    value.at("user_override").get_to(provenance.user_override);
    value.at("unchanged_since_import").get_to(provenance.unchanged_since_import);
    const auto& encoded = value.at("original_bytes_hex");
    if (encoded.is_null()) {
        provenance.original_bytes.reset();
    } else {
        provenance.original_bytes = std::make_shared<const std::vector<std::byte>>(
            hex_to_bytes(encoded.get<std::string>()));
    }
}

void to_json(json& value, const format_metadata_t& metadata) {
    value = json{{"family", metadata.family},
                 {"ordered_fields", metadata.ordered_fields},
                 {"ordered_field_source_orders", metadata.ordered_field_source_orders},
                 {"encoding", metadata.encoding}};
}

void from_json(const json& value, format_metadata_t& metadata) {
    value.at("family").get_to(metadata.family);
    value.at("ordered_fields").get_to(metadata.ordered_fields);
    value.at("ordered_field_source_orders").get_to(metadata.ordered_field_source_orders);
    value.at("encoding").get_to(metadata.encoding);
}

void to_json(json& value, const quantization_preset_t& preset) {
    value = json{{"name", preset.name},
                 {"divisions", preset.divisions},
                 {"space", preset.space},
                 {"tie", preset.tie},
                 {"holds", preset.holds}};
}

void from_json(const json& value, quantization_preset_t& preset) {
    value.at("name").get_to(preset.name);
    preset.divisions = strict_unsigned<std::uint64_t>(value.at("divisions"));
    value.at("space").get_to(preset.space);
    value.at("tie").get_to(preset.tie);
    value.at("holds").get_to(preset.holds);
}

void to_json(json& value, const audio_part_t& part) {
    value = json{{"file", path_to_utf8(part.file)}, {"begin_frame", part.begin_frame}, {"end_frame", part.end_frame}};
    if (!part.repeat_frames.empty()) value["repeat_frames"] = part.repeat_frames;
}

void from_json(const json& value, audio_part_t& part) {
    part = {.file = path_from_utf8(value.at("file").get<std::string>()),
            .begin_frame = strict_unsigned<std::uint64_t>(value.at("begin_frame")),
            .end_frame = strict_unsigned<std::uint64_t>(value.at("end_frame"))};
    if (const auto repeats = value.find("repeat_frames"); repeats != value.end())
        for (const auto& frame : *repeats) part.repeat_frames.push_back(strict_unsigned<std::uint64_t>(frame));
}

void to_json(json& value, const audio_asset_t& asset) {
    value = json{{"id", asset.id},
                 {"source_path", path_to_utf8(asset.source_path)},
                 {"stream", asset.stream},
                 {"waveform_cache_path", asset.waveform_cache_path
                                             ? json(path_to_utf8(*asset.waveform_cache_path))
                                             : json(nullptr)}};
    if (asset.part) value["part"] = *asset.part;
}

void from_json(const json& value, audio_asset_t& asset) {
    value.at("id").get_to(asset.id);
    asset.source_path = path_from_utf8(value.at("source_path").get<std::string>());
    value.at("stream").get_to(asset.stream);
    const auto& cache = value.at("waveform_cache_path");
    asset.waveform_cache_path = cache.is_null() ? std::optional<std::filesystem::path>{}
                                                : path_from_utf8(cache.get<std::string>());
    asset.part.reset();
    if (const auto part = value.find("part"); part != value.end()) asset.part = part->get<audio_part_t>();
}

void to_json(json& value, const visual_asset_t& asset) {
    value = json{{"id", asset.id},
                 {"kind", asset.kind},
                 {"source_path", path_to_utf8(asset.source_path)},
                 {"width", asset.width},
                 {"height", asset.height}};
}

void from_json(const json& value, visual_asset_t& asset) {
    value.at("id").get_to(asset.id);
    value.at("kind").get_to(asset.kind);
    asset.source_path = path_from_utf8(value.at("source_path").get<std::string>());
    value.at("width").get_to(asset.width);
    value.at("height").get_to(asset.height);
}

void to_json(json& value, const midi_event_t& event) {
    value = json{
        {"tick", event.tick}, {"channel", event.channel}, {"data_hex", bytes_to_hex(event.data)}};
}

void from_json(const json& value, midi_event_t& event) {
    value.at("tick").get_to(event.tick);
    value.at("channel").get_to(event.channel);
    event.data = hex_to_bytes(value.at("data_hex").get<std::string>());
}

void to_json(json& value, const midi_asset_t& asset) {
    value = json{{"id", asset.id},
                 {"source_path", path_to_utf8(asset.source_path)},
                 {"ticks_per_quarter", asset.ticks_per_quarter},
                 {"events", asset.events}};
}

void from_json(const json& value, midi_asset_t& asset) {
    value.at("id").get_to(asset.id);
    asset.source_path = path_from_utf8(value.at("source_path").get<std::string>());
    value.at("ticks_per_quarter").get_to(asset.ticks_per_quarter);
    value.at("events").get_to(asset.events);
}

void to_json(json& value, const generator_chart_content_t& content) {
    value = json{{"name", content.name}, {"resolution", content.resolution}, {"offset", content.offset},
        {"measures", content.measures}, {"layouts", content.layouts}, {"input", content.input},
        {"bgm_lanes", content.bgm_lanes}, {"bpms", content.bpms}, {"pauses", content.pauses},
        {"warps", content.warps}, {"scrolls", content.scrolls}};
    if (content.sv_recipes) value["sv_recipes"] = *content.sv_recipes;
}
void from_json(const json& value, generator_chart_content_t& content) {
    value.at("name").get_to(content.name);
    value.at("resolution").get_to(content.resolution);
    value.at("offset").get_to(content.offset);
    value.at("measures").get_to(content.measures);
    value.at("layouts").get_to(content.layouts);
    value.at("input").get_to(content.input);
    value.at("bgm_lanes").get_to(content.bgm_lanes);
    value.at("bpms").get_to(content.bpms);
    value.at("pauses").get_to(content.pauses);
    value.at("warps").get_to(content.warps);
    value.at("scrolls").get_to(content.scrolls);
    content.sv_recipes.reset();
    if (value.contains("sv_recipes")) content.sv_recipes = value.at("sv_recipes").get<std::vector<sv_recipe_t>>();
}
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(generator_chart_identity_t, key, value)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(generator_chart_binding_t, key, chart, content, identities)

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(generator_parameter_t, name, serialized_value)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(generator_input_t, asset, content_hash)
template<class Value> void to_json(json& value, const generator_binding_t<Value>& binding) {
    value = json{{"key", binding.key}, {"value", binding.value}};
}
template<class Value> void from_json(const json& value, generator_binding_t<Value>& binding) {
    value.at("key").get_to(binding.key);
    value.at("value").get_to(binding.value);
}

void to_json(json& value, const generator_recipe_t& recipe) {
    value = json{{"id", recipe.id},
                 {"api_version", recipe.api_version},
                 {"source_path", path_to_utf8(recipe.source_path)},
                 {"input_assets", recipe.input_assets},
                 {"parameters", recipe.parameters},
                 {"seed", recipe.seed},
                 {"source_hash", recipe.source_hash},
                 {"source", recipe.source},
                 {"chart", recipe.chart},
                 {"bms_scope", recipe.bms_scope},
                 {"bms_chart", recipe.bms_chart},
                 {"generated_notes", recipe.generated_notes},
                 {"generated_layers", recipe.generated_layers},
                 {"generated_charts", recipe.generated_charts},
                 {"generated_scrolls", recipe.generated_scrolls},
                 {"generated_sv_recipes", recipe.generated_sv_recipes}};
}

void from_json(const json& value, generator_recipe_t& recipe) {
    value.at("id").get_to(recipe.id);
    value.at("api_version").get_to(recipe.api_version);
    recipe.source_path = path_from_utf8(value.at("source_path").get<std::string>());
    value.at("input_assets").get_to(recipe.input_assets);
    value.at("parameters").get_to(recipe.parameters);
    value.at("seed").get_to(recipe.seed);
    value.at("source_hash").get_to(recipe.source_hash);
    value.at("source").get_to(recipe.source);
    value.at("chart").get_to(recipe.chart);
    value.at("bms_scope").get_to(recipe.bms_scope);
    value.at("bms_chart").get_to(recipe.bms_chart);
    value.at("generated_notes").get_to(recipe.generated_notes);
    value.at("generated_layers").get_to(recipe.generated_layers);
    recipe.generated_scrolls.clear();
    recipe.generated_sv_recipes.clear();
    if (value.contains("generated_scrolls")) value.at("generated_scrolls").get_to(recipe.generated_scrolls);
    if (value.contains("generated_sv_recipes")) value.at("generated_sv_recipes").get_to(recipe.generated_sv_recipes);
    recipe.generated_charts.clear();
    if (value.contains("generated_charts")) value.at("generated_charts").get_to(recipe.generated_charts);
}

void to_json(json& value, const stepmania_export_policy_t& policy) {
    value = json{{"file_profile", policy.file_profile},
                 {"timing_syntax", policy.timing_syntax},
                 {"implementation_profile", policy.implementation_profile}};
}

void from_json(const json& value, stepmania_export_policy_t& policy) {
    value.at("file_profile").get_to(policy.file_profile);
    value.at("timing_syntax").get_to(policy.timing_syntax);
    value.at("implementation_profile").get_to(policy.implementation_profile);
}

void to_json(json& value, const export_audio_settings_t& audio) {
    value = json{{"codec", audio.codec}, {"mp3_bitrate_kbps", audio.mp3_bitrate_kbps}, {"ogg_quality", audio.ogg_quality}};
}
void from_json(const json& value, export_audio_settings_t& audio) {
    if (!value.at("codec").is_number_integer() || !value.at("mp3_bitrate_kbps").is_number_integer())
        throw std::invalid_argument("Export audio codec and bitrate must be integers.");
    const auto codec = value.at("codec").get<std::int64_t>();
    const auto bitrate = value.at("mp3_bitrate_kbps").get<std::int64_t>();
    if (codec < 0 || codec > 2 || bitrate < 0 || bitrate > 320)
        throw std::invalid_argument("Export audio codec or bitrate is out of range.");
    value.at("codec").get_to(audio.codec);
    value.at("mp3_bitrate_kbps").get_to(audio.mp3_bitrate_kbps);
    value.at("ogg_quality").get_to(audio.ogg_quality);
    if (!audio.is_valid()) throw std::invalid_argument("Invalid export audio settings.");
}
void to_json(json& value, const bms_export_settings_t& bms) {
    value = json{{"chart_only", bms.is_chart_only}, {"encoding", bms.encoding}};
}
void from_json(const json& value, bms_export_settings_t& bms) {
    value.at("chart_only").get_to(bms.is_chart_only);
    value.at("encoding").get_to(bms.encoding);
}
void to_json(json& value, const output_group_t& group) {
    value = json{{"name", group.name},
                 {"family", group.family},
                 {"charts", group.charts},
                 {"destination_kind", group.destination_kind},
                 {"relative_output_path", path_to_utf8(group.relative_output_path)},
                 {"existing_files", group.existing_files},
                 {"stepmania", group.stepmania},
                 {"flatten_bms_branches", group.flatten_bms_branches}, {"audio", group.audio}};
    if (group.bms != bms_export_settings_t{}) value["bms"] = group.bms;
}

void from_json(const json& value, output_group_t& group) {
    value.at("name").get_to(group.name);
    value.at("family").get_to(group.family);
    value.at("charts").get_to(group.charts);
    value.at("destination_kind").get_to(group.destination_kind);
    group.relative_output_path =
        path_from_utf8(value.at("relative_output_path").get<std::string>());
    value.at("existing_files").get_to(group.existing_files);
    value.at("stepmania").get_to(group.stepmania);
    group.flatten_bms_branches = value.value("flatten_bms_branches", false);
    value.at("audio").get_to(group.audio);
    group.bms = value.value("bms", bms_export_settings_t{});
}

template<class Id>
void to_json(json& value, const timing_link_identity_t<Id>& identity) {
    value = json{{"source", identity.source}, {"target", identity.target}};
}
template<class Id>
void from_json(const json& value, timing_link_identity_t<Id>& identity) {
    value.at("source").get_to(identity.source);
    value.at("target").get_to(identity.target);
}
void to_json(json& value, const timing_category_link_t& link) {
    value = json{{"source", link.source}, {"is_local_override", link.is_local_override},
        {"objects", link.objects}, {"recipes", link.recipes}, {"measures", link.measures}};
}
void from_json(const json& value, timing_category_link_t& link) {
    value.at("source").get_to(link.source);
    value.at("is_local_override").get_to(link.is_local_override);
    value.at("objects").get_to(link.objects);
    value.at("recipes").get_to(link.recipes);
    value.at("measures").get_to(link.measures);
}
void to_json(json& value, const timing_links_t& links) { value = links.categories; }
void from_json(const json& value, timing_links_t& links) { value.get_to(links.categories); }

auto native_project_internal::encode_native_fields(const chart_document_t& chart) -> json {
    auto value = json{{"id", chart.id},
                 {"metadata", chart.metadata},
                 {"timing_links", chart.timing_links.categories},
                 {"source_family", chart.source_family},
                 {"divisions_per_standard_measure", chart.divisions_per_standard_measure},
                 {"beat_zero_audio_offset_seconds", chart.beat_zero_audio_offset_seconds},
                 {"input_profile", chart.input_profile},
                 {"bms_measure_length_projections", chart.bms_measure_length_projections},
                 {"bms_bpm_projections", chart.bms_bpm_projections},
                 {"bms_pause_projections", chart.bms_pause_projections},
                 {"bms_control_tree", chart.bms_control_tree},
                 {"active_branch_selection", chart.active_branch_selection}};
    // Written only when used, so projects without sound layers keep their bytes.
    if (!chart.sound_layer_defaults.empty()) {
        value["sound_layer_defaults"] = chart.sound_layer_defaults;
    }
    if (chart.normalize_hitsound_volume) value["normalize_hitsound_volume"] = true;
    if (chart.normalize_bpm_speed) value["normalize_bpm_speed"] = true;
    return value;
}

void to_json(json& value, const chart_document_t& chart) {
    value = encode_native_owner(chart);
}

void from_json(const json& value, chart_document_t& chart) {
    value.at("id").get_to(chart.id);
    value.at("metadata").get_to(chart.metadata);
    value.at("timing_links").get_to(chart.timing_links.categories);
    value.at("source_family").get_to(chart.source_family);
    value.at("divisions_per_standard_measure").get_to(chart.divisions_per_standard_measure);
    value.at("beat_zero_audio_offset_seconds").get_to(chart.beat_zero_audio_offset_seconds);
    value.at("measures").get_to(chart.measures);
    value.at("lane_layouts").get_to(chart.lane_layouts);
    value.at("input_profile").get_to(chart.input_profile);
    value.at("semantic_layers").get_to(chart.semantic_layers);
    chart.sound_layer_defaults =
        value.value("sound_layer_defaults", std::vector<sound_layer_default_t>{});
    value.at("bgm_source_lanes").get_to(chart.bgm_source_lanes);
    value.at("bpms").get_to(chart.bpms);
    value.at("pauses").get_to(chart.pauses);
    value.at("warps").get_to(chart.warps);
    value.at("scrolls").get_to(chart.scrolls);
    chart.volumes = value.value("volumes", std::vector<volume_event_t>{});
    chart.sample_sets = value.value("sample_sets", std::vector<sample_set_event_t>{});
    chart.normalize_hitsound_volume = value.value("normalize_hitsound_volume", false);
    chart.normalize_bpm_speed = value.value("normalize_bpm_speed", false);
    value.at("speeds").get_to(chart.speeds);
    if (value.contains("sv_recipes")) {
        value.at("sv_recipes").get_to(chart.sv_recipes);
    } else {
        // Earlier version-1 projects predate durable parametric SV recipes.
        chart.sv_recipes.clear();
    }
    value.at("kiai").get_to(chart.kiai);
    value.at("timing_anchors").get_to(chart.timing_anchors);
    value.at("bookmarks").get_to(chart.bookmarks);
    value.at("sections").get_to(chart.sections);
    value.at("bga_events").get_to(chart.bga_events);
    value.at("sound_channels").get_to(chart.sound_channels);
    value.at("bms_measure_length_projections").get_to(chart.bms_measure_length_projections);
    value.at("bms_bpm_projections").get_to(chart.bms_bpm_projections);
    value.at("bms_pause_projections").get_to(chart.bms_pause_projections);
    value.at("bms_control_tree").get_to(chart.bms_control_tree);
    value.at("active_branch_selection").get_to(chart.active_branch_selection);

}

void to_json(json& value, const project_settings_t& settings) {
    value = json::object();
    if (settings.default_snap) value["default_snap"] = *settings.default_snap;
    if (settings.audio_asset_directory) value["audio_asset_directory"] = *settings.audio_asset_directory;
    if (settings.visual_asset_directory) value["visual_asset_directory"] = *settings.visual_asset_directory;
}
void from_json(const json& value, project_settings_t& settings) {
    if (!value.is_object()) throw std::invalid_argument("Project settings must be an object.");
    settings = {};
    if (value.contains("default_snap") && !value["default_snap"].is_null())
        settings.default_snap = strict_unsigned<std::uint32_t>(value.at("default_snap"));
    if (value.contains("audio_asset_directory") && !value["audio_asset_directory"].is_null())
        settings.audio_asset_directory = value["audio_asset_directory"].get<std::string>();
    if (value.contains("visual_asset_directory") && !value["visual_asset_directory"].is_null())
        settings.visual_asset_directory = value["visual_asset_directory"].get<std::string>();
}

#include "native_project_bms_codec.inc"

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(bookmark_list_order_t, chart, bookmarks)

auto native_project_internal::encode_native_fields(const song_document_t& song) -> json {
    auto value = json{{"schema_version", song.schema_version},
                 {"id", song.id},
                 {"revision", song.revision},
                 {"metadata", song.metadata},
                 {"project_settings", song.settings},
                 {"output_groups", song.output_groups},
                 {"quantization_presets", song.quantization_presets}};
    if (!song.bookmark_orders.empty()) value["bookmark_orders"] = song.bookmark_orders;
    if (!song.chart_order.empty()) value["chart_order"] = song.chart_order;
    return value;
}

auto native_project_internal::encode_native_program(const bms_program_document_t& owner, const song_document_t& song) -> json {
    const auto canonical = bms_program_document_t::from(owner.difficulty(),
        owner.prepared().with_catalog(song), owner.evaluation());
    if (!canonical.value || !canonical.ok()) throw std::invalid_argument("Invalid canonical scoped catalog.");
    json snapshot = **canonical.value;
    write_bms_pool_references(snapshot, "audio_assets", song.audio_assets);
    write_bms_pool_references(snapshot, "visual_assets", song.visual_assets);
    write_bms_pool_references(snapshot, "resources", song.resources);
    return snapshot;
}
auto native_project_internal::encode_native_fields(const bms_program_document_t& owner) -> json {
    return encode_bms_program_fields(owner, owner.prepared());
}
auto native_project_internal::encode_native_program_fields(const bms_program_document_t& owner, const song_document_t& song) -> json {
    auto snapshot = encode_bms_program_fields(owner, owner.prepared().with_catalog(song));
    write_bms_pool_references(snapshot, "audio_assets", song.audio_assets);
    write_bms_pool_references(snapshot, "visual_assets", song.visual_assets);
    write_bms_pool_references(snapshot, "resources", song.resources);
    return snapshot;
}
auto encode_native_song(const song_document_t& song, std::string_view deferred = {}) -> json {
    auto value = encode_native_owner(song, deferred);
    if (!song.prepared_bms_programs.empty()) {
        value["prepared_bms_programs"] = json::array();
        for (const auto& owner : song.prepared_bms_programs) {
            if (!owner) throw std::invalid_argument("Null scoped BMS owner.");
            value["prepared_bms_programs"].push_back(native_project_internal::encode_native_program(*owner, song));
        }
    }
    return value;
}

void to_json(json& value, const song_document_t& song) { value = encode_native_song(song); }

void from_json(const json& value, song_document_t& song) {
    value.at("schema_version").get_to(song.schema_version);
    value.at("id").get_to(song.id);
    value.at("revision").get_to(song.revision);
    value.at("metadata").get_to(song.metadata);
    song.settings = value.value("project_settings", project_settings_t{});
    value.at("audio_assets").get_to(song.audio_assets);
    value.at("visual_assets").get_to(song.visual_assets);
    value.at("resources").get_to(song.resources);
    value.at("midi_assets").get_to(song.midi_assets);
    value.at("generator_recipes").get_to(song.generator_recipes);
    song.sv_recipe_definitions = value.value("sv_recipe_definitions", std::vector<sv_recipe_definition_t>{});
    value.at("storyboards").get_to(song.storyboards);
    value.at("charts").get_to(song.charts);
    for (auto& chart : song.charts) {
        for (auto& recipe : chart.sv_recipes) {
            if (!recipe.definition) continue;
            if (const auto* definition = song.find_sv_recipe_definition(recipe.definition))
                recipe = definition->make_placement(recipe.id, recipe.range, recipe.enabled);
        }
    }
    value.at("output_groups").get_to(song.output_groups);
    value.at("quantization_presets").get_to(song.quantization_presets);
    value.at("export_cuts").get_to(song.export_cuts);
    song.sound_groups = value.value("sound_groups", std::vector<sound_group_t>{});
    song.bookmark_orders = value.value("bookmark_orders", std::vector<bookmark_list_order_t>{});
    song.chart_order = value.value("chart_order", std::vector<chart_id_t>{});
    song.prepared_bms_programs.clear();
    if (value.contains("prepared_bms_programs")) {
        const auto& owners = value.at("prepared_bms_programs");
        if (!owners.is_array()) throw std::invalid_argument("Scoped BMS owners must be an array.");
        for (auto owner : owners) {
            read_bms_pool_references(owner, "audio_assets", song.audio_assets);
            read_bms_pool_references(owner, "visual_assets", song.visual_assets);
            read_bms_pool_references(owner, "resources", song.resources);
            song.prepared_bms_programs.push_back(read_bms_program_document(owner));
        }
    }
}

namespace native_project_internal {
auto encode_native_root(json document) -> json {
    return {{"format", native_project_format}, {"format_version", native_project_format_version},
        {"document", std::move(document)}};
}
auto encode_native_value(const bms_content_item_t& value) -> json { return value; }
auto encode_native_value(const bms_program_node_t& value) -> json { return value; }
auto encode_native_value(const audio_asset_t& value) -> json { return value; }
auto encode_native_value(const visual_asset_t& value) -> json { return value; }
auto encode_native_value(const resource_entry_t& value) -> json { return value; }
auto encode_native_value(const midi_asset_t& value) -> json { return value; }
auto encode_native_value(const generator_recipe_t& value) -> json { return value; }
auto encode_native_value(const sv_recipe_definition_t& value) -> json { return value; }
auto encode_native_value(const storyboard_document_t& value) -> json { return value; }
auto encode_native_value(const chart_document_t& value) -> json { return value; }
auto encode_native_value(const export_cut_t& value) -> json { return value; }
auto encode_native_value(const sound_group_t& value) -> json { return value; }
auto encode_native_value(const measure_chunk_t& value) -> json { return value; }
auto encode_native_value(const lane_layout_segment_t& value) -> json { return value; }
auto encode_native_value(const semantic_layer_t& value) -> json { return value; }
auto encode_native_value(const bgm_source_lane_t& value) -> json { return value; }
auto encode_native_value(const bpm_event_t& value) -> json { return value; }
auto encode_native_value(const pause_event_t& value) -> json { return value; }
auto encode_native_value(const warp_event_t& value) -> json { return value; }
auto encode_native_value(const volume_event_t& value) -> json { return value; }
auto encode_native_value(const sample_set_event_t& value) -> json { return value; }
auto encode_native_value(const scroll_event_t& value) -> json { return value; }
auto encode_native_value(const speed_event_t& value) -> json { return value; }
auto encode_native_value(const sv_recipe_t& value) -> json { return value; }
auto encode_native_value(const kiai_event_t& value) -> json { return value; }
auto encode_native_value(const timing_anchor_t& value) -> json { return value; }
auto encode_native_value(const bookmark_t& value) -> json { return value; }
auto encode_native_value(const section_t& value) -> json { return value; }
auto encode_native_value(const bga_event_t& value) -> json { return value; }
auto encode_native_value(const sound_channel_t& value) -> json { return value; }
auto encode_native_value(const note_t& value) -> json { return value; }
auto encode_native_value(const bgm_event_t& value) -> json { return value; }
auto encode_native_value(const song_document_t& value) -> json { return value; }
auto encode_native_fields(const measure_chunk_t& value) -> json {
    return {{"id", value.id}, {"definition", value.definition}};
}
} // namespace native_project_internal

namespace {

template <typename enum_t> auto is_enum_at_most(enum_t value, enum_t maximum) -> bool {
    using underlying_t = std::underlying_type_t<enum_t>;
    const auto numeric = static_cast<underlying_t>(value);
    return numeric >= 0 && numeric <= static_cast<underlying_t>(maximum);
}

auto is_valid_provenance(const source_provenance_t& provenance) -> bool {
    return (static_cast<std::size_t>(provenance.family) < format_family_count);
}

auto is_valid_encoding(const encoding_provenance_t& encoding) -> bool {
    return is_enum_at_most(encoding.detected, text_encoding_t::windows_1252) &&
           (!encoding.user_override.has_value() ||
            is_enum_at_most(*encoding.user_override, text_encoding_t::windows_1252));
}

auto is_valid_metadata(const format_metadata_t& metadata) -> bool {
    return (static_cast<std::size_t>(metadata.family) < format_family_count) &&
           is_valid_encoding(metadata.encoding);
}

auto is_valid_quantization_preset(const quantization_preset_t& preset) -> bool {
    return !preset.name.empty() &&
           text_util::is_valid_bounded_text(preset.name, quantization_preset_t::maximum_name_bytes) &&
           preset.divisions > 0 &&
           is_enum_at_most(preset.space, quantization_space_t::authored_measure) &&
           is_enum_at_most(preset.tie, quantization_tie_t::reject) &&
           is_enum_at_most(preset.holds, quantization_hold_t::both_endpoints);
}

auto is_valid_quantization_presets(const std::vector<quantization_preset_t>& presets) -> bool {
    if (presets.size() > quantization_preset_t::maximum_count) return false;
    std::set<std::string_view> names;
    for (const auto& preset : presets)
        if (!is_valid_quantization_preset(preset) || !names.insert(preset.name).second) return false;
    return true;
}

auto is_valid_control_node(const bms_control_node_t& root, std::size_t maximum_depth) -> bool {
    std::vector<std::pair<const bms_control_node_t*, std::size_t>> pending{{&root, 1}};
    while (!pending.empty()) {
        const auto [node, depth] = pending.back();
        pending.pop_back();
        if (depth > maximum_depth || !is_enum_at_most(node->kind, bms_control_kind_t::skip) ||
            !is_enum_at_most(node->line_ending, bms_line_ending_t::cr) ||
            (node->close_line_ending.has_value() &&
             !is_enum_at_most(*node->close_line_ending, bms_line_ending_t::cr))) {
            return false;
        }
        for (const auto& child : node->children) {
            pending.emplace_back(&child, depth + 1);
        }
    }
    return true;
}

auto is_valid_resource_enum_domains(const song_document_t& song) -> bool {
    for (const auto& resource : song.resources) {
        if (!is_valid_provenance(resource.provenance) ||
            !std::ranges::all_of(resource.roles,
                                 [](auto role) { return is_enum_at_most(role, resource_role_t::preview); }) ||
            !std::ranges::all_of(resource.target_identities, [](const auto& identity) {
                return (static_cast<std::size_t>(identity.family) < format_family_count);
            })) {
            return false;
        }
    }
    return true;
}

auto is_valid_chart_layout_domains(const chart_document_t& chart) -> bool {
    if (!(static_cast<std::size_t>(chart.source_family) < format_family_count) ||
        !std::ranges::all_of(chart.metadata.format_groups, is_valid_metadata)) {
        return false;
    }
    for (const auto& segment : chart.lane_layouts) {
        for (const auto& lane : segment.layout.lanes) {
            if (!is_enum_at_most(lane.role, lane_role_t::foot_pedal) ||
                !is_enum_at_most(lane.stage, stage_group_t::right) ||
                !is_enum_at_most(lane.glyph, lane_glyph_t::arrow_center) ||
                !is_enum_at_most(lane.key_color, lane_key_color_t::pms_red)) {
                return false;
            }
        }
    }
    return std::ranges::all_of(chart.input_profile.bindings, [](const auto& binding) {
        return is_enum_at_most(binding.key, physical_key_t::key_m);
    });
}

auto is_valid_chart_measure_domains(const chart_document_t& chart) -> bool {
    for (const auto& measure : chart.measures) {
        for (const auto& note : measure.notes) {
            if (!is_enum_at_most(note.kind, note_kind_t::fake) ||
                !is_valid_provenance(note.provenance)) {
                return false;
            }
        }
        if (!std::ranges::all_of(measure.bgm_events, [](const auto& bgm) {
                return is_valid_provenance(bgm.provenance);
            })) {
            return false;
        }
    }
    return true;
}

auto is_valid_chart_timing_domains(const chart_document_t& chart) -> bool {
    if (!std::ranges::all_of(chart.bpms, [](const auto& event) {
            return is_valid_provenance(event.provenance);
        })) {
        return false;
    }
    if (!std::ranges::all_of(chart.pauses, [](const auto& pause) {
            return is_enum_at_most(pause.kind, pause_kind_t::delay) &&
                   is_enum_at_most(pause.source_unit, pause_unit_t::beats) &&
                   is_valid_provenance(pause.provenance);
        })) {
        return false;
    }
    if (!std::ranges::all_of(chart.bms_pause_projections, [](const auto& projection) {
            return is_enum_at_most(projection.imported_kind, pause_kind_t::delay) &&
                   is_enum_at_most(projection.imported_source_unit, pause_unit_t::beats);
        })) {
        return false;
    }
    return std::ranges::all_of(chart.warps, [](const auto& warp) {
        return is_enum_at_most(warp.source_encoding, warp_provenance_t::negative_stop) &&
               is_valid_provenance(warp.provenance);
    });
}

auto is_valid_chart_effect_domains(const chart_document_t& chart) -> bool {
    const auto valid_control = [](const auto& event) { return is_valid_provenance(event.provenance); };
    if (!std::ranges::all_of(chart.volumes, valid_control) ||
        !std::ranges::all_of(chart.sample_sets, valid_control)) return false;
    if (!std::ranges::all_of(chart.scrolls, [](const auto& item) {
            return is_valid_provenance(item.provenance);
        }) ||
        !std::ranges::all_of(chart.speeds, [](const auto& item) {
            return is_valid_provenance(item.provenance);
        })) {
        return false;
    }
    if (!std::ranges::all_of(chart.sv_recipes, [](const auto& recipe) {
            return is_known_sv_recipe_output(recipe.output) &&
                   is_enum_at_most(recipe.curve, sv_recipe_curve_t::lua_expression) &&
                   is_enum_at_most(recipe.sampling.mode, sv_recipe_sampling_mode_t::adaptive) &&
                   is_enum_at_most(recipe.repeat.kind, sv_recipe_repeat_kind_t::each_note) &&
                   is_enum_at_most(recipe.after_end, sv_recipe_after_end_t::keep_last) &&
                   (!recipe.lua || is_enum_at_most(recipe.lua->mode, sv_recipe_lua_mode_t::ordered));
        })) {
        return false;
    }
    return std::ranges::all_of(chart.kiai, [](const auto& item) {
        return is_valid_provenance(item.provenance);
    });
}

auto is_valid_chart_visual_domains(const chart_document_t& chart) -> bool {
    const auto valid_anchor = [](const auto& item) {
        return is_enum_at_most(item.anchor, marker_anchor_t::audio_time);
    };
    if (!std::ranges::all_of(chart.bookmarks, valid_anchor) ||
        !std::ranges::all_of(chart.sections, valid_anchor)) {
        return false;
    }
    if (!std::ranges::all_of(chart.bga_events, [](const auto& event) {
            return is_enum_at_most(event.kind, visual_event_kind_t::layer2) &&
                   is_valid_provenance(event.provenance);
        })) {
        return false;
    }
    return std::ranges::all_of(chart.sound_channels, [](const auto& channel) {
        return std::ranges::all_of(channel.events, [](const auto& event) {
            return is_valid_provenance(event.provenance);
        });
    });
}

auto is_valid_chart_enum_domains(const chart_document_t& chart, std::size_t maximum_depth) -> bool {
    return is_valid_chart_layout_domains(chart) && is_valid_chart_measure_domains(chart) &&
           is_valid_chart_timing_domains(chart) && is_valid_chart_effect_domains(chart) &&
           is_valid_chart_visual_domains(chart) &&
           (!chart.bms_control_tree.has_value() ||
            is_valid_control_node(*chart.bms_control_tree, maximum_depth));
}

template<class Value> auto is_valid_bms_content_domains(const Value& value, std::size_t maximum_depth) -> bool {
    if constexpr (std::same_as<Value, bms_native_content_t>) {
        return std::visit([&](const auto& event) {
            chart_document_t chart;
            chart.measures.emplace_back();
            native_events<std::remove_cvref_t<decltype(event)>>(chart).push_back(event);
            return is_valid_chart_enum_domains(chart, maximum_depth);
        }, value.payload());
    } else if constexpr (std::same_as<Value, bms_note_content_t>) {
        return is_enum_at_most(value.kind, note_kind_t::fake);
    } else if constexpr (std::same_as<Value, bms_bga_content_t>) {
        return is_enum_at_most(value.kind, visual_event_kind_t::layer2);
    } else if constexpr (std::same_as<Value, bms_timing_definition_t> || std::same_as<Value, bms_timing_reference_t>) {
        return is_enum_at_most(value.kind, bms_timing_definition_kind_t::scroll);
    } else if constexpr (std::same_as<Value, bms_resource_declaration_t>) {
        return is_enum_at_most(value.name_space, bms_resource_namespace_t::bmp);
    } else if constexpr (std::same_as<Value, bms_metadata_declaration_t>) {
        return is_enum_at_most(value.field, bms_metadata_field_t::preview);
    } else if constexpr (std::same_as<Value, bms_text_t>) {
        return is_enum_at_most(value.encoding, text_encoding_t::windows_1252);
    } else return true;
}
auto is_valid_bms_node_domains(const bms_program_node_t& node, std::size_t maximum_depth) -> bool {
    if (const auto* text = std::get_if<bms_text_t>(&node.value))
        return is_enum_at_most(text->encoding, text_encoding_t::windows_1252);
    if (const auto* arm = std::get_if<bms_case_scope_t>(&node.value))
        return std::ranges::all_of(arm->skips, [](const auto& skip) { return is_valid_provenance(skip.provenance); });
    const auto* content = std::get_if<bms_chart_content_t>(&node.value);
    if (!content) return true;
    return std::ranges::all_of(content->items, [&](const auto& item) {
        return is_valid_provenance(item.provenance) && std::visit([&](const auto& value) {
            return is_valid_bms_content_domains(value, maximum_depth);
        }, item.value);
    });
}
auto is_valid_bms_owner_domains(const bms_program_document_t& owner, std::size_t maximum_depth) -> bool {
    const auto& prepared = owner.prepared();
    song_document_t pools{.audio_assets = prepared.audio_assets, .visual_assets = prepared.visual_assets,
        .resources = prepared.resources};
    chart_document_t layout;
    if (prepared.lane_profile) {
        layout.lane_layouts.push_back({.layout = prepared.lane_profile->layout});
        layout.input_profile = prepared.lane_profile->input;
    }
    return is_valid_encoding(prepared.source) && is_valid_resource_enum_domains(pools) && is_valid_chart_layout_domains(layout) &&
        std::ranges::all_of(pools.visual_assets, [](const auto& asset) {
            return is_enum_at_most(asset.kind, asset_kind_t::midi);
        }) && std::ranges::all_of(prepared.program.nodes(), [&](const auto& node) {
            return is_valid_bms_node_domains(node, maximum_depth);
        });
}

auto is_valid_generated_chart_domains(const song_document_t& song,std::size_t maximum_depth) -> bool {
    for (const auto& recipe:song.generator_recipes) {
        chart_document_t sv;
        for (const auto& binding : recipe.generated_scrolls) sv.scrolls.push_back(binding.value);
        for (const auto& binding : recipe.generated_sv_recipes) sv.sv_recipes.push_back(binding.value);
        if (!is_valid_chart_enum_domains(sv, maximum_depth)) return false;
        for (const auto& binding:recipe.generated_charts) {
            chart_document_t chart;
            binding.content.apply_to(chart);
            if (!is_valid_chart_enum_domains(chart,maximum_depth)) return false;
        }
    }
    return true;
}

auto is_valid_enum_domains(const song_document_t& song, std::size_t maximum_depth) -> bool {
    if (!is_valid_generated_chart_domains(song,maximum_depth)) return false;
    if (!std::ranges::all_of(song.metadata.format_groups, is_valid_metadata) ||
        !is_valid_resource_enum_domains(song) ||
        !is_valid_quantization_presets(song.quantization_presets)) {
        return false;
    }
    if (!std::ranges::all_of(
            song.visual_assets,
            [](const auto& asset) { return is_enum_at_most(asset.kind, asset_kind_t::midi); }) ||
        !std::ranges::all_of(song.output_groups, [](const auto& group) {
            const bool valid_policy = !group.stepmania || group.stepmania->has_known_settings();
            return static_cast<std::size_t>(group.family) < format_family_count &&
                   is_enum_at_most(group.destination_kind, output_destination_kind_t::file) &&
                   is_enum_at_most(group.existing_files, existing_files_policy_t::keep) &&
                   valid_policy &&
                   (!group.bms.encoding || is_enum_at_most(*group.bms.encoding, text_encoding_t::windows_1252)) &&
                   (group.family != format_family_t::stepmania || group.stepmania.has_value());
        })) {
        return false;
    }
    return std::ranges::all_of(song.charts, [&](const auto& chart) {
        return is_valid_chart_enum_domains(chart, maximum_depth);
    }) && std::ranges::all_of(song.prepared_bms_programs, [&](const auto& owner) {
        return owner && is_valid_bms_owner_domains(*owner, maximum_depth);
    });
}

auto is_signed_numeric_field(std::string_view key, bool signed_array) -> bool {
    return key == "numerator" || key == "selected_value" || key == "value" ||
           key == "audio_milliseconds" || key == "start_time_ms" || key == "end_time_ms" ||
           key == "loop_start_time_ms" || signed_array;
}

auto is_uint32_schema_field(std::string_view key) -> bool {
    constexpr std::array fields = {
        std::string_view{"sample_rate"}, std::string_view{"channels"}, std::string_view{"width"},
        std::string_view{"height"}, std::string_view{"display_order"},
        std::string_view{"split_after_column"}, std::string_view{"focused_stage"},
        std::string_view{"stage_count"}, std::string_view{"retained_effect_bits"},
        std::string_view{"schema_version"}, std::string_view{"fixed_point_count"},
        std::string_view{"max_points"}, std::string_view{"api_version"},
        std::string_view{"emission_count"}, std::string_view{"mp3_bitrate_kbps"},
    };
    return std::ranges::find(fields, key) != fields.end();
}

auto is_unsigned_fits_schema_field(std::string_view key, json::number_unsigned_t number) -> bool {
    const auto at_most = [number](std::uint64_t maximum) { return number <= maximum; };
    if ((key == "red" || key == "green" || key == "blue" || key == "alpha" ||
         key == "value_count" || key == "channel" || key == "note") &&
        !at_most(std::numeric_limits<std::uint8_t>::max())) {
        return false;
    }
    if (key == "ticks_per_quarter" && !at_most(std::numeric_limits<std::uint16_t>::max())) {
        return false;
    }
    return !is_uint32_schema_field(key) || at_most(std::numeric_limits<std::uint32_t>::max());
}

auto strict_numeric_shape(const json& value, std::string_view key = {}, bool signed_array = false)
    -> bool {
    if (key == "x" || key == "y" || key == "ogg_quality") {
        return value.is_number_float() && std::isfinite(value.get<double>());
    }
    if (key == "from" || key == "to") {
        return value.is_array() && std::ranges::all_of(value, [](const auto& component) {
                   return component.is_number_float() &&
                          std::isfinite(component.template get<double>());
               });
    }
    if (value.is_number_float()) {
        return false;
    }
    if (value.is_number_integer() && !value.is_number_unsigned()) {
        return is_signed_numeric_field(key, signed_array);
    }
    if (value.is_number_unsigned()) {
        const auto number = value.get<json::number_unsigned_t>();
        const auto signed_field = is_signed_numeric_field(key, signed_array) && key != "numerator";
        if (signed_field && number > static_cast<json::number_unsigned_t>(
                                         std::numeric_limits<std::int64_t>::max())) {
            return false;
        }
        return is_unsigned_fits_schema_field(key, number);
    }
    if (value.is_array()) {
        const auto elements_are_signed = key == "audio_millisecond_span";
        return std::ranges::all_of(value, [&](const auto& element) {
            return strict_numeric_shape(element, {}, elements_are_signed);
        });
    }
    if (value.is_object()) {
        return std::ranges::all_of(value.items(), [&](const auto& item) {
            return strict_numeric_shape(item.value(), item.key(), false);
        });
    }
    return true;
}

enum class schema_shape_context_t {
    ordinary,
    storyboards,
    storyboard_entry,
    charts,
    chart_entry,
    bgm_events,
    bgm_event_entry,
};

auto schema_shape_equal(const json& input, const json& canonical,
                       schema_shape_context_t context) -> bool;

auto is_allows_legacy_generator_shape(const json& input, const json& canonical) -> bool {
    std::size_t missing{};
    for (const auto key : {"generated_charts", "generated_scrolls", "generated_sv_recipes"})
        if (!input.contains(key) && canonical.contains(key) && canonical.at(key).empty()) ++missing;
    return missing != 0 && input.size() + missing == canonical.size();
}

auto can_use_legacy_chart_shape(const json& input, const json& canonical) -> bool {
    if (input.contains("volumes") != input.contains("sample_sets")) return false;
    std::size_t missing = input.contains("volumes") ? 0 : 2;
    if (!input.contains("sv_recipes") && canonical.contains("sv_recipes") &&
        canonical.at("sv_recipes").empty()) ++missing;
    return missing != 0 && input.size() + missing == canonical.size();
}

auto is_allows_legacy_object_shape(const json& input, const json& canonical,
                                schema_shape_context_t context) -> bool {
    if (is_allows_legacy_generator_shape(input, canonical)) return true;
    if (context == schema_shape_context_t::chart_entry && can_use_legacy_chart_shape(input, canonical))
        return true;
    if (input.size() + 1 != canonical.size()) {
        return false;
    }
    // Output-group flattening is additive; an absent choice keeps preserve semantics.
    if (!input.contains("flatten_bms_branches") && canonical.contains("flatten_bms_branches"))
        return canonical.at("flatten_bms_branches") == false;
    if (input.contains("schema_version") && !input.contains("sv_recipe_definitions") &&
        canonical.contains("sv_recipe_definitions") && canonical.at("sv_recipe_definitions").empty()) return true;
    if (context == schema_shape_context_t::storyboard_entry) {
        return !input.contains("model") && canonical.contains("model") &&
               canonical.at("model").is_null();
    }
    if (context == schema_shape_context_t::bgm_event_entry) {
        return !input.contains("end") && canonical.contains("end");
    }
    // Lane definitions saved before key colors existed; derived on load.
    return !input.contains("key_color") && canonical.contains("key_color");
}

auto object_child_context(std::string_view key) -> schema_shape_context_t {
    if (key == "storyboards") {
        return schema_shape_context_t::storyboards;
    }
    if (key == "charts") {
        return schema_shape_context_t::charts;
    }
    if (key == "bgm_events") {
        return schema_shape_context_t::bgm_events;
    }
    return schema_shape_context_t::ordinary;
}

auto array_child_context(schema_shape_context_t context) -> schema_shape_context_t {
    if (context == schema_shape_context_t::storyboards) {
        return schema_shape_context_t::storyboard_entry;
    }
    if (context == schema_shape_context_t::charts) {
        return schema_shape_context_t::chart_entry;
    }
    if (context == schema_shape_context_t::bgm_events) {
        return schema_shape_context_t::bgm_event_entry;
    }
    return schema_shape_context_t::ordinary;
}

auto object_schema_shape_equal(const json& input, const json& canonical,
                              schema_shape_context_t context) -> bool {
    if (!input.is_object() || !canonical.is_object()) {
        return false;
    }
    // Both JSON objects iterate in key order. Only legacy records with
    // omitted fields need individual lookups.
    if (input.size() == canonical.size()) {
        auto expected = canonical.begin();
        for (auto item = input.begin(); item != input.end(); ++item, ++expected) {
            if (item.key() != expected.key() ||
                !schema_shape_equal(*item, *expected, object_child_context(item.key())))
                return false;
        }
        return true;
    }
    if (!is_allows_legacy_object_shape(input, canonical, context)) {
        return false;
    }
    for (const auto& [key, value] : input.items()) {
        const auto expected = canonical.find(key);
        if (expected == canonical.end() ||
            !schema_shape_equal(value, *expected, object_child_context(key))) {
            return false;
        }
    }
    return true;
}

auto array_schema_shape_equal(const json& input, const json& canonical,
                             schema_shape_context_t context) -> bool {
    if (!input.is_array() || !canonical.is_array() || input.size() != canonical.size()) {
        return false;
    }
    const auto child_context = array_child_context(context);
    for (std::size_t index = 0; index < input.size(); ++index) {
        if (!schema_shape_equal(input[index], canonical[index], child_context)) {
            return false;
        }
    }
    return true;
}

auto schema_shape_equal(const json& input, const json& canonical,
                       schema_shape_context_t context = schema_shape_context_t::ordinary) -> bool {
    if (input.is_object() || canonical.is_object()) {
        return object_schema_shape_equal(input, canonical, context);
    }
    if (input.is_array() || canonical.is_array()) {
        return array_schema_shape_equal(input, canonical, context);
    }
    return true;
}

// Reject provably oversized authored charts before allocating a JSON tree for
// every note. Count only the note and its always-present direct children. The
// exact check below still covers nested fields and the rest of the document.
auto can_fit_note_nodes(const song_document_t& song, std::size_t maximum_nodes) -> bool {
    static const auto minimum_nodes = 1 + json(note_t{}).size();
    auto remaining = maximum_nodes / minimum_nodes;
    for (const auto& chart : song.charts) {
        for (const auto& measure : chart.measures) {
            if (measure.notes.size() > remaining) return false;
            remaining -= measure.notes.size();
        }
    }
    return true;
}

auto consume_json_nodes(const json& root, std::size_t& remaining, std::size_t maximum_depth,
                        std::size_t first_depth)
    -> bool {
    std::vector<std::pair<const json*, std::size_t>> pending{{&root, first_depth}};
    while (!pending.empty()) {
        const auto [value, depth] = pending.back();
        pending.pop_back();
        if (remaining == 0 ||
            ((value->is_array() || value->is_object()) && depth > maximum_depth)) {
            return false;
        }
        --remaining;
        if (value->is_array()) {
            for (const auto& item : *value) {
                pending.emplace_back(&item, depth + 1);
            }
        } else if (value->is_object()) {
            for (const auto& [key, item] : value->items()) {
                (void)key;
                pending.emplace_back(&item, depth + 1);
            }
        }
    }
    return true;
}
auto is_json_nodes_within(const json& root, std::size_t maximum_nodes, std::size_t maximum_depth) -> bool {
    return consume_json_nodes(root, maximum_nodes, maximum_depth, 1);
}

class native_project_writer_t {
  public:
    explicit native_project_writer_t(native_project_limits_t limits)
        : limits_(limits), remaining_nodes_(limits.maximum_json_nodes) {}

    auto write(const song_document_t& song) -> std::string {
        const auto root = native_project_internal::encode_native_root(encode_native_song(song, "charts"));
        count(root, 1);
        write_object(root, "document", [&] {
            write_object(root.at("document"), "charts", [&] {
                write_array(song.charts, [&](const chart_document_t& chart) {
                    const auto fields = encode_native_owner(chart, "measures");
                    count(fields, 4);
                    write_object(fields, "measures", [&] {
                        write_array(chart.measures, [&](const measure_chunk_t& measure) {
                            write_measure(measure);
                        });
                    });
                });
            });
        });
        append("\n");
        return std::move(bytes_);
    }

  private:
    void count(const json& value, std::size_t depth) {
        count_wire(value, depth);
        count_materialized(value, remaining_dom_nodes_);
    }

    void count_wire(const json& value, std::size_t depth) {
        if (!consume_json_nodes(value, remaining_nodes_, limits_.maximum_nesting_depth, depth))
            throw std::length_error("native project exceeds the configured JSON node or nesting-depth limit");
    }

    static void count_materialized(const json& value, std::size_t& remaining) {
        if (!consume_json_nodes(value, remaining, std::numeric_limits<std::size_t>::max(), 1))
            throw std::length_error("native project exceeds the retained JSON node budget");
    }

    void write_measure(const measure_chunk_t& measure) {
        const auto fields = encode_native_owner(measure, "notes");
        count(fields, 6);
        auto reader_scratch_nodes = remaining_dom_nodes_;
        write_object(fields, "notes", [&] {
            write_array(measure.notes, [&](const note_t& note) {
                const json value = note;
                count_wire(value, 8);
                count_materialized(value, reader_scratch_nodes);
                append(value.dump());
            });
        });
    }

    void append(std::string_view bytes) {
        if (bytes.size() > limits_.maximum_source_bytes - bytes_.size())
            throw std::length_error("serialized native project exceeds the configured byte limit");
        bytes_.append(bytes);
    }

    template<class Write>
    void write_object(const json& fields, std::string_view deferred, Write write) {
        append("{");
        bool first = true;
        for (const auto& [key, value] : fields.items()) {
            if (!std::exchange(first, false)) append(",");
            append(json(key).dump());
            append(":");
            if (key == deferred) write();
            else append(value.dump());
        }
        append("}");
    }

    template<class Range, class Write>
    void write_array(const Range& values, Write write) {
        append("[");
        bool first = true;
        for (const auto& value : values) {
            if (!std::exchange(first, false)) append(",");
            write(value);
        }
        append("]");
    }

    native_project_limits_t limits_;
    std::size_t remaining_nodes_;
    std::size_t remaining_dom_nodes_{native_project_limits_t::maximum_materialized_json_nodes};
    std::string bytes_;
};




auto native_graph_diagnostics(const song_document_t& song) -> diagnostic_list_t {
    auto diagnostics = validate_document(song);
    if (song.prepared_bms_programs.empty() || diagnostic_queries::has_errors(diagnostics)) return diagnostics;
    auto probe = song;
    for (auto& owner : probe.prepared_bms_programs) {
        auto copy = bms_program_document_t::from(owner->difficulty(), owner->prepared().with_catalog(song), owner->evaluation());
        if (!copy.value || !copy.ok()) {
            diagnostics.push_back(error(diagnostic_code_t::invalid_binding, "Scoped native validation cannot rebuild its owner."));
            return diagnostics;
        }
        owner = std::move(*copy.value);
    }
    // Reuse the bounded publication validator with equal semantic before/after
    // values: pre-existing missing bindings/collisions stay intact, while every
    // reachable alternative still receives graph and exact-geometry validation.
    auto alternatives = validate_bms_program_publication(song, probe);
    diagnostics.insert(diagnostics.end(), alternatives.begin(), alternatives.end());
    return diagnostics;
}

auto graph_diagnostic_text(const diagnostic_t& diagnostic) -> std::string {
    auto message = diagnostic.message;
    if (diagnostic.object.has_value()) {
        message += " (object " + std::to_string(diagnostic.object->value) + ")";
    }
    return message;
}

auto migration_diagnostic_code(failure_code_t status)
    -> native_project_diagnostic_code_t {
    switch (status) {
    case failure_code_t::invalid_request:
        return native_project_diagnostic_code_t::malformed_json;
    case failure_code_t::invalid_data:
        return native_project_diagnostic_code_t::invalid_document;
    default:
        return native_project_diagnostic_code_t::unsupported_version;
    }
}

} // namespace

auto native_project_internal::validate_native_document(const song_document_t& song, native_project_limits_t limits)
    -> std::vector<native_project_diagnostic_t> {
    native_project_write_outcome_t result;
    if (song.schema_version < 2 || song.schema_version > native_project_schema_version) {
        result.diagnostics.push_back(
            {diagnostic_severity_t::error, native_project_diagnostic_code_t::unsupported_version,
             "document schema version is unsupported", "$.document.schema_version"});
        return result.diagnostics;
    }
    if (!is_valid_enum_domains(song, limits.maximum_nesting_depth)) {
        result.diagnostics.push_back(
            {diagnostic_severity_t::error, native_project_diagnostic_code_t::invalid_document,
             "document contains an enum value outside the native-project schema", "$.document"});
    }
    if (!result.ok()) {
        return result.diagnostics;
    }
    const auto validation = native_graph_diagnostics(song);
    for (const auto& diagnostic : validation) {
        if (diagnostic.severity == diagnostic_severity_t::error) {
            result.diagnostics.push_back({diagnostic.severity,
                                          native_project_diagnostic_code_t::invalid_document,
                                          graph_diagnostic_text(diagnostic), "$.document"});
        }
    }
    return result.diagnostics;
}

auto write_native_project(const song_document_t& song, native_project_limits_t limits)
    -> native_project_write_outcome_t {
    native_project_write_outcome_t result{};
    result.diagnostics = native_project_internal::validate_native_document(song, limits);
    if (!result.ok()) return result;
    const auto node_limit_failure = []() -> native_project_write_outcome_t {
        return {.diagnostics = {{diagnostic_severity_t::error, native_project_diagnostic_code_t::resource_limit,
            "native project exceeds the configured JSON node or nesting-depth limit", "$"}}};
    };
    try {
        if (!can_fit_note_nodes(song, limits.maximum_json_nodes)) {
            return node_limit_failure();
        }
        if (song.schema_version == native_project_schema_version) {
            result.value = native_project_writer_t{limits}.write(song);
            return result;
        }
        const auto legacy_nodes = std::min(limits.maximum_json_nodes,
                                           native_project_limits_t::maximum_materialized_json_nodes);
        if (!can_fit_note_nodes(song, legacy_nodes)) return node_limit_failure();
        json serialized_document = song;
        if (song.schema_version < native_project_schema_version) {
            const auto migrated = native_project_internal::migrate_document(
                serialized_document, native_project_schema_version,
                native_project_internal::default_migrations());
            if (!migrated) {
                result.diagnostics.push_back(
                    {diagnostic_severity_t::error,
                     native_project_diagnostic_code_t::invalid_document,
                     "native project schema migration failed: " + migrated.error().message,
                     "$.document.schema_version"});
                return result;
            }
        }
        const auto root = native_project_internal::encode_native_root(std::move(serialized_document));
        if (!is_json_nodes_within(root, legacy_nodes, limits.maximum_nesting_depth)) {
            return node_limit_failure();
        }
        auto bytes = root.dump();
        bytes.push_back('\n');
        if (bytes.size() > limits.maximum_source_bytes) {
            result.diagnostics.push_back(
                {diagnostic_severity_t::error, native_project_diagnostic_code_t::resource_limit,
                 "serialized native project exceeds the configured byte limit", "$"});
            return result;
        }
        result.value = std::move(bytes);
    } catch (const std::length_error& exception) {
        result.diagnostics.push_back({diagnostic_severity_t::error, native_project_diagnostic_code_t::resource_limit,
                                      exception.what(), "$"});
    } catch (const std::exception& exception) {
        result.diagnostics.push_back(
            {diagnostic_severity_t::error, native_project_diagnostic_code_t::serialization_failure,
             std::string("native project serialization failed: ") + exception.what(), "$"});
    }
    return result;
}

#include "native_project_bms_migration.inc"

namespace {
auto finish_native_project_parse(native_project_parse_outcome_t parsed, native_project_limits_t limits)
    -> native_project_parse_outcome_t {
    if (!parsed.value || !parsed.ok()) return parsed;
    auto song = std::move(*parsed.value);
    std::vector<chart_id_t> legacy;
    for (const auto& chart : song.charts)
        if (chart.source_family == format_family_t::bms) legacy.push_back(chart.id);
    for (const auto id : legacy) {
        auto migrated = prepare_native_bms_migration_impl(song, id, id_ceiling_t<object_id_t>::from(song).next(), limits);
        if (!migrated.value || !migrated.ok()) return migrated;
        song = std::move(*migrated.value);
    }
    if (!legacy.empty()) {
        for (auto& group : song.metadata.format_groups)
            if (group.family == format_family_t::bms) group.encoding.original_bytes.reset();
    }
    parsed.value = std::move(song);
    return parsed;
}
} // namespace

auto parse_native_project(std::string_view bytes, native_project_limits_t limits) -> native_project_parse_outcome_t {
    return finish_native_project_parse(native_project_internal::build_native_project_parse(bytes, limits,
        native_project_schema_version, native_project_internal::default_migrations()), limits);
}

namespace native_project_internal {

namespace {
auto has_native_note_shape(const json& value, const note_t& note) -> bool {
    // These fields are the only variable containers in a native note.
    if (note.end || note.sound_channel_event || note.osu_hitsample || !note.semantic_layers.empty())
        return schema_shape_equal(value, json(note));
    static const json plain_note = note_t{};
    return schema_shape_equal(value, plain_note);
}

auto decode_measure_notes(const json& wire) -> measure_notes_t {
    if (!wire.is_array()) throw std::invalid_argument("Invalid native measure notes.");
    measure_notes_t notes;
    notes.reserve(wire.size());
    for (const auto& value : wire) {
        if (!strict_numeric_shape(value))
            throw std::invalid_argument("Invalid exact numeric field in native note.");
        const auto note = value.get<note_t>();
        if (!has_native_note_shape(value, note))
            throw std::invalid_argument("Invalid native note field shape.");
        notes.push_back(note);
    }
    return notes;
}

struct native_read_state_t {
    using event_t = json::parse_event_t;
    native_project_limits_t limits;
    std::array<std::string, 7> keys{};
    std::array<event_t, 6> containers{};
    std::size_t dom_nodes{};
    std::size_t wire_nodes{};

    // Count every wire value once, including values later replaced by packed
    // arrays. Only the retained DOM budget recovers space after each measure.
    void count_node(std::size_t depth, bool container) {
        if (container && depth >= limits.maximum_nesting_depth)
            throw std::length_error("native project exceeds the configured nesting-depth limit");
        if (++wire_nodes > limits.maximum_json_nodes)
            throw std::length_error("native project exceeds the configured JSON node limit");
        if (++dom_nodes > native_project_limits_t::maximum_materialized_json_nodes)
            throw std::length_error("native project exceeds the retained JSON node budget");
    }

    auto is_authored_measure() const -> bool {
        return keys[1] == "document" && keys[2] == "charts" && keys[4] == "measures" &&
               containers[1] == event_t::object_start && containers[2] == event_t::array_start &&
               containers[3] == event_t::object_start && containers[4] == event_t::array_start &&
               containers[5] == event_t::object_start;
    }
};

// SAX callbacks report array boundaries after consuming the opening/closing
// delimiter. Expose the read cursor without copying the project into a stream.
class native_input_t final : public std::streambuf {
  public:
    explicit native_input_t(std::string_view bytes) {
        // setg takes mutable pointers even for a read-only get area.
        auto* begin = const_cast<char*>(bytes.data());
        setg(begin, begin, begin + bytes.size());
    }
    auto offset() const -> std::size_t { return static_cast<std::size_t>(gptr() - eback()); }
};

class native_note_index_t final : public nlohmann::json_sax<json> {
  public:
    native_note_index_t(std::string_view bytes, native_project_limits_t limits)
        : bytes_(bytes), input_(bytes), state_{limits} {}

    auto read(std::vector<measure_notes_t>& decoded, std::size_t workers) -> std::optional<json> {
        std::istream stream(&input_);
        if (!json::sax_parse(stream, this) || arrays_.empty()) return {};
        // One compact project plus one temporary array per worker must fit
        // the same JSON budget as the sequential reader.
        const auto available = native_project_limits_t::maximum_materialized_json_nodes - state_.dom_nodes;
        workers = std::min({workers, arrays_.size(), available / largest_array_});
        if (workers < 2) return {};
        // Avoid copying a large non-note payload to optimize a few measures.
        constexpr std::size_t maximum_compact_bytes = 64 * 1024 * 1024;
        if (bytes_.size() - skipped_ > maximum_compact_bytes) return {};
        auto root = parse_without_notes();
        if (!mark_arrays(root)) return {};
        decoded = decode_arrays(workers);
        return root;
    }

    auto null() -> bool override { return scalar(); }
    auto boolean(bool) -> bool override { return scalar(); }
    auto number_integer(number_integer_t) -> bool override { return scalar(); }
    auto number_unsigned(number_unsigned_t) -> bool override { return scalar(); }
    auto number_float(number_float_t, const string_t&) -> bool override { return scalar(); }
    auto string(string_t&) -> bool override { return scalar(); }
    auto binary(binary_t&) -> bool override { return false; }
    auto parse_error(std::size_t, const std::string&, const nlohmann::detail::exception&)
        -> bool override { return false; }
    auto key(string_t& name) -> bool override {
        if (depth_ < state_.keys.size()) state_.keys[depth_] = name;
        return true;
    }
    auto start_object(std::size_t) -> bool override { return start(event_t::object_start); }
    auto start_array(std::size_t) -> bool override {
        if (depth_ == 6 && state_.keys[6] == "notes" && state_.is_authored_measure()) {
            if (measure_scratch_ || input_.offset() == 0) return false;
            start_ = input_.offset() - 1;
            if (bytes_[start_] != '[') return false;
            before_ = state_.dom_nodes;
        }
        return start(event_t::array_start);
    }
    auto end_object() -> bool override {
        if (--depth_ == 5) state_.dom_nodes -= std::exchange(measure_scratch_, 0);
        return true;
    }
    auto end_array() -> bool override {
        if (--depth_ != 6 || !start_) return true;
        const auto end = input_.offset();
        if (end < start_ + 2 || bytes_[end - 1] != ']') return false;
        skipped_ += end - start_ - 2;
        arrays_.push_back(bytes_.substr(start_, end - start_));
        start_ = 0;
        const auto nodes = state_.dom_nodes - before_;
        largest_array_ = std::max(largest_array_, nodes);
        measure_scratch_ = nodes - 1;
        return true;
    }

  private:
    using event_t = json::parse_event_t;
    auto scalar() -> bool {
        state_.count_node(depth_, false);
        return true;
    }
    auto start(event_t event) -> bool {
        state_.count_node(depth_, true);
        if (depth_ < state_.containers.size()) state_.containers[depth_] = event;
        ++depth_;
        return true;
    }

    auto parse_without_notes() const -> json {
        std::string compact;
        compact.reserve(bytes_.size() - skipped_);
        auto remaining = bytes_;
        for (const auto array : arrays_) {
            const auto prefix = static_cast<std::size_t>(array.data() - remaining.data());
            compact.append(remaining.substr(0, prefix));
            compact.append("[]");
            remaining.remove_prefix(prefix + array.size());
        }
        compact.append(remaining);
        return json::parse(compact);
    }

    // Require exactly one indexed array per retained measure. Duplicate JSON
    // keys can otherwise collapse entries and shift every following array.
    auto mark_arrays(json& root) const -> bool {
        std::size_t index{};
        auto& document = root.at("document");
        if (document.at("schema_version") != native_project_schema_version) return false;
        if (!document.at("charts").is_array()) return false;
        for (auto& chart : document.at("charts")) {
            if (!chart.at("measures").is_array()) return false;
            for (auto& measure : chart.at("measures")) {
                auto& notes = measure.at("notes");
                if (!notes.is_array() || !notes.empty() || index >= arrays_.size()) return false;
                notes = json::binary({}, index++);
            }
        }
        return index == arrays_.size();
    }

    auto decode_arrays(std::size_t workers) const -> std::vector<measure_notes_t> {
        std::vector<measure_notes_t> result(arrays_.size());
        std::atomic_size_t next{};
        const auto work = [&] {
            while (true) {
                const auto i = next.fetch_add(1, std::memory_order_relaxed);
                if (i >= arrays_.size()) return;
                result[i] = decode_measure_notes(json::parse(arrays_[i]));
            }
        };
        std::vector<std::future<void>> others;
        for (std::size_t i = 1; i < workers; ++i)
            others.push_back(std::async(std::launch::async, work));
        work();
        for (auto& other : others) other.get();
        return result;
    }

    std::string_view bytes_;
    native_input_t input_;
    native_read_state_t state_;
    std::size_t depth_{};
    std::size_t before_{};
    std::size_t start_{};
    std::size_t skipped_{};
    std::size_t measure_scratch_{};
    std::size_t largest_array_{};
    std::vector<std::string_view> arrays_;
};

auto read_indexed_project(std::string_view bytes, native_project_limits_t limits,
                          std::vector<measure_notes_t>& decoded) -> std::optional<json> {
    constexpr std::size_t minimum_bytes = 8 * 1024 * 1024;
    if (bytes.size() < minimum_bytes) return {};
#ifdef __EMSCRIPTEN__
    // A synchronous codec call cannot wait for browser worker startup.
    return {};
#endif
    // This is a synchronous codec operation. Join every worker before any
    // borrowed view or caller-owned input can be released.
    const auto workers = std::min(8U, std::thread::hardware_concurrency());
    if (workers < 2) return {};
    try {
        return native_note_index_t{bytes, limits}.read(decoded, workers);
    } catch (const std::length_error&) {
        throw; // Never retry after a resource limit.
    } catch (const json::exception&) {
        return {};
    } catch (const std::logic_error&) {
        return {};
    } catch (const std::system_error&) {
        return {};
    }
}

class native_measure_reader_t {
  public:
    native_measure_reader_t(native_project_limits_t limits, bool pack, std::vector<measure_notes_t>* decoded)
        : state_{limits}, pack_(pack), decoded_(decoded) {}

    auto parse(std::string_view bytes) -> json {
        bytes_ = bytes;
        return json::parse(bytes, [this](int depth, json::parse_event_t event, json& value) {
            return visit(depth, event, value);
        });
    }

  private:
    using event_t = json::parse_event_t;

    auto visit(int depth, event_t event, json& value) -> bool {
        const bool container = event == event_t::object_start || event == event_t::array_start;
        if (container || event == event_t::value) state_.count_node(static_cast<std::size_t>(depth), container);
        if (!pack_ || depth > 5) return true;
        const auto level = static_cast<std::size_t>(depth);
        if (event == event_t::key) state_.keys[level] = value.get<std::string>();
        if (container) state_.containers[level] = event;
        if (depth == 5 && event == event_t::object_end && state_.is_authored_measure())
            pack_notes(value);
        return true;
    }

    // Ordinary loads can use the live measure DOM immediately. Journal replay
    // needs the original tokens, as do notes that need schema migration.
    auto try_decode(json& notes) -> bool {
        if (!decoded_) return false;
        try {
            decoded_->push_back(decode_measure_notes(notes));
        } catch (const json::exception&) {
            return false;
        } catch (const std::logic_error&) {
            return false;
        }
        // Empty binary markers cannot come from JSON or a packed array.
        notes = json::binary({}, decoded_->size() - 1);
        return true;
    }

    void pack_notes(json& measure) {
        const auto notes = measure.find("notes");
        if (notes == measure.end() || !notes->is_array() || notes->empty()) return;
        auto nodes = std::numeric_limits<std::size_t>::max();
        (void)consume_json_nodes(*notes, nodes, std::numeric_limits<std::size_t>::max(), 1);
        nodes = std::numeric_limits<std::size_t>::max() - nodes;
        state_.dom_nodes -= nodes - 1;
        if (try_decode(*notes)) return;
        const auto bytes = bytes_.substr(notes->start_pos(), notes->end_pos() - notes->start_pos());
        // The raw token range preserves distinctions such as signed zero.
        // Binary values and their node-count subtype stay inside the replay tree.
        *notes = json::binary({bytes.begin(), bytes.end()}, nodes);
    }

    native_read_state_t state_;
    bool pack_;
    std::vector<measure_notes_t>* decoded_;
    std::string_view bytes_;
};

auto take_native_notes(json& document, std::vector<measure_notes_t>* decoded) -> std::vector<measure_notes_t> {
    std::vector<measure_notes_t> result;
    if (!document.contains("charts") || !document.at("charts").is_array()) return result;
    for (auto& chart : document.at("charts")) {
        if (!chart.contains("measures") || !chart.at("measures").is_array()) continue;
        for (auto& measure : chart.at("measures")) {
            auto& wire = measure.at("notes");
            if (decoded && wire.is_binary() && wire.get_binary().empty()) {
                result.push_back(std::move(decoded->at(wire.get_binary().subtype())));
            } else {
                unpack_native_notes(wire);
                result.push_back(decode_measure_notes(wire));
            }
            wire = json::array();
        }
    }
    return result;
}

void restore_native_chart_notes(const json& document, song_document_t& song,
                                std::vector<measure_notes_t>* notes) {
    std::size_t next{};
    for (std::size_t i = 0; i < song.charts.size(); ++i) {
        auto& chart = song.charts[i];
        if (notes)
            for (auto& measure : chart.measures) measure.notes = std::move(notes->at(next++));
        const auto& encoded = document.at("charts").at(i);
        if (!encoded.contains("volumes") && !encoded.contains("sample_sets") &&
            !materialize_osu_sample_controls(chart))
            throw std::invalid_argument("Cannot migrate osu! sample-control identities.");
    }
}
} // namespace

void unpack_native_notes(json& value) {
    if (value.is_binary()) {
        const auto& bytes = value.get_binary();
        value = json::parse(bytes.begin(), bytes.end());
    }
}

auto packed_native_wire_size(const json& value) -> std::size_t {
    if (value.is_binary()) return value.get_binary().size();
    if (!value.is_structured()) return value.dump().size();
    std::size_t size = 2 + (value.empty() ? 0 : value.size() - 1);
    for (const auto& [key, item] : value.items()) {
        if (value.is_object()) size += json(key).dump().size() + 1;
        size += packed_native_wire_size(item);
    }
    return size;
}

static auto read_native_root(std::string_view bytes, native_project_limits_t limits, bool pack,
                             std::vector<measure_notes_t>* decoded)
    -> result_t<json, error_t<failure_code_t>> {
    if (bytes.size() > limits.maximum_source_bytes)
        return std::unexpected(error_t<failure_code_t>{failure_code_t::capacity_exceeded,
            "native project exceeds the configured byte limit"});
    try {
        if (decoded) {
            if (auto root = read_indexed_project(bytes, limits, *decoded)) return std::move(*root);
        }
        return native_measure_reader_t{limits, pack, decoded}.parse(bytes);
    } catch (const std::length_error& exception) {
        return std::unexpected(error_t<failure_code_t>{failure_code_t::capacity_exceeded, exception.what()});
    } catch (const json::exception&) {
        return std::unexpected(error_t<failure_code_t>{failure_code_t::invalid_data,
            "native project JSON is malformed"});
    }
}

auto parse_native_root(std::string_view bytes, native_project_limits_t limits)
    -> result_t<json, error_t<failure_code_t>> {
    return read_native_root(bytes, limits, false, nullptr);
}

auto parse_packed_native_root(std::string_view bytes, native_project_limits_t limits)
    -> result_t<json, error_t<failure_code_t>> {
    return read_native_root(bytes, limits, true, nullptr);
}

namespace {
auto build_native_project_from_root(json root, native_project_limits_t limits,
    std::uint32_t target_version, std::span<const migration_t> table, bool packed = false,
    std::vector<measure_notes_t>* decoded = nullptr) -> native_project_parse_outcome_t {
    native_project_parse_outcome_t result;
    try {
        if (!root.is_object() || root.value("format", std::string{}) != native_project_format) {
            result.diagnostics.push_back({diagnostic_severity_t::error,
                                          native_project_diagnostic_code_t::unsupported_version,
                                          "input is not a wormedit native project", "$.format"});
            return result;
        }
        if (root.size() != 3 || !root.contains("format_version") || !root.contains("document")) {
            result.diagnostics.push_back(
                {diagnostic_severity_t::error, native_project_diagnostic_code_t::malformed_json,
                 "native project envelope fields do not match the selected schema version", "$"});
            return result;
        }
        if (!root.at("format_version").is_number_unsigned() ||
            root.at("format_version").get<std::uint64_t>() != native_project_format_version) {
            result.diagnostics.push_back({diagnostic_severity_t::error,
                                          native_project_diagnostic_code_t::unsupported_version,
                                          "native project format version is unsupported",
                                          "$.format_version"});
            return result;
        }
        auto document = std::move(root.at("document"));
        if (const auto outcome = migrate_document(document, target_version, table);
            !outcome) {
            result.diagnostics.push_back(
                {diagnostic_severity_t::error, migration_diagnostic_code(outcome.error().code),
                 outcome.error().message, "$.document.schema_version"});
            return result;
        }
        auto notes = packed ? take_native_notes(document, decoded) : std::vector<measure_notes_t>{};
        if (!strict_numeric_shape(document)) {
            result.diagnostics.push_back(
                {diagnostic_severity_t::error, native_project_diagnostic_code_t::malformed_json,
                 "native project numeric fields must use exact integer types and ranges",
                 "$.document"});
            return result;
        }
        auto song = document.get<song_document_t>();
        const json canonical_document = song;
        if (!schema_shape_equal(document, canonical_document)) {
            result.diagnostics.push_back(
                {diagnostic_severity_t::error, native_project_diagnostic_code_t::malformed_json,
                 "native project fields do not match the selected schema version", "$.document"});
            return result;
        }
        restore_native_chart_notes(document, song, packed ? &notes : nullptr);
        if (song.schema_version != target_version) {
            result.diagnostics.push_back({diagnostic_severity_t::error,
                                          native_project_diagnostic_code_t::unsupported_version,
                                          "document schema version is unsupported",
                                          "$.document.schema_version"});
            return result;
        }
        if (!is_valid_enum_domains(song, limits.maximum_nesting_depth)) {
            result.diagnostics.push_back(
                {diagnostic_severity_t::error, native_project_diagnostic_code_t::invalid_document,
                 "native project contains an enum value outside the schema", "$.document"});
            return result;
        }
        (void)normalize_legacy_bms_bgm(song);
        const auto validation = native_graph_diagnostics(song);
        for (const auto& diagnostic : validation) {
            if (diagnostic.severity == diagnostic_severity_t::error) {
                result.diagnostics.push_back({diagnostic.severity,
                                              native_project_diagnostic_code_t::invalid_document,
                                              graph_diagnostic_text(diagnostic), "$.document"});
            }
        }
        if (result.ok()) {
            result.value = std::move(song);
        }
    } catch (const json::exception& exception) {
        result.diagnostics.push_back(
            {diagnostic_severity_t::error, native_project_diagnostic_code_t::malformed_json,
             std::string("native project JSON is malformed: ") + exception.what(), "$"});
    } catch (const std::exception& exception) {
        result.diagnostics.push_back(
            {diagnostic_severity_t::error, native_project_diagnostic_code_t::malformed_json,
             std::string("native project payload is malformed: ") + exception.what(), "$"});
    }
    return result;
}

} // namespace

auto build_native_project_parse(std::string_view bytes, native_project_limits_t limits,
    std::uint32_t target_version, std::span<const migration_t> table) -> native_project_parse_outcome_t {
    native_project_parse_outcome_t result;
    std::vector<measure_notes_t> decoded;
    auto root = read_native_root(bytes, limits, true, &decoded);
    if (!root) {
        result.diagnostics.push_back({diagnostic_severity_t::error,
            root.error().code == failure_code_t::capacity_exceeded ? native_project_diagnostic_code_t::resource_limit
                : native_project_diagnostic_code_t::malformed_json,
            root.error().message, "$"});
        return result;
    }
    const auto document = root->find("document");
    if (document == root->end() || !document->is_object() ||
        document->value("schema_version", json{}) == target_version)
        return build_native_project_from_root(std::move(*root), limits, target_version, table, true, &decoded);
    // Older schemas require their original JSON for the migration table.
    auto legacy = parse_native_root(bytes, limits);
    if (!legacy) {
        result.diagnostics.push_back({diagnostic_severity_t::error, native_project_diagnostic_code_t::resource_limit,
                                      legacy.error().message, "$"});
        return result;
    }
    return build_native_project_from_root(std::move(*legacy), limits, target_version, table);
}

auto decode_packed_native_root(const json& root, native_project_limits_t limits)
    -> native_project_parse_outcome_t {
    return finish_native_project_parse(build_native_project_from_root(root, limits,
        native_project_schema_version, default_migrations(), true), limits);
}

auto decode_native_root(const json& root, native_project_limits_t limits) -> native_project_parse_outcome_t {
    if (!is_json_nodes_within(root, limits.maximum_json_nodes, limits.maximum_nesting_depth) ||
        root.dump().size() > limits.maximum_source_bytes)
        return {.diagnostics = {{diagnostic_severity_t::error, native_project_diagnostic_code_t::resource_limit,
            "Reconstructed native project exceeds its codec budget.", "$"}}};
    return finish_native_project_parse(build_native_project_from_root(root, limits,
        native_project_schema_version, default_migrations()), limits);
}

auto parse_native_project_with_migrations(std::string_view bytes, native_project_limits_t limits,
    std::uint32_t target_version, std::span<const migration_t> table) -> native_project_parse_outcome_t {
    return build_native_project_parse(bytes, limits, target_version, table);
}

} // namespace native_project_internal

} // namespace wormedit
