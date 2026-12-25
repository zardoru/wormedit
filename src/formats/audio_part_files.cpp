#include <wormedit/formats/audio_part_files.h>

#include <wormedit/audio/decoder.h>
#include <wormedit/audio/slice_render.h>
#include <wormedit/core/atomic_file_storage.h>
#include <wormedit/core/bms_program_edit.h>
#include "../audio/slice_reading.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <map>
#include <optional>
#include <system_error>
#include <utility>
#include <vector>

namespace wormedit {
namespace {

// A new folder nobody else uses, or the reason there is none.
auto create_private_folder(const std::filesystem::path& parent) -> result_t<std::filesystem::path, std::string> {
    static std::atomic<std::uint64_t> sequence{1};
    std::error_code error;
    for (int attempt = 0; attempt < 32; ++attempt) {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        auto folder = parent / (".wormedit-slices-" + std::to_string(stamp) + "-" + std::to_string(sequence.fetch_add(1)));
        if (std::filesystem::create_directory(folder, error)) {
            std::filesystem::permissions(folder, std::filesystem::perms::owner_all, error);
            return folder;
        }
        if (error) break;
    }
    return std::unexpected("Could not create a folder for the slices in " + parent.string() + ".");
}

// Slices of one file, so each file is opened once.
auto slices_by_file(song_document_t& song) -> std::map<std::filesystem::path, std::vector<audio_asset_t*>> {
    std::map<std::filesystem::path, std::vector<audio_asset_t*>> files;
    for (auto& asset : song.audio_assets)
        if (asset.part) files[asset.part->file].push_back(&asset);
    return files;
}

// Writes one slice and points it at its file.
auto write_slice(audio::decoder_t& decoder, audio_asset_t& asset, const std::filesystem::path& folder,
                 const audio_part_file_options_t& options) -> std::optional<std::string> {
    std::vector<float> samples;
    if (!audio::read_slice(decoder, {asset.part->begin_frame, asset.part->end_frame}, samples))
        return "The slice " + asset.source_path.filename().string() + " lies past the end of " +
               asset.part->file.filename().string() + ".";
    // Slices from different folders may share a name.
    const auto directory = folder / std::to_string(asset.id.value);
    std::error_code error;
    std::filesystem::create_directory(directory, error);
    const auto path = directory / asset.source_path.filename();
    const auto bytes = audio::encode_wav_pcm16(samples, audio::output_sample_rate);
    if (const auto saved = create_file_atomic(path, bytes, bytes.size()); !saved) return saved.error();
    asset.source_path = options.parent == options.source_directory ? path.lexically_relative(options.parent) : path;
    asset.part.reset();
    return std::nullopt;
}

auto write_slices(song_document_t& song, const std::filesystem::path& folder,
                  const audio_part_file_options_t& options) -> std::optional<std::string> {
    for (const auto& [file, assets] : slices_by_file(song)) {
        audio::decoder_t decoder;
        std::string message;
        const auto path = file.is_absolute() ? file : options.source_directory / file;
        if (!decoder.open(path, &message)) return "Cannot read " + path.string() + ": " + message;
        for (auto* asset : assets) {
            if (options.stop.stop_requested()) return "Writing the slices was cancelled.";
            if (auto failure = write_slice(decoder, *asset, folder, options)) return failure;
        }
    }
    return std::nullopt;
}

} // namespace

song_with_part_files_t::song_with_part_files_t(song_with_part_files_t&& other) noexcept
    : song_(std::move(other.song_)), folder_(std::exchange(other.folder_, {})) {}

song_with_part_files_t::~song_with_part_files_t() {
    if (folder_.empty()) return;
    std::error_code ignored;
    std::filesystem::remove_all(folder_, ignored);
}

auto song_with_part_files_t::from(song_document_t song, const audio_part_file_options_t& options)
    -> result_t<song_with_part_files_t, std::string> {
    song_with_part_files_t result{std::move(song)};
    if (std::ranges::none_of(result.song_.audio_assets, [](const auto& asset) { return asset.part.has_value(); }))
        return result;
    auto folder = create_private_folder(options.parent);
    if (!folder) return std::unexpected(std::move(folder.error()));
    result.folder_ = std::move(*folder);
    const auto before = result.song_;
    if (auto failure = write_slices(result.song_, result.folder_, options)) return std::unexpected(std::move(*failure));
    if (const auto diagnostics = reconcile_bms_program_catalogs(before, result.song_); !diagnostics.empty())
        return std::unexpected(diagnostics.front().message);
    return result;
}

} // namespace wormedit
