#include "frame_projection_arena_fixture.h"
#include "sys/app/frame_timing.h"
#include "sys/project/workspace_view.h"
#include "sys/resources/bms_catalog_bindings.h"
#include "sys/resources/catalog_view.h"
#include "ui/frontend/metadata_view.h"
#include "ui/frontend/setup_view.h"
#include <wormedit/audio/playback_rate.h>
#include <wormedit/core/bms_program_edit.h>
#include <wormedit/core/catalogs.h>
#include <wormedit/core/timing_lane_catalog.h>
#include <wormedit/formats/bms.h>
#include <wormedit/persistence/recovery_controller.h>
#include <catch2/catch_test_macros.hpp>
#include <cstddef>
#include <span>
#include <string>
#include <string_view>

using namespace wormedit::sys;
using namespace wormedit::test::frame_arena;

TEST_CASE("Workspace projection uses the canonical Audio Slices tab label", "[sys][catalog-wiring]") {
    wormedit::workspace_view_t model;
    model.active_tab = wormedit::workspace_tab_t::audio_slices;
    auto frame = frontend_workspace_view_t::from(model, {}, "ready", {}, false);
    CHECK(frame.view.tabs[static_cast<std::size_t>(wormedit::workspace_tab_t::audio_slices)].label == "Audio Slices");
    CHECK(std::string_view{frame.view.tab_heading} == "Audio Slices");
}

namespace {
void check_new_project_catalog_entry(const new_project_layout_entry_view_t& actual,
                                     const wormedit::new_project_layout_descriptor_t& expected) {
    CHECK(actual.id == expected.id);
    CHECK(actual.label == expected.label);
    CHECK(actual.game == expected.game);
    CHECK(actual.lane_shape == expected.lane_shape);
    CHECK(actual.variant == expected.variant);
    CHECK(actual.preview_lane_roles.size() == expected.profile().layout.lanes.size());
}
} // namespace

TEST_CASE("Workspace projects every stable new-project catalog identity", "[sys][catalog-wiring]") {
    wormedit::workspace_view_t model;
    auto frame = frontend_workspace_view_t::from(model, {}, "ready", {}, false);
    const auto& view = frame.view.new_project_layouts;
    REQUIRE(view.entries.size() == wormedit::new_project_layouts().size());
    for (std::size_t i = 0; i < view.entries.size(); ++i)
        check_new_project_catalog_entry(view.entries[i], wormedit::new_project_layouts()[i]);
}

namespace {
void check_playback_rate_catalog_entry(const wormedit::ui::kind_descriptor_view_t<wormedit::audio::playback_rate_id_t>& actual,
                                       const wormedit::audio::playback_rate_descriptor_t& expected) {
    CHECK(actual.id == expected.id);
    CHECK(std::string_view{actual.label} == expected.label);
}
} // namespace

TEST_CASE("Workspace projects playback rate ids and labels from the catalog", "[sys][catalog-wiring]") {
    wormedit::workspace_view_t model;
    auto frame = frontend_workspace_view_t::from(model, {}, "ready", {}, false);
    REQUIRE(frame.view.playback_rates.entries.size() == wormedit::audio::playback_rate_catalog.size());
    for (std::size_t i = 0; i < frame.view.playback_rates.entries.size(); ++i)
        check_playback_rate_catalog_entry(frame.view.playback_rates.entries[i], wormedit::audio::playback_rate_catalog[i]);
}

TEST_CASE("Workspace offers supported BMS encodings with stable ids and language hints", "[sys][catalog-wiring]") {
    wormedit::workspace_view_t model;
    auto frame = frontend_workspace_view_t::from(model, {}, "ready", {}, false);
    std::size_t index = 0;
    for (const auto& encoding : wormedit::bms_text_encodings) {
        if (!encoding.offered || !wormedit::is_bms_text_encoding_supported(encoding.kind)) continue;
        REQUIRE(index < frame.view.bms_encodings.entries.size());
        check_frame_storage(frame.view.bms_encodings.entries[index].id == encoding.kind);
        check_frame_storage(std::string_view{frame.view.bms_encodings.entries[index].label} == encoding.choice_label);
        ++index;
    }
    check_frame_storage(index == frame.view.bms_encodings.entries.size());
}

