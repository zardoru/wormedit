#pragma once

// The saved fields of the records a chart holds by the thousand. The JSON conversions and the
// direct text codec both read these tables, so a field is named once.
#include <wormedit/core/document.h>

#include <concepts>
#include <optional>
#include <type_traits>
#include <vector>

namespace wormedit::native_project_internal {

template<class Value, class Record>
concept record_of = std::same_as<std::remove_const_t<Value>, Record>;

// Each call is visit(key, member, is_optional). An optional field is left out while it is empty;
// the others are always written. Keep keys in alphabetical order, which is how JSON objects are
// saved.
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

template<class Value>
concept native_record = requires(Value& value) {
    visit_native_fields(value, [](const auto&, auto&, bool) {});
};

template<class Value> auto is_empty_field(const std::optional<Value>& value) -> bool { return !value; }
template<class Value> auto is_empty_field(const std::vector<Value>& value) -> bool { return value.empty(); }
template<class Value> auto is_empty_field(const Value&) -> bool { return false; }

} // namespace wormedit::native_project_internal
