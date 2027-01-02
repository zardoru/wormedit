#pragma once

#include <wormedit/core/document.h>

#include <cstddef>
#include <filesystem>
#include <string>
#include <vector>

namespace wormedit {
struct stepmania_parse_options_t;
namespace format_detail { struct id_source_t; }
}

namespace wormedit::stepmania_detail {

struct field_t;

auto add_audio_resource(song_document_t& song, format_detail::id_source_t& ids,
                        const stepmania_parse_options_t& options, const std::string& name,
                        const std::filesystem::path& path, resource_role_t role,
                        std::string source_field, std::size_t source_order) -> resource_id_t;
void add_stepmania_music(const std::vector<field_t>& fields,
                         const stepmania_parse_options_t& options,
                         song_document_t& song, format_detail::id_source_t& ids);
// Adds one event to every chart, so the charts must already be in the song.
void add_stepmania_background(const std::vector<field_t>& fields,
                              const stepmania_parse_options_t& options,
                              song_document_t& song, format_detail::id_source_t& ids,
                              std::size_t& total_events);

} // namespace wormedit::stepmania_detail
