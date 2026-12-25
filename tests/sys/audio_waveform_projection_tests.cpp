#include "sys/project/workspace_view.h"
#include "sys/audio/waveform_view.h"
#include "sys/app/frame_timing.h"
#include "ui/frontend/metadata_view.h"
#include "ui/frontend/audio_slices_view.h"
#include "ui/frontend/audio_view_limits.h"
#include "ui/frontend/metadata_audio.h"
#include <wormedit/persistence/recovery_controller.h>
#include <catch2/catch_test_macros.hpp>
#include <limits>
#include <tuple>

namespace {
auto analysis_fixture() -> wormedit::audio::waveform_analysis_result_t {
    wormedit::audio::waveform_t waveform;
    waveform.key = {.source = {"synthetic", "v1"}, .frames_per_bin = 100};
    waveform.total_frames = 10'000;
    waveform.sample_rate = wormedit::audio::output_sample_rate;
    waveform.bins.resize(100);
    for (std::size_t index = 0; index < waveform.bins.size(); ++index) {
        auto& bin = waveform.bins[index];
        const auto peak = index < 50 ? 0.25F : 0.75F;
        bin.minimum = {-peak, -peak};
        bin.maximum = {peak, peak};
        bin.absolute_peak = {peak, peak};
        bin.rms = {peak, peak};
        bin.frame_count = 100;
    }
    return {.waveform = std::move(waveform)};
}
auto frame_fixture() -> wormedit::sys::frontend_workspace_view_t {
    wormedit::sys::frontend_workspace_view_t frame;
    frame.view.audio_slices->visible = true;
    frame.view.audio_slices->has_selected_asset = true;
    frame.view.audio_slices->selected_asset_id = wormedit::asset_id_t{7};
    return frame;
}
}

