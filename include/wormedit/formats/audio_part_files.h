#pragma once

#include <wormedit/core/document.h>
#include <wormedit/core/result.h>

#include <filesystem>
#include <stop_token>
#include <string>

namespace wormedit {

struct audio_part_file_options_t {
    // Where the song's relative paths start.
    std::filesystem::path source_directory;
    // Gets a new folder for the files. The song names them with relative paths when this is
    // source_directory, and with absolute ones otherwise.
    std::filesystem::path parent;
    std::stop_token stop{};
};

// A copy of a song whose slices are real files, for writers and players that need one file per
// sound. The files go away with it.
class song_with_part_files_t {
  public:
    // Writes one WAV per slice. A song without slices is copied as it is, and nothing is written.
    [[nodiscard]] static auto from(song_document_t song, const audio_part_file_options_t& options)
        -> result_t<song_with_part_files_t, std::string>;

    song_with_part_files_t(song_with_part_files_t&&) noexcept;
    auto operator=(song_with_part_files_t&&) -> song_with_part_files_t& = delete;
    ~song_with_part_files_t();

    [[nodiscard]] auto document() const -> const song_document_t& { return song_; }
    // The new folder; empty when there was nothing to write.
    [[nodiscard]] auto folder() const -> const std::filesystem::path& { return folder_; }

  private:
    explicit song_with_part_files_t(song_document_t song) : song_(std::move(song)) {}

    song_document_t song_;
    std::filesystem::path folder_;
};

} // namespace wormedit
