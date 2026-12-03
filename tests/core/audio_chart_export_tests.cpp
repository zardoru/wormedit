#include "sys/audio/chart_audio_export.h"
#include <wormedit/audio/decoder.h>
#include <wormedit/audio/slice_render.h>
#include <wormedit/audio/stream_encoder.h>
#include <wormedit/formats/bmson.h>
#include "../support/temporary_directory.h"
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <array>
#include <chrono>
#include <cmath>
#include <thread>

namespace {
using namespace wormedit;

// 120 BPM: a keysound note at 0 s and a BGM event at 1 s, each playing a 0.1 s tone.
// The tone ends at frame 48,510, inside the third 16,384-frame render chunk.
constexpr std::uint64_t chart_frames = 3U * 16'384U;

struct chart_fixture_t {
    test::temporary_directory_t directory;
    sys::chart_audio_export_request_t request;

    static auto make(export_audio_codec_t codec) -> chart_fixture_t {
        auto directory = test::temporary_directory_t::from();
        REQUIRE(directory);
        const std::vector<float> tone(4410U * 2U, 0.5F);
        const auto wav = audio::encode_wav_float32(tone, audio::output_sample_rate);
        REQUIRE(create_file_atomic(directory->path() / "tone.wav", wav, wav.size()));
        const std::string source = R"({"version":"1.0.0","info":{"title":"Render","mode_hint":"beat-7k","resolution":240,"init_bpm":120},"lines":[{"y":0},{"y":960}],"sound_channels":[{"name":"tone.wav","notes":[{"x":1,"y":0,"c":false},{"x":0,"y":480,"c":false}]}]})";
        const auto parsed = parse_bmson_bytes(std::as_bytes(std::span{source.data(), source.size()}));
        REQUIRE((parsed.ok() && parsed.value));
        const auto& document = *parsed.value;
        const export_audio_settings_t encoding{.codec = codec, .mp3_bitrate_kbps = 192};
        chart_fixture_t fixture{.directory = std::move(*directory), .request = {}};
        fixture.request = {.document = document,
            .settings = {.project = document.id.value, .chart = document.charts.front().id.value,
                .revision = document.revision, .filename = "render" + std::string{encoding.extension()},
                .encoding = encoding},
            .sources = {.asset_base = fixture.directory.path()}};
        return fixture;
    }
    [[nodiscard]] auto output() const -> std::filesystem::path {
        return directory.path() / request.settings.filename;
    }
    [[nodiscard]] auto entry_count() const -> std::ptrdiff_t {
        return std::distance(std::filesystem::directory_iterator{directory.path()}, std::filesystem::directory_iterator{});
    }
};

auto decoded_frames(const std::filesystem::path& path) -> std::uint64_t {
    audio::decoder_t decoder;
    REQUIRE(decoder.open(path));
    REQUIRE(decoder.info());
    return decoder.info()->output_frame_count;
}

auto sample_at(const std::filesystem::path& path, std::uint64_t frame) -> float {
    audio::decoder_t decoder;
    REQUIRE(decoder.open(path));
    std::array<float, 2> pcm{};
    REQUIRE(decoder.read_frames_at(frame, pcm, 1).frames_read == 1);
    return pcm[0];
}

void publish(const sys::chart_audio_export_job_t::work_outcome_t& prepared) {
    INFO((prepared ? "prepared" : prepared.error().message));
    REQUIRE(prepared);
    CHECK_FALSE(std::filesystem::exists(prepared->destination));
    REQUIRE(prepared->file->publish(prepared->replace_existing));
}
} // namespace

