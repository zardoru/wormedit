#include "stepmania_keysounds.h"

#include "stepmania_note_rows.h"
#include "stepmania_resources.h"
#include "stepmania_source.h"
#include "stepmania_text.h"
#include <wormedit/core/relative_path.h>

#include <set>
#include <string_view>
#include <utility>

namespace wormedit::stepmania_detail {

void append_keysound_warning(std::vector<stepmania_parse_diagnostic_t>& diagnostics,
                             const field_t& field, std::string message,
                             stepmania_parse_diagnostic_code_t code) {
    diagnostics.push_back({diagnostic_severity_t::warning, code,
                           std::move(message), {field.order, field.offset}});
}

auto read_keysound_list(const std::vector<field_t>& song_fields, stepmania_profile_t profile,
                        std::vector<stepmania_parse_diagnostic_t>& diagnostics)
    -> keysound_list_t {
    keysound_list_t list;
    const auto* field = last_field(song_fields, "KEYSOUNDS");
    if (!field || trim(field->value).empty())
        return list;
    list.order = field->order;
    std::string_view value = field->value;
    if (profile == stepmania_profile_t::ssc && value.starts_with("\\#"))
        value.remove_prefix(1);
    for (const auto entry : split(value, ',')) {
        const auto position = list.names.size();
        list.names.emplace_back(entry);
        list.paths.push_back(relative_path_from_chart_text(entry));
        if (entry.empty())
            append_keysound_warning(diagnostics, *field,
                "Empty #KEYSOUNDS entry " + std::to_string(position) + " is kept as a placeholder");
        else if (!list.paths.back())
            append_keysound_warning(diagnostics, *field,
                "#KEYSOUNDS entry " + std::to_string(position) +
                " is not a safe relative path and binds no sound");
    }
    return list;
}

namespace {

auto has_cell_sound_slot(char symbol) -> bool {
    return symbol != '0' && symbol != '3';
}

auto parse_keysound_index(const keysound_list_t& list, const std::string& digits)
    -> std::optional<std::size_t> {
    std::uint64_t index{};
    if (!parse_unsigned(digits, index) || index >= list.names.size())
        return std::nullopt;
    return static_cast<std::size_t>(index);
}

void register_keysound(keysound_context_t& context, std::size_t index) {
    const auto& path = context.list.paths[index];
    if (!path || context.resolved.contains(index))
        return;
    const auto key = path->generic_string();
    auto found = context.by_path.find(key);
    if (found == context.by_path.end())
        found = context.by_path.emplace(key, add_audio_resource(
            context.song, context.ids, context.options, context.list.names[index], *path,
            resource_role_t::sample, "KEYSOUNDS", context.list.order)).first;
    context.resolved.emplace(index, found->second);
}

} // namespace

// Registers the referenced files in list order so resource order follows #KEYSOUNDS.
void register_referenced_keysounds(keysound_context_t& context,
                                   const std::vector<std::vector<note_row_t>>& measures) {
    std::set<std::size_t> referenced;
    for (const auto& rows : measures)
        for (const auto& row : rows)
            for (std::size_t lane = 0; lane < row.suffixes.size(); ++lane)
                if (has_cell_sound_slot(row.symbols[lane]))
                    if (const auto index = parse_keysound_index(context.list, row.suffixes[lane]))
                        referenced.insert(*index);
    for (const auto index : referenced)
        register_keysound(context, index);
}

// Resolves a cell's `[n]` suffix. An index outside #KEYSOUNDS keeps the note
// without a sound and warns once, naming the measure and row.
auto cell_sound(const keysound_context_t& context, const note_row_t& row, std::uint32_t lane,
                std::size_t measure, const field_t& field,
                std::vector<stepmania_parse_diagnostic_t>& diagnostics) -> note_cell_sound_t {
    if (row.suffixes.empty() || row.suffixes[lane].empty() || !has_cell_sound_slot(row.symbols[lane]))
        return {};
    note_cell_sound_t result{.suffix = "[" + row.suffixes[lane] + "]"};
    const auto index = parse_keysound_index(context.list, row.suffixes[lane]);
    if (!index) {
        append_keysound_warning(diagnostics, field,
            "Keysound index " + row.suffixes[lane] + " in measure " +
            std::to_string(measure + 1) + " row " + std::to_string(row.line) +
            " is outside #KEYSOUNDS; the note keeps no sound",
            stepmania_parse_diagnostic_code_t::keysound_index_out_of_range);
        return result;
    }
    if (const auto found = context.resolved.find(*index); found != context.resolved.end())
        result.resource = found->second;
    return result;
}

} // namespace wormedit::stepmania_detail
