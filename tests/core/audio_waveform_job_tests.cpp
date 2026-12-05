#include <wormedit/audio/waveform_job.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <filesystem>
#include <span>
#include <stop_token>
#include <string_view>
#include <vector>

namespace {

auto fixture_path(std::string_view name) -> std::filesystem::path {
    return std::filesystem::path(WORMEDIT_FIXTURE_DIR) / "audio" / std::string(name);
}

auto register_fixture(wormedit::audio::decoded_source_registry_t& registry,
                      wormedit::asset_id_t asset, std::string_view name)
    -> wormedit::audio::source_registration_outcome_t {
    return registry.create_source({
        .asset = asset,
        .path = fixture_path(name),
        .source = {"fixture:" + std::string(name), "waveform-job:v1"},
    });
}

auto has_failed_analysis_in_completed_job() -> bool {
    using namespace wormedit;
    using namespace wormedit::audio;
    decoded_source_registry_t sources;
    decoded_block_cache_t blocks;
    waveform_cache_t waveforms;
    task_scheduler_t scheduler{1, 1};
    waveform_job_t job{sources, blocks, waveforms, scheduler};
    const auto started = job.request(asset_id_t{7}, 32);
    if (!started) return false;
    auto completion = job.wait();
    if (!completion || !*completion) return false;
    const auto& completed = completion->value();
    if (!completed.payload || completed.payload->status != wormedit::failure_code_t::unavailable)
        return false;
    return completed.generation == *started && completed.identity == asset_id_t{7} &&
           completed.payload != nullptr && !job.is_busy() &&
           !job.poll();
}

} // namespace

TEST_CASE("waveform job publishes the newest bounded scheduler request",
          "[unit][audio][waveform-job][fixture]") {
    using namespace wormedit;
    using namespace wormedit::audio;
    decoded_source_registry_t sources;
    REQUIRE(register_fixture(sources, asset_id_t{1}, "sliced-seek-source.ogg"));
    REQUIRE(register_fixture(sources, asset_id_t{2}, "keysound-c4.ogg"));
    decoded_block_cache_t blocks;
    waveform_cache_t waveforms;
    task_scheduler_t scheduler{1, 4};
    waveform_job_t job{sources, blocks, waveforms, scheduler};

    const auto superseded = job.request(asset_id_t{1}, 64);
    REQUIRE(superseded);
    const auto current = job.request(asset_id_t{2}, 32);
    REQUIRE(current);
    CHECK(*current != *superseded);
    CHECK(job.is_busy());

    const auto completion = job.wait();
    const auto& completed = completion.value().value();
    REQUIRE(completed.payload);
    CHECK(completed.generation == *current);
    CHECK(completed.identity == asset_id_t{2});
    REQUIRE(completed.payload->waveform.has_value());
    CHECK(completed.payload->waveform->key.source.asset_identity == "fixture:keysound-c4.ogg");
    CHECK_FALSE(job.is_busy());
}

TEST_CASE("waveform job rejects invalid and zero-capacity requests",
          "[unit][audio][waveform-job][bounds]") {
    using namespace wormedit;
    using namespace wormedit::audio;
    decoded_source_registry_t sources;
    decoded_block_cache_t blocks;
    waveform_cache_t waveforms;
    task_scheduler_t scheduler{1, 1};
    waveform_job_t job{sources, blocks, waveforms, scheduler, 0};

    CHECK(job.request(asset_id_t{1}, 32).error().code == failure_code_t::invalid_request);
    CHECK(job.request({}, 32).error().code == failure_code_t::invalid_request);
    CHECK_FALSE(job.poll().has_value());
    CHECK_FALSE(job.is_busy());
}

TEST_CASE("completed waveform worker retains an unavailable analysis payload",
          "[unit][audio][waveform-job][negative]") {
    CHECK(has_failed_analysis_in_completed_job());
}

namespace {

// Runs one pass with a resident cache holding a marker block over the analysed frames, and
// returns whether the job's own cache received that block instead of a decoded one.
auto copies_resident_block_before_analysis() -> bool {
    using namespace wormedit;
    using namespace wormedit::audio;
    decoded_source_registry_t sources;
    if (!register_fixture(sources, asset_id_t{2}, "keysound-c4.ogg")) return false;
    const auto binding = sources.binding(asset_id_t{2});
    if (!binding || binding->output_frame_count == 0) return false;
    const auto frames = std::min<std::uint64_t>(binding->output_frame_count, maximum_read_frames);
    const audio_block_key_t key{binding->source, 0};
    decoded_block_cache_t resident;
    const std::vector<float> marker(static_cast<std::size_t>(frames) * 2U, 0.25F);
    if (!resident.store(key, static_cast<std::size_t>(frames), marker)) return false;
    decoded_block_cache_t blocks;
    waveform_cache_t waveforms;
    task_scheduler_t scheduler{1, 1};
    waveform_job_t job{sources, blocks, waveforms, scheduler, 1, &resident};
    if (!job.request(asset_id_t{2}, 32, {.begin_frame = 0, .end_frame = frames})) return false;
    const auto completion = job.wait();
    const auto copied = blocks.find(key);
    return completion && *completion && copied && copied->interleaved_stereo == marker;
}

} // namespace

TEST_CASE("waveform job copies resident blocks into its cache before analysing",
          "[unit][audio][waveform-job][fixture]") {
    CHECK(copies_resident_block_before_analysis());
}