TEST_CASE("Chart audio renders keysounds and BGM from zero until the last sound ends", "[unit][audio][chart-audio-export]") {
    auto fixture = chart_fixture_t::make(export_audio_codec_t::wav);
    publish(sys::prepare_chart_audio_export(fixture.request, {}));
    const auto path = fixture.output();
    CHECK(decoded_frames(path) == chart_frames);
    CHECK(std::abs(sample_at(path, 100)) > 0.2F);
    CHECK(sample_at(path, 30'000) == 0.0F);
    CHECK(std::abs(sample_at(path, 44'100 + 100)) > 0.2F);
    CHECK(sample_at(path, 48'600) == 0.0F);
    CHECK(fixture.entry_count() == 2);
}

TEST_CASE("Chart audio keeps the exact length in every available encoder", "[unit][audio][chart-audio-export]") {
    const auto codec = GENERATE(export_audio_codec_t::ogg, export_audio_codec_t::mp3);
    if (!audio::stream_encoder_t::can_encode(codec)) SKIP("Encoder unavailable in this build");
    auto fixture = chart_fixture_t::make(codec);
    publish(sys::prepare_chart_audio_export(fixture.request, {}));
    CHECK(decoded_frames(fixture.output()) == chart_frames);
}

TEST_CASE("Chart audio drops frames removed by export cuts", "[unit][audio][chart-audio-export][export-cut]") {
    auto fixture = chart_fixture_t::make(export_audio_codec_t::wav);
    fixture.request.document.export_cuts = {{.id = object_id_t{900001}, .begin_milliseconds = 250, .end_milliseconds = 500}};
    publish(sys::prepare_chart_audio_export(fixture.request, {}));
    CHECK(decoded_frames(fixture.output()) == chart_frames - 11'025U);
}

TEST_CASE("Chart audio refuses existing files, assets, wrong extensions and cancellation without leftovers", "[unit][audio][chart-audio-export]") {
    auto fixture = chart_fixture_t::make(export_audio_codec_t::wav);
    const auto existing = fixture.output();
    REQUIRE(create_file_atomic(existing, "keep", 1024));
    const auto asset_size = std::filesystem::file_size(fixture.directory.path() / "tone.wav");
    std::stop_source stop;
    SECTION("existing output") {}
    SECTION("project asset") {
        fixture.request.settings.filename = "tone.wav";
        fixture.request.settings.replace_existing = true;
    }
    SECTION("wrong extension") {
        fixture.request.settings.filename = "render.ogg";
        fixture.request.settings.replace_existing = true;
    }
    SECTION("cancel") {
        fixture.request.settings.replace_existing = true;
        stop.request_stop();
    }
    CHECK_FALSE(sys::prepare_chart_audio_export(fixture.request, stop.get_token()));
    CHECK(std::filesystem::file_size(existing) == 4);
    CHECK(std::filesystem::file_size(fixture.directory.path() / "tone.wav") == asset_size);
    CHECK(fixture.entry_count() == 2);
}

TEST_CASE("Chart audio refuses a chart without sounds", "[unit][audio][chart-audio-export]") {
    auto fixture = chart_fixture_t::make(export_audio_codec_t::wav);
    fixture.request.document.charts.front().sound_channels.clear();
    for (auto& measure : fixture.request.document.charts.front().measures) {
        measure.notes.clear();
        measure.bgm_events.clear();
    }
    CHECK_FALSE(sys::prepare_chart_audio_export(fixture.request, {}));
    CHECK(fixture.entry_count() == 1);
}

TEST_CASE("Chart audio runtime publishes a current export when polled", "[unit][audio][chart-audio-export]") {
    auto fixture = chart_fixture_t::make(export_audio_codec_t::wav);
    auto history = document_history_t::from(fixture.request.document);
    auto action = fixture.request.settings;
    action.project = history.document.id.value;
    action.revision = history.document.revision;
    auto bound = workspace_controller_t::from(history);
    REQUIRE(bound.value);
    auto workspace = std::move(*bound.value);
    task_scheduler_t scheduler{1, 4};
    sys::runtime::chart_audio_export_t runtime{scheduler};
    CHECK(runtime.codecs().is_available(export_audio_codec_t::wav));
    const auto started = runtime.start(history.document, action, fixture.request.sources);
    INFO((started ? "started" : started.error().message));
    REQUIRE(started);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{10};
    std::optional<std::string> message;
    while (!message && std::chrono::steady_clock::now() < deadline) {
        message = runtime.poll(history, workspace);
        std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
    REQUIRE(message);
    INFO(*message);
    CHECK(decoded_frames(fixture.output()) == chart_frames);
}
