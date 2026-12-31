#pragma once

// The saved fields of the records a chart holds by the thousand. The JSON conversions and the
// direct text codec both read these tables, so a field is named once.
#include <wormedit/core/bms_program.h>

#include <concepts>
#include <optional>
#include <string_view>
#include <type_traits>
#include <vector>

namespace wormedit::native_project_internal {

template<class Value, class Record>
concept record_of = std::same_as<std::remove_const_t<Value>, Record>;

// Each call is visit(key, member, is_optional). An optional field is left out while it is empty;
// the others are always written. Keep keys in alphabetical order, which is how JSON objects are
// saved.
void visit_native_fields(record_of<rational_t> auto& value, auto&& visit) {
    visit("denominator", value.denominator, false);
    visit("numerator", value.numerator, false);
}

void visit_native_fields(record_of<local_position_t> auto& value, auto&& visit) {
    visit("measure", value.measure, false);
    visit("row", value.row, false);
}

void visit_native_fields(record_of<source_provenance_t> auto& value, auto&& visit) {
    visit("family", value.family, false);
    visit("profile", value.profile, false);
    visit("source_field", value.source_field, false);
    visit("source_order", value.source_order, false);
    visit("source_spelling", value.source_spelling, false);
}

void visit_native_fields(record_of<osu_hitsample_t> auto& value, auto&& visit) {
    visit("addition_set", value.addition_set, false);
    visit("clap", value.clap, false);
    visit("custom_index", value.custom_index, false);
    visit("filename", value.filename, false);
    visit("finish", value.finish, false);
    visit("normal_set", value.normal_set, false);
    visit("volume", value.volume, false);
    visit("whistle", value.whistle, false);
}

void visit_native_fields(record_of<note_t> auto& value, auto&& visit) {
    visit("branch", value.branch, false);
    visit("end", value.end, false);
    visit("id", value.id, false);
    visit("kind", value.kind, false);
    visit("label", value.label, false);
    visit("lane", value.lane, false);
    visit("osu_hitsample", value.osu_hitsample, true);
    visit("position", value.position, false);
    visit("provenance", value.provenance, false);
    visit("semantic_layers", value.semantic_layers, false);
    visit("sound", value.sound, false);
    visit("sound_channel_event", value.sound_channel_event, true);
}

void visit_native_fields(record_of<bgm_event_t> auto& value, auto&& visit) {
    visit("branch", value.branch, false);
    visit("end", value.end, false);
    visit("id", value.id, false);
    visit("position", value.position, false);
    visit("provenance", value.provenance, false);
    visit("semantic_layers", value.semantic_layers, true);
    visit("sound", value.sound, false);
    visit("sound_channel_event", value.sound_channel_event, true);
    visit("source_lane", value.source_lane, false);
    visit("structural_slot", value.structural_slot, false);
}

void visit_native_fields(record_of<bms_program_position_t> auto& value, auto&& visit) {
    visit("fraction", value.fraction, false);
    visit("measure", value.measure, false);
}

void visit_native_fields(record_of<bms_note_attributes_t> auto& value, auto&& visit) {
    visit("label", value.label, false);
    visit("osu_hitsample", value.osu_hitsample, false);
    visit("semantic_layers", value.semantic_layers, false);
}

void visit_native_fields(record_of<bms_note_content_t> auto& value, auto&& visit) {
    visit("attributes", value.attributes, false);
    visit("kind", value.kind, false);
    visit("lane", value.lane, false);
    visit("mine_value", value.mine_value, false);
    visit("position", value.position, false);
    visit("wav", value.wav, false);
}

void visit_native_fields(record_of<bms_hold_endpoint_t> auto& value, auto&& visit) {
    visit("attributes", value.attributes, false);
    visit("lane", value.lane, false);
    visit("position", value.position, false);
    visit("wav", value.wav, false);
}

void visit_native_fields(record_of<bms_bgm_content_t> auto& value, auto&& visit) {
    visit("column", value.column, false);
    visit("position", value.position, false);
    visit("semantic_layers", value.semantic_layers, false);
    visit("structural_slot", value.structural_slot, false);
    visit("wav", value.wav, false);
}

void visit_native_fields(record_of<bms_content_item_t> auto& value, auto&& visit) {
    visit("id", value.id, false);
    visit("provenance", value.provenance, false);
    visit("value", value.value, false);
}

// The saved "type" of a scoped BMS value. Tags are independent of variant order. The rest are in
// native_project_bms_codec.inc.
template<class Value> struct bms_codec_tag_t;
template<> struct bms_codec_tag_t<bms_note_content_t> { static constexpr std::string_view name = "note"; };
template<> struct bms_codec_tag_t<bms_hold_endpoint_t> { static constexpr std::string_view name = "hold_endpoint"; };
template<> struct bms_codec_tag_t<bms_bgm_content_t> { static constexpr std::string_view name = "bgm"; };

template<class Value>
concept native_record = requires(Value& value) {
    visit_native_fields(value, [](const auto&, auto&, bool) {});
};

template<class Value> auto is_empty_field(const std::optional<Value>& value) -> bool { return !value; }
template<class Value> auto is_empty_field(const shared_optional_t<Value>& value) -> bool { return !value; }
template<class Value> auto is_empty_field(const std::vector<Value>& value) -> bool { return value.empty(); }
template<class Value> auto is_empty_field(const Value&) -> bool { return false; }

} // namespace wormedit::native_project_internal
