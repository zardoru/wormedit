#pragma once

#include <wormedit/formats/stepmania.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace wormedit {
namespace format_detail { struct id_source_t; }
}

namespace wormedit::stepmania_detail {

struct field_t;
struct note_row_t;

// The song-level #KEYSOUNDS list. Entries keep their list position so a note's
// `[n]` index addresses them directly; an unusable entry stays as a placeholder.
struct keysound_list_t {
    std::vector<std::string> names;
    std::vector<std::optional<std::filesystem::path>> paths;
    std::size_t order{};
};

struct keysound_context_t {
    keysound_list_t list;
    song_document_t& song;
    format_detail::id_source_t& ids;
    const stepmania_parse_options_t& options;
    std::map<std::size_t, resource_id_t> resolved;
    std::map<std::string, resource_id_t> by_path;
};

struct note_cell_sound_t {
    std::optional<resource_id_t> resource;
    std::string suffix;
};

void append_keysound_warning(std::vector<stepmania_parse_diagnostic_t>& diagnostics,
                             const field_t& field, std::string message,
                             stepmania_parse_diagnostic_code_t code =
                                 stepmania_parse_diagnostic_code_t::malformed_tag);
auto read_keysound_list(const std::vector<field_t>& song_fields, stepmania_profile_t profile,
                        std::vector<stepmania_parse_diagnostic_t>& diagnostics)
    -> keysound_list_t;
void register_referenced_keysounds(keysound_context_t& context,
                                   const std::vector<std::vector<note_row_t>>& measures);
auto cell_sound(const keysound_context_t& context, const note_row_t& row, std::uint32_t lane,
                std::size_t measure, const field_t& field,
                std::vector<stepmania_parse_diagnostic_t>& diagnostics) -> note_cell_sound_t;

} // namespace wormedit::stepmania_detail
