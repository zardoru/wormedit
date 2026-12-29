#include <wormedit/audio/decoder.h>
#include <wormedit/audio/slice_render.h>
#include <wormedit/core/resource_file_copy.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <limits>
#include <numbers>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

struct duration_case_t {
    const char* name;
    double seconds;
};

constexpr std::array duration_cases{
    duration_case_t{"keysound-c4", 0.22},
    duration_case_t{"keysound-e4", 0.22},
    duration_case_t{"keysound-g4", 0.22},
    duration_case_t{"polyphonic-chord", 0.50},
    duration_case_t{"sliced-seek-source", 12.0},
    duration_case_t{"silence", 1.0},
};

constexpr std::array<std::pair<double, double>, 6> seek_regions{{
    {0.20, 220.0},
    {2.20, 277.0},
    {4.20, 330.0},
    {6.20, 392.0},
    {8.20, 440.0},
    {10.20, 523.0},
}};

constexpr std::array<double, 6> silence_centers{
    1.0, 3.0, 5.0, 7.0, 9.0, 11.0,
};

void check_mp3_continuity(bool value) { REQUIRE(value); }

TEST_CASE("adjacent MP3 read_at blocks agree with continuous reads across intervening seeks",
          "[audio][decoder][fixture]") {
    using namespace wormedit::audio;
    const auto path = std::filesystem::path{WORMEDIT_FIXTURE_DIR} / "audio/sliced-seek-source.mp3";
    decoder_t positioned;
    decoder_t continuous;
    REQUIRE(positioned.open(path));
    REQUIRE(continuous.open(path));
    std::vector<float> expected(maximum_read_frames * output_channel_count);
    std::vector<float> actual(expected.size());
    for (std::size_t block = 0; block < 10; ++block) {
        const auto before = continuous.read_frames(expected, maximum_read_frames);
        const auto after = positioned.read_frames_at(block * maximum_read_frames, actual, maximum_read_frames);
        check_mp3_continuity(before.status == read_phase_t::success);
        check_mp3_continuity(after.status == read_phase_t::success);
        check_mp3_continuity(before.frames_read == after.frames_read);
        check_mp3_continuity(actual == expected);
    }
    check_mp3_continuity(positioned.seek(0));
    check_mp3_continuity(continuous.seek(0));
    check_mp3_continuity(positioned.read_frames_at(0, actual, maximum_read_frames).status == read_phase_t::success);
    check_mp3_continuity(continuous.read_frames(expected, maximum_read_frames).status == read_phase_t::success);
    check_mp3_continuity(actual == expected);
}

auto is_same_block(const wormedit::audio::read_result_t& read, std::span<const float> actual,
                   const wormedit::audio::read_result_t& wanted, std::span<const float> expected) -> bool {
    const auto samples = wanted.frames_read * wormedit::audio::output_channel_count;
    return !read.status.has_failure() && read.frames_read == wanted.frames_read &&
           std::ranges::equal(actual.first(samples), expected.first(samples));
}

// The first frames of the blocks that read differently after a seek than from start to end.
auto misplaced_blocks(wormedit::audio::decoder_t& continuous, wormedit::audio::decoder_t& positioned)
    -> std::vector<std::uint64_t> {
    using namespace wormedit::audio;
    const auto frames = continuous.info()->output_frame_count;
    std::vector<float> expected(maximum_read_frames * output_channel_count);
    std::vector<float> actual(expected.size());
    std::vector<std::uint64_t> misplaced;
    for (std::uint64_t first = 0; first < frames; first += maximum_read_frames) {
        const auto count = static_cast<std::size_t>(std::min<std::uint64_t>(maximum_read_frames, frames - first));
        const auto wanted = continuous.read_frames(expected, count);
        // Going back to the start first makes every read a seek.
        const auto is_positioned = positioned.seek(0) && positioned.seek(first);
        const auto read = positioned.read_frames(actual, count);
        if (!is_positioned || wanted.frames_read != count || !is_same_block(read, actual, wanted, expected))
            misplaced.push_back(first);
    }
    return misplaced;
}

