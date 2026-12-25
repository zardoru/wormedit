#pragma once
#include <wormedit/core/operation_state.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>

namespace wormedit::audio {

inline constexpr std::uint32_t output_sample_rate = 44'100;
inline constexpr std::uint32_t output_channel_count = 2;
inline constexpr std::size_t maximum_read_frames = 16'384;

// Sources at least this long are streamed rather than held resident. Their decoders are
// kept open and, for MP3, indexed once so that a seek never rescans the file.
inline constexpr std::uint64_t long_source_frames = 30ULL * output_sample_rate;

// Whether open() builds the MP3 seek table of a long source. Probing only needs geometry.
enum class decoder_index_t { build, skip };

struct stream_info_t {
    std::uint32_t source_sample_rate{};
    std::uint32_t source_channel_count{};
    std::uint64_t source_frame_count{};
    std::uint32_t output_sample_rate{wormedit::audio::output_sample_rate};
    std::uint32_t output_channel_count{wormedit::audio::output_channel_count};
    std::uint64_t output_frame_count{};
    bool seekable{};
};

enum class read_phase_t { success, end_of_stream };

struct read_result_t {
    [[nodiscard]] static auto from(operation_state_t<read_phase_t> status, std::size_t frames_read) noexcept -> read_result_t;
    [[nodiscard]] auto is_success() const noexcept -> bool {
        return !status.has_failure();
    }
    operation_state_t<read_phase_t> status{wormedit::failure_code_t::not_started};
    std::size_t frames_read{};
    auto operator==(const read_result_t&) const -> bool = default;
};

// Output frames of a file that are read as a sound of their own.
struct decoder_range_t {
    std::uint64_t begin_frame{};
    std::uint64_t end_frame{};
    auto operator==(const decoder_range_t&) const -> bool = default;
};

class decoder_t {
  public:
    decoder_t();
    ~decoder_t();

    decoder_t(const decoder_t&) = delete;
    auto operator=(const decoder_t&) -> decoder_t& = delete;
    decoder_t(decoder_t&&) noexcept;
    auto operator=(decoder_t&&) noexcept -> decoder_t&;

    [[nodiscard]] auto open(const std::filesystem::path& path, std::string* error_message = nullptr,
                            decoder_index_t index = decoder_index_t::build) -> bool;
    // Opens only a range of the file, or all of it without one. Frame 0 is then the range's first
    // frame, and info() describes a 44.1 kHz stereo source of the range's length.
    [[nodiscard]] auto open_range(const std::filesystem::path& path, std::optional<decoder_range_t> range,
                                  std::string* error_message = nullptr,
                                  decoder_index_t index = decoder_index_t::build) -> bool;
    // Owns a normalized 44.1 kHz stereo PCM copy for generated internal
    // sources such as metronome clicks.
    [[nodiscard]] auto open_pcm(std::span<const float> interleaved_stereo,
                                std::string* error_message = nullptr) -> bool;
    void close() noexcept;

    [[nodiscard]] auto is_open() const noexcept -> bool;
    [[nodiscard]] auto info() const noexcept -> std::optional<stream_info_t>;
    [[nodiscard]] auto seek(std::uint64_t output_frame) noexcept -> bool;
    // Seeks and reads under one decoder lock so independent background jobs
    // cannot interleave positions on a shared decoder instance.
    [[nodiscard]] auto read_at(std::uint64_t output_frame, std::span<float> interleaved_stereo,
                               std::size_t requested_frames) noexcept -> read_result_t;
    [[nodiscard]] auto read_frames(std::span<float> interleaved_stereo,
                                  std::size_t requested_frames) noexcept -> read_result_t;
    [[nodiscard]] auto read_frames_at(std::uint64_t output_frame,
                                     std::span<float> interleaved_stereo,
                                     std::size_t requested_frames) noexcept -> read_result_t;

  private:
    struct impl_t;
    std::unique_ptr<impl_t> impl_;
};

} // namespace wormedit::audio
