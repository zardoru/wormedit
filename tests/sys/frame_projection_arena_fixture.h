#pragma once

#include <wormedit/core/document.h>
#include <catch2/catch_test_macros.hpp>
#include <source_location>

// Shared by every frame_projection_arena_*_tests.cpp. Allocation counts come from the production
// hook in sys/app/frame_timing.cpp; never define operator new or delete in these files.
namespace wormedit::test::frame_arena {

template<class Condition>
void check_frame_storage(const Condition& condition,
                         std::source_location source = std::source_location::current()) {
    INFO("Frame storage expectation at line " << source.line());
    CHECK(condition);
}

inline auto metadata_arena_document() -> wormedit::song_document_t {
    wormedit::song_document_t document;
    document.charts.push_back({.id = wormedit::chart_id_t{1}});
    document.charts.front().source_family = wormedit::format_family_t::bms;
    document.metadata.format_groups.push_back({.family = wormedit::format_family_t::bms,
                                               .ordered_fields = {{"song", "value"}}});
    document.charts.front().metadata.format_groups.push_back({
        .family = wormedit::format_family_t::bmson, .ordered_fields = {{"chart", "value"}}});
    return document;
}

} // namespace wormedit::test::frame_arena