TEST_CASE("Sounds waveform projection uses the visible source-frame viewport",
          "[sys][audio-waveform-projection]") {
    auto frame = frame_fixture();
    const auto analysis = analysis_fixture();
    const wormedit::ui::audio_waveform_viewport_request_t request{wormedit::asset_id_t{7}, 10'000, 6'000, 10.0, 100, true};
    wormedit::sys::populate_audio_waveform_views(frame, &analysis, false, 1280, &request);
    REQUIRE(frame.view.audio_slices->waveform_available);
    CHECK(frame.view.audio_slices->waveform_begin_frame == 6'000);
    CHECK(frame.view.audio_slices->waveform_end_frame == 7'000);
    REQUIRE(frame.view.audio_slices->waveform_rows.size() == 100);
    CHECK(frame.view.audio_slices->waveform_rows.front().absolute_peak[0] == 0.75F);
}

TEST_CASE("The overview shows the whole sound, whatever the waveform shows of it",
          "[sys][audio-waveform-projection]") {
    auto frame = frame_fixture();
    const auto analysis = analysis_fixture();
    const wormedit::ui::audio_waveform_viewport_request_t request{wormedit::asset_id_t{7}, 10'000, 6'000, 10.0, 100, true};
    wormedit::sys::populate_audio_waveform_views(frame, &analysis, false, 1280, &request);
    const auto& overview = frame.view.audio_slices->overview_peaks;
    REQUIRE(overview.size() == wormedit::ui::audio_overview_peak_count);
    CHECK(overview.front() == 0.25F);
    CHECK(overview.back() == 0.75F);
}

TEST_CASE("Sounds waveform projection rejects stale and malformed requests",
          "[sys][audio-waveform-projection]") {
    auto frame = frame_fixture();
    const auto analysis = analysis_fixture();
    wormedit::ui::audio_waveform_viewport_request_t request{wormedit::asset_id_t{7}, 10'000, 6'000, 10.0, 100, true};
    SECTION("asset changed") { request.asset_id = wormedit::asset_id_t{8}; }
    SECTION("source changed") { request.total_frames = 9'000; }
    SECTION("invalid zoom") { request.frames_per_pixel = std::numeric_limits<double>::quiet_NaN(); }
    SECTION("invalid width") { request.pixel_width = 0; }
    SECTION("inactive") { request.valid = false; }
    SECTION("Metadata shows another sound") { frame.view.audio_slices->visible = false; frame.view.metadata->visible = true; }
    wormedit::sys::populate_audio_waveform_views(frame, &analysis, false, 1280, &request);
    REQUIRE(frame.view.audio_slices->waveform_available);
    CHECK(frame.view.audio_slices->waveform_begin_frame == 0);
    CHECK(frame.view.audio_slices->waveform_end_frame == 10'000);
}

TEST_CASE("Repeated Sounds waveform refill retains one projection without accumulation",
          "[sys][audio-waveform-projection][steady-state]") {
    auto frame = frame_fixture();
    const auto analysis = analysis_fixture();
    const wormedit::ui::audio_waveform_viewport_request_t request{
        wormedit::asset_id_t{7}, 10'000, 6'000, 10.0, 100, true};
    wormedit::sys::populate_audio_waveform_views(frame, &analysis, false, 1280, &request);
    const auto before = wormedit::sys::frame_heap_allocation_snapshot();
    wormedit::sys::populate_audio_waveform_views(frame, &analysis, false, 1280, &request);
    const auto after = wormedit::sys::frame_heap_allocation_snapshot();
    CHECK(after.count == before.count);
    REQUIRE(frame.view.audio_slices->waveform_rows.size() == 100);
    CHECK(frame.view.audio_slices->waveform_rows.front().absolute_peak[0] == 0.75F);
    CHECK(frame.view.audio_slices->waveform_begin_frame == 6'000);
    CHECK(frame.view.audio_slices->waveform_end_frame == 7'000);
    CHECK(frame.view.metadata->audio_waveform_rows.size() == 100);
}

TEST_CASE("Metadata waveform follows the window its widget asks for", "[sys][audio-waveform-projection]") {
    auto frame = frame_fixture();
    frame.view.audio_slices->visible = false;
    frame.view.metadata->visible = true;
    frame.view.metadata->audio_waveform_selected_asset_id = wormedit::asset_id_t{7};
    const auto analysis = analysis_fixture();
    const wormedit::ui::audio_waveform_viewport_request_t request{wormedit::asset_id_t{7}, 10'000, 6'000, 10.0, 100, true};
    wormedit::sys::populate_audio_waveform_views(frame, &analysis, false, 1280, &request);
    const auto& metadata = *frame.view.metadata;
    REQUIRE(metadata.audio_waveform_available);
    CHECK(std::tuple{metadata.audio_waveform_begin_frame, metadata.audio_waveform_end_frame,
                     metadata.audio_waveform_pixel_width, metadata.audio_waveform_rows.size()} ==
          std::tuple{std::uint64_t{6'000}, std::uint64_t{7'000}, std::uint32_t{100}, std::size_t{100}});
    CHECK(metadata.audio_waveform_rows.front() ==
          wormedit::ui::waveform_row_view_t{.y_pixels = 0.5, .absolute_peak = {0.75F, 0.75F}, .rms = {0.75F, 0.75F}});
}

TEST_CASE("Audio Slices lists every sound of a large project", "[sys][audio-waveform-projection][sounds]") {
    using namespace wormedit;
    song_document_t document;
    for (std::uint64_t id = 1; id <= 1'300; ++id) {
        document.audio_assets.push_back({.id = asset_id_t{id}, .source_path = std::to_string(id) + ".wav"});
        document.resources.push_back({.id = resource_id_t{id}, .name = "Sound " + std::to_string(id),
                                      .asset = asset_id_t{id}, .roles = {resource_role_t::sample}});
    }
    // A resource without audio has no row, and the rows after it keep their own sound.
    document.resources[600].asset = asset_id_t{9'999};
    workspace_view_t model;
    model.active_tab = workspace_tab_t::audio_slices;
    model.tab_view = workspace_audio_slices_view_t{};
    const std::string status = "ready";
    sys::frontend_workspace_view_t frame{};
    frame.refill(model, document, status, {}, false);
    const auto& rows = frame.view.audio_slices->sound_rows;
    REQUIRE(rows.size() == 1'299);
    CHECK(rows.back().name == "Sound 1300");
    CHECK(rows.back().asset_id == asset_id_t{1'300});
}
