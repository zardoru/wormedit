#include "song_folder_names.h"

#include <wormedit/core/asset_copy_name.h>
#include <wormedit/core/bms_program_edit.h>
#include <wormedit/formats/bms.h>
#include "../core/text_util.h"

#include <algorithm>
#include <set>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace wormedit {
namespace {

using declarations_t = std::map<std::size_t, std::filesystem::path>;

// Kick.wav of snd\Kick.wav, on every system.
auto plain_filename(const std::filesystem::path& path) -> std::filesystem::path {
    auto text = text_util::path_utf8(path);
    std::ranges::replace(text, '\\', '/');
    return text_util::path_from_utf8(text).filename();
}

// kick for snd\Kick.wav: players take any extension they know, and Windows no notice of case.
auto comparable_stem(const std::filesystem::path& path) -> std::string {
    return text_util::ascii_lowercase(text_util::path_utf8(plain_filename(path).stem()));
}

struct declared_file_t {
    std::size_t source_order{};
    asset_id_t asset;
    std::filesystem::path path;
};

// The files that the #WAV and #BMP lines of an opened chart name.
auto declared_files(const bms_prepared_program_t& prepared) -> std::vector<declared_file_t> {
    std::map<asset_id_t, std::filesystem::path> paths;
    for (const auto& asset : prepared.audio_assets) paths.emplace(asset.id, asset.source_path);
    for (const auto& asset : prepared.visual_assets) paths.emplace(asset.id, asset.source_path);
    std::map<resource_id_t, asset_id_t> assets;
    for (const auto& resource : prepared.resources) assets.emplace(resource.id, resource.asset);
    std::vector<declared_file_t> files;
    for (const auto& node : prepared.program.nodes()) {
        const auto* chart = std::get_if<bms_chart_content_t>(&node.value);
        if (!chart) continue;
        for (const auto& item : chart->items) {
            const auto* declaration = std::get_if<bms_resource_declaration_t>(&item.value);
            if (!declaration || item.provenance.family != format_family_t::bms) continue;
            const auto asset = assets.find(declaration->resource);
            if (asset == assets.end()) continue;
            if (const auto path = paths.find(asset->second); path != paths.end())
                files.push_back({item.provenance.source_order, asset->second, path->second});
        }
    }
    return files;
}

// The paths in the file as it was opened, by where the line stands in it.
auto opened_declarations(const bms_prepared_program_t& prepared) -> declarations_t {
    const auto& source = prepared.source;
    if (!source.original_bytes) return {};
    const auto opened = prepare_bms_program(*source.original_bytes,
        {.encoding_override = source.user_override.value_or(source.detected), .authored_lane_profile = prepared.lane_profile});
    if (!opened.value.prepared) return {};
    declarations_t result;
    for (auto& file : declared_files(*opened.value.prepared)) result.emplace(file.source_order, std::move(file.path));
    return result;
}

auto is_file_of_song(asset_id_t asset, const std::filesystem::path& file, const std::filesystem::path& opened) -> bool {
    const auto stem = comparable_stem(file);
    return stem == comparable_stem(opened) || stem == comparable_stem(make_asset_copy_fallback_filename(asset, plain_filename(opened)));
}

} // namespace

auto song_folder_names_t::from(const song_document_t& song) -> song_folder_names_t {
    song_folder_names_t result;
    for (const auto& program : song.prepared_bms_programs) {
        const auto prepared = program->prepared().with_catalog(song);
        const auto opened = opened_declarations(prepared);
        for (const auto& file : declared_files(prepared)) {
            const auto name = opened.find(file.source_order);
            if (name != opened.end() && is_file_of_song(file.asset, file.path, name->second))
                result.names.emplace(file.asset, name->second);
        }
    }
    return result;
}

auto song_folder_names_t::names_beside(const std::map<asset_id_t, std::filesystem::path>& files) const
    -> std::map<asset_id_t, std::filesystem::path> {
    std::set<std::string> taken;
    for (const auto& [asset, name] : names) taken.insert(comparable_stem(name));
    std::map<asset_id_t, std::filesystem::path> result;
    for (const auto& [asset, file] : files) {
        const bool is_free = taken.insert(comparable_stem(file)).second;
        result.emplace(asset, is_free ? file.filename() : make_asset_copy_fallback_filename(asset, file));
    }
    return result;
}

} // namespace wormedit
