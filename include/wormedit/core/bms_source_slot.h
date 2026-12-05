#pragma once

#include <wormedit/core/bms_slot.h>
#include <wormedit/core/numeric_text.h>

namespace wormedit {

enum class bms_source_slot_syntax_t { object_only, include_timing };

// The legacy witness persists this spelling in source_provenance_t::source_field.
struct bms_source_slot_t {
    std::string channel;
    std::size_t slot;
    bms_slot_t object_id;

    [[nodiscard]] auto to_text() const -> std::string {
        return channel + std::string(slot_marker) + std::to_string(slot) +
               std::string(timing_marker(channel)) + object_id.to_text();
    }

    [[nodiscard]] static auto from(std::string_view field,
        bms_source_slot_syntax_t syntax = bms_source_slot_syntax_t::object_only)
        -> std::optional<bms_source_slot_t> {
        if (field.size() < 2 || !field.substr(2).starts_with(slot_marker)) return std::nullopt;
        const auto channel = field.substr(0, 2);
        auto value = field.substr(2 + slot_marker.size());
        auto marker = object_marker;
        auto separator = value.find(marker);
        if (separator == std::string_view::npos && syntax == bms_source_slot_syntax_t::include_timing) {
            marker = timing_marker(channel);
            separator = value.find(marker);
        }
        if (separator == std::string_view::npos) return std::nullopt;
        std::size_t slot{};
        const auto object = bms_slot_t::from(value.substr(separator + marker.size()),
                                             bms36_case_policy_t::uppercase_only);
        if (!object || !parse_integer(value.substr(0, separator), slot)) return std::nullopt;
        return bms_source_slot_t{std::string(channel), slot, *object};
    }

    // Channel remapping needs only the source prefix. Older projects may lack
    // the rest of the slot field, including a hold's end point.
    [[nodiscard]] static auto channel_text_from(std::string_view field)
        -> std::optional<std::string_view> {
        constexpr std::string_view long_note_prefix = "long-note start ";
        if (field.starts_with(long_note_prefix)) {
            field.remove_prefix(long_note_prefix.size());
        } else if (field.size() < 2 || !field.substr(2).starts_with(slot_marker)) {
            return std::nullopt;
        }
        if (field.size() < 2) return std::nullopt;
        return field.substr(0, 2);
    }

private:
    static constexpr std::string_view slot_marker = " slot ";
    static constexpr std::string_view object_marker = " object ";

    [[nodiscard]] static constexpr auto timing_marker(std::string_view channel) -> std::string_view {
        if (channel == "03") return " value ";
        if (channel == "08") return " BPM";
        if (channel == "09") return " STOP";
        return object_marker;
    }
};

} // namespace wormedit