TEST_CASE("MP3 seeks land on the exact sample when the file stores an encoder delay",
          "[audio][decoder][fixture]") {
    using namespace wormedit::audio;
    const auto path = std::filesystem::path{WORMEDIT_FIXTURE_DIR} / "audio/encoder-delay.mp3";
    for (const auto index : {decoder_index_t::build, decoder_index_t::skip}) {
        CAPTURE(index == decoder_index_t::build);
        decoder_t continuous;
        decoder_t positioned;
        REQUIRE(continuous.open(path, nullptr, index));
        REQUIRE(positioned.open(path, nullptr, index));
        REQUIRE(continuous.info()->output_frame_count > long_source_frames);
        CHECK(misplaced_blocks(continuous, positioned) == std::vector<std::uint64_t>{});
    }
}

auto fixture_audio_path(std::string_view name, std::string_view extension)
    -> std::filesystem::path {
    return std::filesystem::path(WORMEDIT_FIXTURE_DIR) / "audio" /
           (std::string(name) + "." + std::string(extension));
}

void check_validated_import_copy(const wormedit::project_asset_copy_outcome_t& copied,
                                 bool validated, std::string_view extension) {
    INFO("extension: " << extension << ", status: "
         << (copied ? static_cast<int>(copied->status) : static_cast<int>(copied.error().code))
         << ", message: " << (copied ? std::string_view{} : std::string_view{copied.error().message}));
    CHECK(validated);
    CHECK(copied);
}

TEST_CASE("audio import-copy validates the byte-verified temporary before publication",
          "[unit][audio][resources]") {
    const auto root = std::filesystem::temp_directory_path() /
                      ("wormedit-audio-import-copy-" +
                       std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    REQUIRE(std::filesystem::create_directory(root));
    for (const auto extension : {"ogg", "mp3"}) {
        wormedit::project_asset_copy_request_t request{
            .project_directory = root,
            .source_path = fixture_audio_path("keysound-c4", extension),
            .asset = wormedit::asset_id_t{extension[0] == 'o' ? 1U : 2U}};
        bool validated{};
        request.validate_temporary = [&](const std::filesystem::path& temporary) {
            wormedit::audio::decoder_t decoder;
            validated = decoder.open(temporary);
            return validated;
        };
        const auto copied = wormedit::create_project_asset_copy(request);
        check_validated_import_copy(copied, validated, extension);
    }
    std::error_code error;
    std::filesystem::remove_all(root, error);
    CHECK_FALSE(error);
}

auto open_fixture(wormedit::audio::decoder_t& decoder, const std::filesystem::path& path) -> bool {
    std::string error;
    const auto opened = decoder.open(path, &error);
    INFO("decoder open error: " << error);
    return opened;
}

auto window_rms(std::span<const float> samples) -> double {
    if (samples.empty()) {
        return 0.0;
    }
    double square_sum{};
    for (const auto sample : samples) {
        square_sum += static_cast<double>(sample) * sample;
    }
    return std::sqrt(square_sum / static_cast<double>(samples.size()));
}

auto goertzel_power(std::span<const float> interleaved_stereo,
                    std::size_t frames,
                    double frequency) -> double {
    const auto omega = 2.0 * std::numbers::pi * frequency /
                       wormedit::audio::output_sample_rate;
    const auto coefficient = 2.0 * std::cos(omega);
    double previous{};
    double previous_previous{};
    for (std::size_t frame = 0; frame < frames; ++frame) {
        const auto mono = (static_cast<double>(interleaved_stereo[frame * 2]) +
                           interleaved_stereo[frame * 2 + 1]) * 0.5;
        const auto current = mono + coefficient * previous - previous_previous;
        previous_previous = previous;
        previous = current;
    }
    return std::max(0.0, previous * previous + previous_previous * previous_previous -
                             coefficient * previous * previous_previous);
}

auto estimate_frequency(std::span<const float> interleaved_stereo,
                        std::size_t frames,
                        double expected_frequency) -> double {
    auto best_frequency = expected_frequency;
    auto best_power = -1.0;
    for (int step = -20; step <= 20; ++step) {
        const auto frequency = expected_frequency + step * 0.5;
        const auto power = goertzel_power(interleaved_stereo, frames, frequency);
        if (power > best_power) {
            best_power = power;
            best_frequency = frequency;
        }
    }
    return best_frequency;
}

auto expected_tone_is_dominant(std::span<const float> interleaved_stereo,
                               std::size_t frames,
                               double expected_frequency) -> bool {
    const auto expected_power = goertzel_power(interleaved_stereo, frames,
                                               expected_frequency);
    for (const auto other_frequency : {220.0, 277.0, 330.0, 392.0, 440.0, 523.0}) {
        if (std::abs(other_frequency - expected_frequency) < 0.5) {
            continue;
        }
        if (goertzel_power(interleaved_stereo, frames, other_frequency) > expected_power) {
            return false;
        }
    }
    return true;
}

} // namespace