TEST_CASE("Workspace output families preserve SM SSC presentation and D9 exclusions", "[sys][catalog-wiring]") {
    wormedit::workspace_view_t model;
    const auto frame = frontend_workspace_view_t::from(model, {}, "ready", {}, false);
    const auto& output = frame.view.setup->output_families;
    std::size_t index = 0;
    for (const auto& family : wormedit::format_families) {
        if (!family.offered_as_output) continue;
        REQUIRE(index < output.entries.size());
        check_frame_storage(output.entries[index].id == family.kind);
        check_frame_storage(std::string_view{output.entries[index].label} == family.output_label);
        ++index;
    }
    check_frame_storage(index == output.entries.size());
    check_frame_storage(output.entries.size() == 5);
    check_frame_storage(output.entries[2].id == wormedit::format_family_t::stepmania);
    check_frame_storage(std::string_view{output.entries[2].label} == "SM/SSC");
    check_frame_storage(frame.view.metadata->format_families.entries.size() == wormedit::format_families.size());
}

namespace {
void check_timing_catalog_entry(const wormedit::ui::compose_view_t& view, std::size_t index) {
    const auto& expected = wormedit::timing_lanes[index];
    check_frame_storage(view.timing_lanes.entries[index].id == expected.kind);
    check_frame_storage(std::string_view{view.timing_lanes.entries[index].label} == expected.label);
    check_frame_storage(view.timing_lane_captions.entries[index].id == expected.kind);
    check_frame_storage(std::string_view{view.timing_lane_captions.entries[index].label} == expected.short_label);
}
} // namespace

TEST_CASE("Workspace projects timing and note presentation with catalog identities", "[sys][catalog-wiring]") {
    wormedit::workspace_view_t model;
    const auto frame = frontend_workspace_view_t::from(model, {}, "ready", {}, false);
    const auto& view = frame.view.compose;
    REQUIRE(view.timing_lanes.entries.size() == wormedit::timing_lanes.size());
    REQUIRE(view.timing_lane_captions.entries.size() == wormedit::timing_lanes.size());
    for (std::size_t index = 0; index < view.timing_lanes.entries.size(); ++index)
        check_timing_catalog_entry(view, index);
    REQUIRE(view.note_palette.entries.size() == wormedit::note_palette_kinds.size());
    for (std::size_t index = 0; index < view.note_palette.entries.size(); ++index) {
        const auto kind = wormedit::note_palette_kinds[index];
        check_frame_storage(view.note_palette.entries[index].id == kind);
        check_frame_storage(std::string_view{view.note_palette.entries[index].label} ==
              wormedit::find_catalog_entry(wormedit::note_kinds, kind)->palette_label);
    }
}

TEST_CASE("BMS action identities reject unoffered and invalid encodings", "[sys][catalog-wiring]") {
    check_frame_storage(is_bms_encoding_offered(wormedit::text_encoding_t::utf8));
    check_frame_storage(!is_bms_encoding_offered(wormedit::text_encoding_t::unknown));
    check_frame_storage(!is_bms_encoding_offered(wormedit::text_encoding_t::ascii));
    check_frame_storage(!is_bms_encoding_offered(static_cast<wormedit::text_encoding_t>(-1)));
}

TEST_CASE("Warmed scoped catalog bindings and borrowed chart enumeration allocate nothing",
          "[sys][frame-arena][bms-scoped-catalog]") {
    using namespace wormedit;
    const std::string source = "#BPM 120\n#WAV01 sample.ogg\n#00011:01\n";
    const auto parsed = parse_bms_bytes(std::as_bytes(std::span{source.data(), source.size()}),
        {.lane_profile_id = "bme-7k-outside-scratch"});
    check_frame_storage(parsed.value.song.has_value());
    const auto& song = *parsed.value.song;
    const auto& owner = *song.prepared_bms_programs.front();
    const auto target = owner.prepared().program.target_chart(owner.prepared().program.root());
    check_frame_storage(target.has_value());
    const auto* chart = owner.read_authoring_chart(*target);
    check_frame_storage(chart != nullptr);
    const auto& resource = song.resources.front();
    const bms_catalog_bindings_t warm(song, chart);
    check_frame_storage(warm.identities(resource).size() == 1);
    check_frame_storage(song.read_charts().size() == 1);
    std::size_t total{};
    const auto before = frame_heap_allocation_snapshot();
    for (int iteration = 0; iteration < 1000; ++iteration) {
        const bms_catalog_bindings_t bindings(song, chart);
        total += bindings.identities(resource).size() + song.read_charts().size();
    }
    const auto after = frame_heap_allocation_snapshot();
    check_frame_storage(after.count == before.count);
    check_frame_storage(total == 2000);
}
