#include "sys/audio/player_preview_presenter.h"
#include "ui/frontend/timing_preview.h"

#include <wormedit/core/command.h>
#include <wormedit/core/task_graph.h>
#include <wormedit/visual/image_job.h>
#include <wormedit/visual/video_job.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cmath>
#include <algorithm>
#include <array>
#include <fstream>
#include <cstdint>
#include <filesystem>
#include <latch>
#include <string_view>
#include <thread>

namespace {

using namespace wormedit;

auto document() -> song_document_t {
    chart_document_t chart{
        .id = chart_id_t{7},
        .divisions_per_standard_measure = 960,
        .measures = {{.id = measure_id_t{1}, .definition = {{1, 1}, meter_t{4, 4}}}},
        .lane_layouts = {{.id = object_id_t{2},
                          .position = {measure_id_t{1}, 0},
                          .layout = {.profile_id = "test-single",
                                     .display_name = "Test Single",
                                     .lanes = {{.id = lane_id_t{1},
                                                .name = "Lane",
                                                .role = lane_role_t::playable,
                                                .display_order = 0}}}}},
        .bpms = {{.id = object_id_t{3},
                  .position = {measure_id_t{1}, 0},
                  .beats_per_minute = {120, 1}}},
        .bga_events = {{.id = object_id_t{4},
                        .position = {measure_id_t{1}, 0},
                        .resource = resource_id_t{10},
                        .kind = visual_event_kind_t::video}},
    };
    return {.id = song_id_t{1},
            .revision = 9,
            .visual_assets = {{.id = asset_id_t{20},
                               .kind = asset_kind_t::video,
                               .source_path = "three-colors.mkv",
                               .width = 16,
                               .height = 16}},
            .resources = {{.id = resource_id_t{10},
                           .name = "video",
                           .asset = asset_id_t{20},
                           .roles = {resource_role_t::bga}}},
            .charts = {std::move(chart)}};
}

auto wait_for_frame(sys::player_preview_presenter_t& presenter, wormedit::ui::player_preview_view_t& view,
                    const document_history_t& history, visual::image_job_t& image_job,
                    visual::video_frame_job_t& video_job, std::uint64_t sample_frame,
                    std::uint64_t different_content_id = 0) -> bool {
    const auto directory = std::filesystem::path{WORMEDIT_FIXTURE_DIR} / "video";
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{2};
    while (std::chrono::steady_clock::now() < deadline) {
        presenter.populate(view, history, chart_id_t{7}, true, player_preview_skin_t::mania,
                           sample_frame, 48'000, directory, image_job, video_job);
        if (view.visual_layers.size() == 1 && view.visual_layers[0].image_ready &&
            view.visual_layers[0].image_content_id != different_content_id) {
            return true;
        }
        std::this_thread::yield();
    }
    return false;
}

auto wait_for_diagnostic(sys::player_preview_presenter_t& presenter, wormedit::ui::player_preview_view_t& view,
                         const document_history_t& history, visual::image_job_t& image_job,
                         visual::video_frame_job_t& video_job,
                         wormedit::ui::player_preview_visual_diagnostic_t diagnostic) -> bool {
    const auto directory = std::filesystem::path{WORMEDIT_FIXTURE_DIR} / "video";
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{2};
    while (std::chrono::steady_clock::now() < deadline) {
        presenter.populate(view, history, chart_id_t{7}, true, player_preview_skin_t::mania, 24'000,
                           48'000, directory, image_job, video_job);
        if (view.visual_layers.size() == 1 && view.visual_layers[0].diagnostic == diagnostic) {
            return true;
        }
        std::this_thread::yield();
    }
    return false;
}

struct latch_release_t {
    std::latch& latch;
    ~latch_release_t() {
        latch.count_down();
    }
};

struct temporary_bga_image_t {
    std::filesystem::path path{std::filesystem::temp_directory_path() /
        ("wormedit-bga-layer2-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".bmp")};
    temporary_bga_image_t() {
        constexpr std::array<std::uint8_t, 62> bytes{
            0x42, 0x4d, 0x3e, 0, 0, 0, 0, 0, 0, 0, 0x36, 0, 0, 0, 0x28, 0,
            0, 0, 2, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0x18, 0, 0, 0,
            0, 0, 8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
            0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0, 0xff, 0, 0, 0};
        std::ofstream stream{path, std::ios::binary};
        REQUIRE(stream.write(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
    }
    ~temporary_bga_image_t() {
        std::error_code ignored;
        std::filesystem::remove(path, ignored);
    }
};

auto wait_for_bga_layers(sys::player_preview_presenter_t& presenter, wormedit::ui::player_preview_view_t& view,
                         const document_history_t& history, visual::image_job_t& image_job,
                         visual::video_frame_job_t& video_job, const std::filesystem::path& directory) -> bool {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{2};
    while (std::chrono::steady_clock::now() < deadline) {
        presenter.populate(view, history, chart_id_t{7}, true, player_preview_skin_t::mania,
                           0, 48'000, directory, image_job, video_job);
        if (view.visual_layers.size() == 2 && std::all_of(view.visual_layers.begin(), view.visual_layers.end(),
            [](const auto& layer) { return layer.image_ready; })) return true;
        std::this_thread::yield();
    }
    return false;
}

} // namespace

TEST_CASE("player preview publishes decoded Layer 2 and base sharing one image", "[bga][player-preview][layer2]") {
    temporary_bga_image_t image;
    auto song = document();
    song.visual_assets.front().kind = asset_kind_t::image;
    song.visual_assets.front().source_path = image.path.filename();
    song.visual_assets.front().width = 2;
    song.visual_assets.front().height = 1;
    const auto resource = song.resources.front().id;
    song.charts.front().bga_events = {{.id = object_id_t{4}, .position = {measure_id_t{1}, 0},
        .resource = resource, .kind = visual_event_kind_t::background},
        {.id = object_id_t{5}, .position = {measure_id_t{1}, 0},
         .resource = resource, .kind = visual_event_kind_t::layer2}};
    const auto history = document_history_t::from(std::move(song));
    visual::image_cache_t image_cache;
    task_scheduler_t image_scheduler{1, 2};
    visual::image_job_t image_job{image_cache, image_scheduler};
    visual::video_frame_cache_t video_cache;
    task_scheduler_t video_scheduler{1, 2};
    visual::video_frame_job_t video_job{video_cache, video_scheduler};
    sys::player_preview_presenter_t presenter;
    wormedit::ui::player_preview_view_t view{};
    REQUIRE(wait_for_bga_layers(presenter, view, history, image_job, video_job, image.path.parent_path()));
    CHECK(view.visual_layers[0].kind == visual_event_kind_t::background);
    CHECK(view.visual_layers[1].kind == visual_event_kind_t::layer2);
    CHECK(view.visual_layers[1].image_width == 2);
    CHECK(view.visual_layers[0].rgba_pixels.data() == view.visual_layers[1].rgba_pixels.data());
}

TEST_CASE("player preview asynchronously publishes and replaces exact video frames",
          "[integration][visual][video][player-preview]") {
    const auto history = document_history_t::from(document());
    visual::image_cache_t image_cache;
    task_scheduler_t image_scheduler{1, 2};
    visual::image_job_t image_job{image_cache, image_scheduler};
    visual::video_frame_cache_t video_cache;
    task_scheduler_t video_scheduler{1, 2};
    visual::video_frame_job_t video_job{video_cache, video_scheduler};
    sys::player_preview_presenter_t presenter;
    wormedit::ui::player_preview_view_t view{};

    REQUIRE(wait_for_frame(presenter, view, history, image_job, video_job, 24'000));
    REQUIRE(view.visual_layers[0].video_frame);
    REQUIRE(view.visual_layers[0].rgba_pixels.size() == 16U * 16U * 4U);
    CHECK(view.visual_layers[0].rgba_pixels[0] > 240);
    CHECK(view.visual_layers[0].rgba_pixels[1] < 16);
    CHECK(view.visual_layers[0].rgba_pixels[2] < 16);
    const auto red_content_id = view.visual_layers[0].image_content_id;

    presenter.populate(view, history, chart_id_t{7}, true, player_preview_skin_t::mania, 36'000,
                       48'000, std::filesystem::path{WORMEDIT_FIXTURE_DIR} / "video", image_job,
                       video_job);
    REQUIRE(view.visual_layers[0].image_ready);
    CHECK(view.visual_layers[0].image_content_id == red_content_id);
    CHECK_FALSE(video_job.is_busy());

    REQUIRE(wait_for_frame(presenter, view, history, image_job, video_job, 72'000, red_content_id));
    CHECK(view.visual_layers[0].rgba_pixels[0] < 16);
    CHECK(view.visual_layers[0].rgba_pixels[1] > 240);
    CHECK(view.visual_layers[0].rgba_pixels[2] < 16);
    const auto green_content_id = view.visual_layers[0].image_content_id;

    REQUIRE(
        wait_for_frame(presenter, view, history, image_job, video_job, 24'000, green_content_id));
    CHECK(view.visual_layers[0].rgba_pixels[0] > 240);
    CHECK(view.visual_layers[0].rgba_pixels[1] < 16);
}

TEST_CASE("player preview links a late video frame diagnostic to its event",
          "[integration][visual][video][player-preview][diagnostic]") {
    const auto history = document_history_t::from(document());
    visual::image_cache_t image_cache;
    task_scheduler_t image_scheduler{1, 2};
    visual::image_job_t image_job{image_cache, image_scheduler};
    visual::video_frame_cache_t video_cache;
    // Before the scheduler: its worker may still be returning from wait() when the latch is released.
    std::latch release_blocker{1};
    task_scheduler_t video_scheduler{1, 2};
    visual::video_frame_job_t video_job{video_cache, video_scheduler};
    latch_release_t release{release_blocker};

    task_graph_t blocker_graph{1};
    const auto blocker_task = blocker_graph.create_task(
        [&](std::stop_token) -> task_outcome_t {
            release_blocker.wait();
            return task_outcome_t{};
        });
    REQUIRE(blocker_task);
    auto blocker = video_scheduler.begin(std::move(blocker_graph));
    REQUIRE(blocker);

    sys::player_preview_presenter_t presenter;
    wormedit::ui::player_preview_view_t view{};
    const auto directory = std::filesystem::path{WORMEDIT_FIXTURE_DIR} / "video";
    presenter.populate(view, history, chart_id_t{7}, true, player_preview_skin_t::mania, 24'000,
                       48'000, directory, image_job, video_job);
    REQUIRE(video_job.is_busy());
    presenter.populate(view, history, chart_id_t{7}, true, player_preview_skin_t::mania, 24'000,
                       48'000, directory, image_job, video_job);

    REQUIRE(view.visual_layers.size() == 1);
    const auto& layer = view.visual_layers[0];
    CHECK(layer.object_id == object_id_t{4});
    CHECK(layer.diagnostic == wormedit::ui::player_preview_visual_diagnostic_t::video_frame_late);
    REQUIRE_FALSE(layer.diagnostic_text.empty());
    CHECK(std::string_view{layer.diagnostic_text}.find("presentation deadline") !=
          std::string_view::npos);
}

TEST_CASE("player preview publishes an event-linked video decoder failure",
          "[integration][visual][video][player-preview][diagnostic]") {
    auto broken_document = document();
    broken_document.visual_assets[0].source_path = "missing-video.mkv";
    const auto history = document_history_t::from(std::move(broken_document));
    visual::image_cache_t image_cache;
    task_scheduler_t image_scheduler{1, 2};
    visual::image_job_t image_job{image_cache, image_scheduler};
    visual::video_frame_cache_t video_cache;
    task_scheduler_t video_scheduler{1, 2};
    visual::video_frame_job_t video_job{video_cache, video_scheduler};
    sys::player_preview_presenter_t presenter;
    wormedit::ui::player_preview_view_t view{};

    REQUIRE(wait_for_diagnostic(presenter, view, history, image_job, video_job,
                                wormedit::ui::player_preview_visual_diagnostic_t::video_decode_failed));
    REQUIRE(view.visual_layers.size() == 1);
    const auto& layer = view.visual_layers[0];
    CHECK(layer.object_id == object_id_t{4});
    CHECK_FALSE(layer.image_pending);
    REQUIRE_FALSE(layer.diagnostic_text.empty());
    CHECK(std::string_view{layer.diagnostic_text}.find("could not be opened") !=
          std::string_view::npos);
}

namespace {
void check_green_pixels(const wormedit::ui::player_preview_visual_layer_view_t& layer);

// The fixture movie's second frame is green, drawn as the only base-lane video layer.
void check_green_base_video_layer(const wormedit::ui::player_preview_visual_layer_view_t& layer) {
    CHECK(layer.object_id == object_id_t{4});
    CHECK(layer.kind == visual_event_kind_t::video);
    CHECK(layer.video_frame);
    CHECK(layer.draw_order == 0);
    check_green_pixels(layer);
}

void check_green_pixels(const wormedit::ui::player_preview_visual_layer_view_t& layer) {
    REQUIRE(layer.rgba_pixels.size() == 16U * 16U * 4U);
    CHECK(layer.rgba_pixels[0] < 16);
    CHECK(layer.rgba_pixels[1] > 240);
}

// The previously delivered frame stays drawn, without a diagnostic, until the next one arrives.
void check_held_frame(const wormedit::ui::player_preview_view_t& view, std::uint64_t content_id) {
    REQUIRE(view.visual_layers.size() == 1);
    CHECK(view.visual_layers[0].image_ready);
    CHECK(view.visual_layers[0].image_content_id == content_id);
    CHECK(view.visual_layers[0].diagnostic == wormedit::ui::player_preview_visual_diagnostic_t::none);
}
} // namespace

TEST_CASE("player preview plays a movie assigned to the BGA base lane as video",
          "[integration][visual][video][player-preview][bms-video]") {
    // BMS has no video channel: #BMP01 movie.mpg on channel 04 is a background event.
    auto song = document();
    song.charts.front().bga_events.front().kind = visual_event_kind_t::background;
    const auto history = document_history_t::from(std::move(song));
    visual::image_cache_t image_cache;
    task_scheduler_t image_scheduler{1, 2};
    visual::image_job_t image_job{image_cache, image_scheduler};
    visual::video_frame_cache_t video_cache;
    task_scheduler_t video_scheduler{1, 2};
    visual::video_frame_job_t video_job{video_cache, video_scheduler};
    sys::player_preview_presenter_t presenter;
    wormedit::ui::player_preview_view_t view{};

    REQUIRE(wait_for_frame(presenter, view, history, image_job, video_job, 72'000));
    check_green_base_video_layer(view.visual_layers[0]);
}

TEST_CASE("player preview keeps the last video frame up while the next one decodes",
          "[integration][visual][video][player-preview][hold]") {
    const auto history = document_history_t::from(document());
    visual::image_cache_t image_cache;
    task_scheduler_t image_scheduler{1, 2};
    visual::image_job_t image_job{image_cache, image_scheduler};
    visual::video_frame_cache_t video_cache;
    task_scheduler_t video_scheduler{1, 2};
    visual::video_frame_job_t video_job{video_cache, video_scheduler};
    sys::player_preview_presenter_t presenter;
    wormedit::ui::player_preview_view_t view{};
    REQUIRE(wait_for_frame(presenter, view, history, image_job, video_job, 24'000));
    const auto red_content_id = view.visual_layers[0].image_content_id;

    // The clock has moved into the green frame; red stays drawn until green is delivered.
    presenter.populate(view, history, chart_id_t{7}, true, player_preview_skin_t::mania, 72'000,
                       48'000, std::filesystem::path{WORMEDIT_FIXTURE_DIR} / "video", image_job,
                       video_job);
    check_held_frame(view, red_content_id);
    REQUIRE(wait_for_frame(presenter, view, history, image_job, video_job, 72'000, red_content_id));
    CHECK(view.visual_layers[0].rgba_pixels[1] > 240);
}

TEST_CASE("player preview lanes carry the layout's key color for their backgrounds",
          "[player-preview][lanes]") {
    auto song = document();
    song.charts.front().lane_layouts.front().layout.lanes.front().role = lane_role_t::scratch;
    song.charts.front().bga_events.clear();
    const auto history = document_history_t::from(std::move(song));
    visual::image_cache_t image_cache;
    task_scheduler_t image_scheduler{1, 2};
    visual::image_job_t image_job{image_cache, image_scheduler};
    visual::video_frame_cache_t video_cache;
    task_scheduler_t video_scheduler{1, 2};
    visual::video_frame_job_t video_job{video_cache, video_scheduler};
    sys::player_preview_presenter_t presenter;
    wormedit::ui::player_preview_view_t view{};
    presenter.populate(view, history, chart_id_t{7}, true, player_preview_skin_t::mania, 0, 48'000,
                       std::filesystem::path{WORMEDIT_FIXTURE_DIR} / "video", image_job, video_job);
    REQUIRE(view.lanes.size() == 1);
    // A generic scratch lane resolves to the scratch color, as Compose draws it.
    CHECK(view.lanes.front().key_color == lane_key_color_t::scratch);
}

TEST_CASE("player preview hides the miss layer when state layers are off", "[bga][player-preview][poor]") {
    temporary_bga_image_t image;
    auto song = document();
    song.visual_assets.front().kind = asset_kind_t::image;
    song.visual_assets.front().source_path = image.path.filename();
    song.visual_assets.front().width = 2;
    song.visual_assets.front().height = 1;
    const auto resource = song.resources.front().id;
    song.charts.front().bga_events = {{.id = object_id_t{4}, .position = {measure_id_t{1}, 0},
        .resource = resource, .kind = visual_event_kind_t::background},
        {.id = object_id_t{5}, .position = {measure_id_t{1}, 0},
         .resource = resource, .kind = visual_event_kind_t::poor}};
    const auto history = document_history_t::from(std::move(song));
    visual::image_cache_t image_cache;
    task_scheduler_t image_scheduler{1, 2};
    visual::image_job_t image_job{image_cache, image_scheduler};
    visual::video_frame_cache_t video_cache;
    task_scheduler_t video_scheduler{1, 2};
    visual::video_frame_job_t video_job{video_cache, video_scheduler};
    sys::player_preview_presenter_t presenter;
    wormedit::ui::player_preview_view_t view{};
    const auto has_kind = [&](visual_event_kind_t kind) {
        return std::ranges::any_of(view.visual_layers, [kind](const auto& layer) { return layer.kind == kind; });
    };
    player_preview_settings_t settings{player_preview_skin_t::mania};
    presenter.populate(view, history, chart_id_t{7}, true, settings, 0, 48'000, image.path.parent_path(),
                       image_job, video_job);
    CHECK(has_kind(visual_event_kind_t::poor));

    settings.show_state_layers = false;
    presenter.populate(view, history, chart_id_t{7}, true, settings, 0, 48'000, image.path.parent_path(),
                       image_job, video_job);
    CHECK_FALSE(view.show_state_layers);
    CHECK_FALSE(has_kind(visual_event_kind_t::poor));
    CHECK(has_kind(visual_event_kind_t::background));
}

namespace {
// How far apart the preview draws the song's two notes.
auto preview_note_gap(const song_document_t& shown) -> float {
    const auto history = document_history_t::from(shown);
    visual::image_cache_t image_cache;
    task_scheduler_t scheduler{1, 2};
    visual::image_job_t image_job{image_cache, scheduler};
    visual::video_frame_cache_t video_cache;
    visual::video_frame_job_t video_job{video_cache, scheduler};
    sys::player_preview_presenter_t presenter;
    wormedit::ui::player_preview_view_t view{};
    presenter.populate(view, history, chart_id_t{7}, true, player_preview_skin_t::mania, 0, 48'000, {},
                       image_job, video_job);
    REQUIRE(view.note_endpoints.size() == 2);
    return std::abs(view.note_endpoints[1].bounds.top - view.note_endpoints[0].bounds.top);
}
}

TEST_CASE("player preview scrolls through SV recipes as export writes them", "[player-preview][sv-recipe]") {
    auto song = document();
    auto& chart = song.charts.front();
    chart.bga_events.clear();
    chart.measures.front().notes = {
        {.id = object_id_t{30}, .position = {measure_id_t{1}, 0}, .lane = lane_id_t{1}},
        {.id = object_id_t{31}, .position = {measure_id_t{1}, 480}, .lane = lane_id_t{1}}};
    chart.sv_recipes = {{.id = recipe_id_t{40}, .name = "double",
        .range = {{measure_id_t{1}, 0}, {measure_id_t{1}, 480}}, .curve = sv_recipe_curve_t::constant,
        .parameters = {.value_from = {2, 1}}}};
    const auto shown = preview_note_gap(song);
    chart.sv_recipes.front().enabled = false;
    CHECK(shown > 1.9 * preview_note_gap(song));
}

TEST_CASE("player preview keeps the first BPM's speed when the chart normalizes it", "[player-preview][bpm-speed]") {
    auto song = document();
    auto& chart = song.charts.front();
    chart.bga_events.clear();
    chart.measures.front().notes = {
        {.id = object_id_t{30}, .position = {measure_id_t{1}, 240}, .lane = lane_id_t{1}},
        {.id = object_id_t{31}, .position = {measure_id_t{1}, 480}, .lane = lane_id_t{1}}};
    // From the first note on, the song runs at half its first BPM: the same rows last twice as long.
    const auto first = chart.bpms.front().beats_per_minute;
    chart.bpms.push_back({.id = object_id_t{32}, .position = {measure_id_t{1}, 240},
                          .beats_per_minute = {first.numerator, first.denominator * 2}});
    const auto authored = preview_note_gap(song);
    chart.normalize_bpm_speed = true;
    CHECK(preview_note_gap(song) == Catch::Approx(2 * authored).epsilon(0.02));
}