TEST_CASE("MP3 and Ogg fixtures decode completely to normalized stereo PCM",
          "[unit][audio][decoder]") {
    for (const auto extension : {"mp3", "ogg"}) {
        for (const auto& fixture : duration_cases) {
            CAPTURE(extension, fixture.name, fixture.seconds);
            wormedit::audio::decoder_t decoder;
            REQUIRE(open_fixture(decoder, fixture_audio_path(fixture.name, extension)));

            const auto stream_info = decoder.info();
            REQUIRE(stream_info.has_value());
            CHECK(stream_info->source_sample_rate > 0);
            CHECK(stream_info->source_channel_count > 0);
            CHECK(stream_info->source_frame_count > 0);
            CHECK(stream_info->seekable);
            CHECK(stream_info->output_sample_rate == 44'100);
            CHECK(stream_info->output_channel_count == 2);
            CHECK(stream_info->output_frame_count > 0);

            std::vector<float> block(
                wormedit::audio::maximum_read_frames *
                wormedit::audio::output_channel_count);
            std::uint64_t frames_decoded{};
            for (std::size_t iteration = 0; iteration < 128; ++iteration) {
                const auto read = decoder.read_frames(block,
                                               wormedit::audio::maximum_read_frames);
                CHECK(read.frames_read <= wormedit::audio::maximum_read_frames);
                frames_decoded += read.frames_read;
                if (read.status == wormedit::audio::read_phase_t::end_of_stream) {
                    break;
                }
                REQUIRE(read.status == wormedit::audio::read_phase_t::success);
                REQUIRE(iteration < 127);
            }
            CHECK(frames_decoded == stream_info->output_frame_count);
            const auto decoded_seconds = static_cast<double>(frames_decoded) /
                                         stream_info->output_sample_rate;
            CHECK(std::abs(decoded_seconds - fixture.seconds) <= 0.060);
        }
    }
}

TEST_CASE("decoder enforces the 16384-frame request and stereo output buffer bounds",
          "[unit][audio][decoder]") {
    wormedit::audio::decoder_t decoder;
    REQUIRE(open_fixture(decoder, fixture_audio_path("sliced-seek-source", "ogg")));

    std::vector<float> buffer(
        wormedit::audio::maximum_read_frames * wormedit::audio::output_channel_count);
    CHECK(decoder.read_frames(buffer, wormedit::audio::maximum_read_frames + 1) ==
          wormedit::audio::read_result_t{.status = wormedit::failure_code_t::capacity_exceeded});
    CHECK(decoder.read_frames(std::span<float>(buffer.data(), buffer.size() - 1),
                       wormedit::audio::maximum_read_frames)
              == wormedit::audio::read_result_t{.status = wormedit::failure_code_t::invalid_request});
}

TEST_CASE("MP3 and Ogg seek to the authored tone and silence regions",
          "[unit][audio][decoder][seek]") {
    constexpr auto window_frames = wormedit::audio::output_sample_rate / 4;
    std::vector<float> window(window_frames * wormedit::audio::output_channel_count);

    for (const auto extension : {"mp3", "ogg"}) {
        CAPTURE(extension);
        wormedit::audio::decoder_t decoder;
        REQUIRE(open_fixture(decoder,
                             fixture_audio_path("sliced-seek-source", extension)));

        for (const auto& [center_seconds, expected_frequency] : seek_regions) {
            CAPTURE(center_seconds, expected_frequency);
            const auto center_frame = static_cast<std::uint64_t>(std::llround(
                center_seconds * wormedit::audio::output_sample_rate));
            const auto first_frame = center_frame - window_frames / 2;
            REQUIRE(decoder.seek(first_frame));
            const auto read = decoder.read_frames(window, window_frames);
            REQUIRE(read.status == wormedit::audio::read_phase_t::success);
            REQUIRE(read.frames_read == window_frames);

            const auto rms = window_rms(window);
            const auto dbfs = 20.0 * std::log10(std::max(rms, 1.0e-12));
            CHECK(dbfs >= -24.0);
            CHECK(dbfs <= -12.0);
            CHECK(expected_tone_is_dominant(window, window_frames,
                                            expected_frequency));
            CHECK(std::abs(estimate_frequency(window, window_frames,
                                              expected_frequency) -
                           expected_frequency) <= 5.0);
        }

        for (const auto center_seconds : silence_centers) {
            CAPTURE(center_seconds);
            const auto center_frame = static_cast<std::uint64_t>(std::llround(
                center_seconds * wormedit::audio::output_sample_rate));
            const auto first_frame = center_frame - window_frames / 2;
            REQUIRE(decoder.seek(first_frame));
            const auto read = decoder.read_frames(window, window_frames);
            REQUIRE(read.status == wormedit::audio::read_phase_t::success);
            REQUIRE(read.frames_read == window_frames);
            const auto rms = window_rms(window);
            const auto dbfs = 20.0 * std::log10(std::max(rms, 1.0e-12));
            CHECK(dbfs < -45.0);
        }
    }
}

namespace {
auto expected_decoder_reads_keep_eof_and_positioned_counts() -> bool {
    using namespace wormedit::audio;
    decoder_t decoder;
    const std::vector<float> pcm{0.25F, 0.5F, 0.75F, 1.0F};
    if (!decoder.open_pcm(pcm)) return false;
    std::vector<float> output(8);
    const auto first = decoder.read_frames(output, 4);
    if (!first.is_success()) return false;
    const auto positioned = decoder.read_frames_at(1, output, 4);
    if (!positioned.is_success()) return false;
    const auto remaining = decoder.read_frames(output, 1);
    return first.status == read_phase_t::end_of_stream && first.frames_read == 2 &&
           positioned.status == read_phase_t::end_of_stream && positioned.frames_read == 1 &&
           remaining.status == read_phase_t::end_of_stream && remaining.frames_read == 0;
}
} // namespace

TEST_CASE("decoder expected reads keep EOF payloads and positioned cursor behavior",
          "[unit][audio][decoder][result][eof]") {
    CHECK(expected_decoder_reads_keep_eof_and_positioned_counts());
}

namespace {
// Peak of a fully decoded 44099 Hz sine; resampling it to 44100 Hz once diverged to Inf/NaN.
auto near_output_rate_resampled_peak() -> float {
    using namespace wormedit::audio;
    constexpr std::uint32_t source_rate = 44'099;
    std::vector<float> pcm(static_cast<std::size_t>(source_rate) * output_channel_count);
    for (std::size_t index = 0; index < pcm.size(); ++index)
        pcm[index] = 0.9F * static_cast<float>(std::sin(static_cast<double>(index / 2) * 0.05));
    const auto path = std::filesystem::temp_directory_path() / "wormedit-near-rate-source.wav";
    {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out << encode_wav_pcm16(pcm, source_rate);
    }
    decoder_t decoder;
    if (!decoder.open(path)) return std::numeric_limits<float>::infinity();
    std::vector<float> block(maximum_read_frames * output_channel_count);
    float peak{};
    for (;;) {
        const auto read = decoder.read_frames(block, maximum_read_frames);
        for (std::size_t index = 0; index < read.frames_read * output_channel_count; ++index)
            peak = std::isfinite(block[index]) ? std::max(peak, std::abs(block[index]))
                                               : std::numeric_limits<float>::infinity();
        if (read.status != read_phase_t::success || read.frames_read == 0) break;
    }
    std::error_code error;
    std::filesystem::remove(path, error);
    return peak;
}
} // namespace

TEST_CASE("a source one hertz off the output rate resamples without diverging",
          "[unit][audio][decoder][resample]") {
    CHECK(near_output_rate_resampled_peak() < 1.0F);
}

namespace {
// Decodes a float WAV whose data holds NaN and both infinities; returns the samples read.
auto decoded_non_finite_wav() -> std::vector<float> {
    using namespace wormedit::audio;
    const std::vector<float> pcm{0.5F, std::numeric_limits<float>::quiet_NaN(),
                                 std::numeric_limits<float>::infinity(), -0.25F,
                                 -std::numeric_limits<float>::infinity(), 0.75F};
    const auto path = std::filesystem::temp_directory_path() / "wormedit-non-finite-source.wav";
    {
        // encode_wav_float32 refuses non-finite data, so the samples follow its header raw.
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out << encode_wav_float32_header(pcm.size() / output_channel_count, output_sample_rate);
        out.write(reinterpret_cast<const char*>(pcm.data()),
                  static_cast<std::streamsize>(pcm.size() * sizeof(float)));
    }
    decoder_t decoder;
    std::vector<float> samples(maximum_read_frames * output_channel_count);
    const auto read = decoder.open(path) ? decoder.read_frames(samples, maximum_read_frames)
                                         : read_result_t::from(wormedit::failure_code_t::unavailable, 0);
    samples.resize(read.frames_read * output_channel_count);
    std::error_code error;
    std::filesystem::remove(path, error);
    return samples;
}
} // namespace

TEST_CASE("decoded samples are never NaN or infinite", "[unit][audio][decoder]") {
    CHECK(decoded_non_finite_wav() == std::vector<float>{0.5F, 0.0F, 0.0F, -0.25F, 0.0F, 0.75F});
}

namespace {
// A broken keysound cut down to what still passes for an MP3: it states more than one read block of audio,
// but only 768 frames decode.
auto write_false_mp3(const std::filesystem::path& path) -> void {
    struct run_t {
        std::string_view bytes;
        int count;
    };
    constexpr std::string_view zeros{"\0\0\0\0", 4};
    constexpr std::string_view ones{"\0\0\xff\xff", 4};
    constexpr std::array runs{run_t{zeros, 1}, run_t{ones, 8}, run_t{zeros, 9}, run_t{ones, 2}, run_t{zeros, 4},
                              run_t{ones, 5}, run_t{zeros, 3}, run_t{ones, 29}, run_t{zeros, 6}, run_t{ones, 5},
                              run_t{zeros, 5}, run_t{ones, 44}, run_t{{"\0\0\xff\0", 4}, 1},
                              run_t{{"\xff\xff\0\0", 4}, 59}, run_t{{"\xff\xff", 2}, 1}};
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    for (const auto& run : runs)
        for (int index = 0; index < run.count; ++index) out << run.bytes;
}
} // namespace

TEST_CASE("a file that only looks like an MP3 does not open", "[unit][audio][decoder]") {
    const auto path = std::filesystem::temp_directory_path() / "wormedit-not-audio.ogg";
    write_false_mp3(path);
    wormedit::audio::decoder_t decoder;
    std::string message;
    CHECK_FALSE(decoder.open(path, &message));
    CHECK(message == "the file is damaged or is not audio");
    std::error_code error;
    std::filesystem::remove(path, error);
}
