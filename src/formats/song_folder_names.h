#pragma once

#include <wormedit/core/document.h>

#include <filesystem>
#include <map>

namespace wormedit {

// What the BMS charts that were opened call their sounds and images: the names in the song's own folder.
// A project saved elsewhere has copies under other names, and players may find kick.ogg for kick.wav.
struct song_folder_names_t {
    // A sound that was added in the project, or whose file was replaced, has no name here.
    std::map<asset_id_t, std::filesystem::path> names;

    [[nodiscard]] static auto from(const song_document_t& song) -> song_folder_names_t;
    // Names for `files`, to be written beside a chart in the song's folder without hiding a file of the song.
    [[nodiscard]] auto names_beside(const std::map<asset_id_t, std::filesystem::path>& files) const
        -> std::map<asset_id_t, std::filesystem::path>;
};

} // namespace wormedit
