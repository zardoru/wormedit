#include "../core/text_util.h"
#include "stepmania_text.h"
#include "stepmania_writer_notes.h"
#include "stepmania_writer_timing.h"
#include <wormedit/core/bms_program_edit.h>
#include <wormedit/core/lane_profiles.h>
#include <wormedit/core/metadata_inheritance.h>
#include <wormedit/core/relative_path.h>
#include <wormedit/core/sv_recipe.h>
#include <wormedit/formats/stepmania.h>

#include <algorithm>
#include <array>
#include <iterator>
#include <numeric>
#include <set>
#include <string_view>
#include <utility>

namespace wormedit::stepmania_detail {

namespace {

auto fallback_step_type_for_count(std::size_t count) -> std::optional<std::string> {
    const auto step_type = default_stepmania_step_type(count);
    if (step_type.empty()) return std::nullopt;
    return std::string(step_type);
}

auto is_valid_tag_key(std::string_view key) -> bool {
    if (key.empty() || key.size() > 64 ||
        !((key.front() >= 'A' && key.front() <= 'Z') || (key.front() >= 'a' && key.front() <= 'z')))
        return false;
    return std::ranges::all_of(key, [](char character) {
        return (character >= 'A' && character <= 'Z') || (character >= 'a' && character <= 'z') ||
               (character >= '0' && character <= '9') || character == '_';
    });
}

auto is_valid_tag_value(std::string_view value) -> bool {
    return value.find(';') == std::string_view::npos && value.find('\0') == std::string_view::npos;
}

auto emit_field(std::string& output, std::string_view key, std::string_view value,
                std::vector<stepmania_write_diagnostic_t>& diagnostics,
                std::size_t max_output_bytes) -> void {
    if (!is_valid_tag_key(key) || !is_valid_tag_value(value)) {
        diagnostics.push_back(
            {diagnostic_severity_t::error, stepmania_write_diagnostic_code_t::invalid_metadata,
             "StepMania field contains an unsafe tag key or value delimiter", std::string(key)});
        return;
    }
    constexpr std::size_t terminator_size{3};
    if (output.size() > max_output_bytes || key.size() > max_output_bytes - output.size() ||
        value.size() > max_output_bytes - output.size() - key.size() ||
        terminator_size > max_output_bytes - output.size() - key.size() - value.size()) {
        diagnostics.push_back(
            {diagnostic_severity_t::error, stepmania_write_diagnostic_code_t::output_limit,
             "StepMania output exceeds the configured byte limit", std::string(key)});
        return;
    }
    output.push_back('#');
    output.append(key);
    output.push_back(':');
    output.append(value);
    output.append(";\n");
}

auto family_group(const std::vector<format_metadata_t>& groups) -> const format_metadata_t* {
    const auto found =
        std::ranges::find(groups, format_family_t::stepmania, &format_metadata_t::family);
    return found == groups.end() ? nullptr : &*found;
}

auto group_value(const format_metadata_t* group, std::string_view key) -> std::string {
    if (!group)
        return {};
    std::string result;
    for (const auto& [name, value] : group->ordered_fields)
        if (text_util::ascii_upper(std::string(name)) == key)
            result = value;
    return std::string(trim(result));
}

auto has_group_field(const format_metadata_t* group, std::string_view key) -> bool {
    return group && std::ranges::any_of(group->ordered_fields, [&](const auto& field) {
               return text_util::ascii_upper(std::string(field.first)) == key;
           });
}

auto append_unknown_fields(std::string& output, const format_metadata_t* group,
                           const std::set<std::string>& modeled, bool preserve,
                           std::vector<stepmania_write_diagnostic_t>& diagnostics,
                           std::size_t max_output_bytes) -> void {
    if (!preserve || !group)
        return;
    std::vector<std::size_t> order(group->ordered_fields.size());
    std::iota(order.begin(), order.end(), 0);
    std::stable_sort(order.begin(), order.end(), [&](auto left, auto right) {
        const auto source_order = [&](auto index) {
            return index < group->ordered_field_source_orders.size()
                       ? group->ordered_field_source_orders[index]
                       : index;
        };
        return source_order(left) < source_order(right);
    });
    for (const auto index : order) {
        const auto& [key, value] = group->ordered_fields[index];
        if (modeled.contains(text_util::ascii_upper(std::string(key))))
            continue;
        emit_field(output, key, value, diagnostics, max_output_bytes);
    }
}

class stepmania_writer_t {
    const song_document_t& song_;
    stepmania_write_options_t options_;
    stepmania_write_outcome_t result_{};
    std::string output_;
    std::vector<const chart_document_t*> charts_;
    std::vector<chart_document_t> baked_charts_;
    std::vector<std::vector<stepmania_timing_field_t>> timing_by_chart_;
    std::set<std::string> global_timing_keys_;
    const format_metadata_t* song_group_{};
    keysound_table_t keysounds_;

    void report(stepmania_write_diagnostic_code_t code, std::string message,
                std::string field, diagnostic_severity_t severity = diagnostic_severity_t::error) {
        result_.diagnostics.push_back({severity, code, std::move(message), std::move(field)});
    }
    auto resolve_options() -> bool {
        if (options_.target_implementation_profile !=
        stepmania_implementation_profile_t::unspecified) {
        const auto resolved = stepmania_write_options_t::from(
            {.file_profile = options_.profile,
             .timing_syntax = options_.target_timing_syntax ==
                                      stepmania_timing_syntax_t::unspecified
                                  ? stepmania_timing_syntax_t::native_warps
                                  : options_.target_timing_syntax,
             .implementation_profile = options_.target_implementation_profile});
        if (!resolved) {
            report(stepmania_write_diagnostic_code_t::unsupported_feature,
                   resolved.error().message,
                   resolved.error().code ==
                           failure_code_t::unsupported
                       ? "profile"
                       : "WARPS");
            return false;
        }
        options_.target_timing_syntax = resolved->target_timing_syntax;
        options_.warp_encoding = resolved->warp_encoding;
    }
        return true;
    }
  public:
    stepmania_writer_t(const song_document_t& source_song,
                       stepmania_write_options_t write_options)
        : song_(source_song), options_(std::move(write_options)) {}

  private:

    auto select_and_bake_charts() -> bool {
    for (const auto* chart : song_.read_charts()) {
        if (options_.chart && chart->id != *options_.chart) continue;
        const auto* owner = song_.find_bms_program(chart->id);
        if (owner && owner->prepared().program.has_control_flow()) {
            report(stepmania_write_diagnostic_code_t::unsupported_feature,
                "Select an explicit active-projection conversion for conditional BMS.", "branches");
            return false;
        }
        charts_.push_back(chart);
    }
    if (charts_.empty()) {
        report(stepmania_write_diagnostic_code_t::missing_chart,
               "No chart matches the requested StepMania output", "NOTES");
        return false;
    }
    if (charts_.size() > options_.max_charts) {
        report(stepmania_write_diagnostic_code_t::output_limit,
               "StepMania output exceeds the configured chart limit", "NOTES");
        return false;
    }
    if (options_.max_output_bytes == 0 || options_.max_rows_per_measure == 0) {
        report(stepmania_write_diagnostic_code_t::output_limit,
               "StepMania writer limits must be positive", "NOTES");
        return false;
    }
    baked_charts_.reserve(charts_.size());
    for (const auto* chart : charts_) {
        auto baked = bake_sv_for_export(*chart);
        if (!baked.value || !baked.diagnostics.empty()) {
            report(stepmania_write_diagnostic_code_t::unrepresentable_position,
                   "SV recipe export bake failed: " + baked.diagnostics.front().message,
                   "SCROLLS/SPEEDS");
            return false;
        }
        baked_charts_.push_back(std::move(*baked.value));
    }
    charts_.clear();
    charts_.reserve(baked_charts_.size());
    for (const auto& chart : baked_charts_) {
        charts_.push_back(&chart);
    }
        return true;
    }
    void emit(std::string_view key, std::string_view value) {
        emit_field(output_, key, value, result_.diagnostics, options_.max_output_bytes);
    }
    auto music_path() -> std::optional<std::string> {
        const resource_entry_t* music{};
        for (const auto& resource : song_.resources) {
            if (std::ranges::find(resource.roles, resource_role_t::music) == resource.roles.end())
                continue;
            if (music) {
                report(stepmania_write_diagnostic_code_t::unsupported_feature,
                       "StepMania MUSIC can represent only one music resource", "MUSIC");
                return std::nullopt;
            }
            music = &resource;
        }
        if (!music) return std::nullopt;
        const auto asset = song_.find_audio_asset(music->asset);
        if (asset == nullptr || asset->source_path.empty()) {
            report(stepmania_write_diagnostic_code_t::invalid_metadata,
                   "Music resource has no audio asset path", "MUSIC");
            return std::nullopt;
        }
        const auto& path = asset->source_path;
        if (path.empty() || path.is_absolute() || path.has_root_name() ||
            path.filename().empty() || path.lexically_normal() != path ||
            std::ranges::any_of(path, [](const auto& part) { return part == ".."; })) {
            report(stepmania_write_diagnostic_code_t::invalid_metadata,
                   "Music resource has an unsafe audio asset path", "MUSIC");
            return std::nullopt;
        }
        const auto authored = std::ranges::find_if(
            music->target_identities, [](const auto& identity) {
                return identity.family == format_family_t::stepmania &&
                       identity.namespace_name == "audio-path";
            });
        auto normalized_authored_path = authored == music->target_identities.end()
                                            ? std::string{}
                                            : authored->identifier;
        std::ranges::replace(normalized_authored_path, '\\', '/');
        if (authored != music->target_identities.end() &&
            music->name == authored->identifier &&
            path.generic_string() == normalized_authored_path)
            return authored->identifier;
        return path.generic_string();
    }
    auto referenced_sounds() const -> std::vector<resource_id_t> {
        std::vector<resource_id_t> ordered;
        std::set<resource_id_t> seen;
        const auto note = [&](const std::optional<resource_id_t>& sound) {
            if (sound && seen.insert(*sound).second) ordered.push_back(*sound);
        };
        for (const auto* chart : charts_)
            for (const auto& measure : chart->measures) {
                for (const auto& item : measure.notes) note(item.sound);
                for (const auto& item : measure.bgm_events) note(item.sound);
            }
        return ordered;
    }
    // The name a resource has in #KEYSOUNDS, or nothing when its file cannot be
    // written as a relative path that survives the comma-separated list.
    auto keysound_name(const resource_entry_t& resource) const -> std::optional<std::string> {
        const auto asset = song_.find_audio_asset(resource.asset);
        if (asset == nullptr) return std::nullopt;
        const auto authored = std::ranges::find_if(
            resource.target_identities, [](const auto& identity) {
                return identity.family == format_family_t::stepmania &&
                       identity.namespace_name == "audio-path";
            });
        auto name = asset->source_path.generic_string();
        if (authored != resource.target_identities.end() && resource.name == authored->identifier) {
            auto normalized = authored->identifier;
            std::ranges::replace(normalized, '\\', '/');
            if (normalized == name) name = authored->identifier;
        }
        if (name.empty() || name.find_first_of(",;\r\n") != std::string::npos ||
            asset->source_path.lexically_normal() != asset->source_path ||
            !safe_relative_path_from_text(name))
            return std::nullopt;
        return name;
    }
    auto original_keysound_names() const -> std::vector<std::string> {
        std::optional<std::string> value;
        if (song_group_)
            for (const auto& [key, text] : song_group_->ordered_fields)
                if (text_util::ascii_upper(std::string(key)) == "KEYSOUNDS") value = text;
        if (!value || trim(*value).empty()) return {};
        std::string_view text = *value;
        if (text.starts_with("\\#")) text.remove_prefix(1);
        std::vector<std::string> names;
        for (const auto name : split(text, ',')) names.emplace_back(name);
        return names;
    }
    void bind_keysound(const resource_entry_t& resource) {
        const auto name = keysound_name(resource);
        if (!name) {
            report(stepmania_write_diagnostic_code_t::unsupported_feature,
                   "Sound " + resource.name + " cannot be written as a StepMania keysound path",
                   "KEYSOUNDS", diagnostic_severity_t::warning);
            return;
        }
        auto found = std::ranges::find(keysounds_.names, *name);
        if (found == keysounds_.names.end()) {
            keysounds_.names.push_back(*name);
            keysounds_.bound.push_back(false);
            found = std::prev(keysounds_.names.end());
        }
        const auto index = static_cast<std::size_t>(std::distance(keysounds_.names.begin(), found));
        keysounds_.bound[index] = true;
        keysounds_.indices.emplace(resource.id, index);
    }
    void build_keysound_table() {
        keysounds_.names = original_keysound_names();
        keysounds_.bound.assign(keysounds_.names.size(), false);
        for (const auto id : referenced_sounds()) {
            const auto found = std::ranges::find(song_.resources, id, &resource_entry_t::id);
            if (found != song_.resources.end()) bind_keysound(*found);
        }
    }
    void emit_keysounds() {
        build_keysound_table();
        if (keysounds_.names.empty()) return;
        std::string value;
        for (std::size_t index = 0; index < keysounds_.names.size(); ++index)
            value += (index == 0 ? "" : ",") + keysounds_.names[index];
        if (options_.profile == stepmania_profile_t::ssc && keysounds_.names.front().starts_with('#'))
            value.insert(0, "\\");
        emit("KEYSOUNDS", value);
    }
    auto shared_metadata_override(inherited_metadata_field_t field, std::string_view inherited)
        -> std::optional<std::string> {
        const auto first = charts_.front()->metadata.overrides.resolve(field, inherited);
        bool authored{};
        for (const auto* chart : charts_) {
            authored = authored || chart->metadata.overrides.value(field).has_value();
            if (chart->metadata.overrides.resolve(field, inherited) != first) {
                report(stepmania_write_diagnostic_code_t::conflicting_song_metadata,
                    "Selected charts have different effective song metadata; export them separately.", "metadata.overrides");
                return {};
            }
        }
        return authored ? std::optional<std::string>{first} : std::nullopt;
    }
    auto resolved_music_path() -> std::optional<std::string> {
        const auto all_override = std::ranges::all_of(charts_, [](const auto* chart) {
            return chart->metadata.overrides.value(inherited_metadata_field_t::music).has_value();
        });
        const auto inherited = all_override ? std::optional<std::string>{} : music_path();
        const auto baseline = inherited.value_or(std::string{group_value(song_group_, "MUSIC")});
        const auto overridden = shared_metadata_override(inherited_metadata_field_t::music, baseline);
        return overridden ? overridden : inherited;
    }
    auto validate_inherited_metadata() -> bool {
        for (const auto* chart : charts_) {
            const auto diagnostics = validate_metadata_overrides(chart->metadata.overrides, format_family_t::stepmania);
            if (!diagnostics.empty()) {
                report(stepmania_write_diagnostic_code_t::invalid_metadata, diagnostics.front().message, "metadata.overrides");
                return false;
            }
        }
        return true;
    }
    auto chart_background(const chart_document_t& chart) -> std::optional<std::string> {
        if (chart.bga_events.empty()) return std::nullopt;
        const auto& event = chart.bga_events.front();
        if (chart.bga_events.size() != 1 || chart.measures.empty() ||
            event.position != local_position_t{chart.measures.front().id, 0} ||
            event.kind != visual_event_kind_t::background) {
            report(stepmania_write_diagnostic_code_t::unsupported_feature,
                "StepMania static backgrounds require one image at the first row; animated BGA export is unsupported.",
                "BACKGROUND");
            return std::nullopt;
        }
        const auto resource = std::ranges::find(song_.resources, event.resource, &resource_entry_t::id);
        const auto asset = resource == song_.resources.end() ? song_.visual_assets.end()
            : std::ranges::find(song_.visual_assets, resource->asset, &visual_asset_t::id);
        if (asset == song_.visual_assets.end() || asset->kind != asset_kind_t::image) {
            report(stepmania_write_diagnostic_code_t::invalid_metadata,
                "Background event has no image asset.", "BACKGROUND");
            return std::nullopt;
        }
        const auto name = asset->source_path.generic_string();
        if (!safe_relative_path_from_text(name) || asset->source_path.lexically_normal() != asset->source_path ||
            name.find_first_of(";\r\n") != std::string::npos) {
            report(stepmania_write_diagnostic_code_t::invalid_metadata,
                "Background image needs a safe relative asset path.", "BACKGROUND");
            return std::nullopt;
        }
        return name;
    }
    void emit_background(std::set<std::string>& modeled_song) {
        const auto background = chart_background(*charts_.front());
        for (const auto* chart : charts_) {
            if (chart_background(*chart) != background) {
                report(stepmania_write_diagnostic_code_t::conflicting_song_metadata,
                    "Selected charts have different backgrounds; export them separately.", "BACKGROUND");
                return;
            }
        }
        // Older native projects may still own BACKGROUND solely as a retained field.
        if (background)
            modeled_song.insert("BACKGROUND");
        if (background) emit("BACKGROUND", *background);
    }
    void emit_song_metadata() {
    if (options_.profile == stepmania_profile_t::ssc)
        emit("VERSION", "0.83");
    const auto title = shared_metadata_override(inherited_metadata_field_t::title, song_.metadata.title);
    const auto artist = shared_metadata_override(inherited_metadata_field_t::artist, song_.metadata.artist);
    if (title || !song_.metadata.title.empty()) emit("TITLE", title.value_or(song_.metadata.title));
    if (artist || !song_.metadata.artist.empty()) emit("ARTIST", artist.value_or(song_.metadata.artist));
    song_group_ = family_group(song_.metadata.format_groups);
    const auto modeled_music = resolved_music_path();
    if (modeled_music) emit("MUSIC", *modeled_music);
    emit_keysounds();
    std::set<std::string> modeled_song{
        "TITLE",     "ARTIST",     "OFFSET",     "BPMS",     "STOPS",       "DELAYS",
        "WARPS",     "SCROLLS",    "SPEEDS",     "NOTEDATA", "STEPSTYPE",   "DESCRIPTION",
        "CHARTNAME", "CHARTSTYLE", "DIFFICULTY", "METER",    "RADARVALUES", "NOTES",
        "KEYSOUNDS"};
    for (const auto field : {inherited_metadata_field_t::subtitle, inherited_metadata_field_t::genre}) {
        const auto& descriptor = inherited_metadata_fields[static_cast<std::size_t>(field)];
        const auto value = shared_metadata_override(field, group_value(song_group_, descriptor.stepmania_key));
        if (value) {
            emit(descriptor.stepmania_key, *value);
            modeled_song.insert(std::string{descriptor.stepmania_key});
        }
    }
    const auto source_music = group_value(song_group_, "MUSIC");
    if (modeled_music || safe_relative_path_from_text(source_music)) modeled_song.insert("MUSIC");
    if (options_.profile == stepmania_profile_t::sm) {
        modeled_song.insert("CREDIT");
        const auto& author = charts_.front()->metadata.author;
        if (std::ranges::any_of(
                charts_, [&](const auto* chart) { return chart->metadata.author != author; })) {
            report(stepmania_write_diagnostic_code_t::conflicting_song_metadata,
                   "SM stores CREDIT at song scope; selected charts have different authors",
                   "CREDIT");
        } else if (!author.empty()) {
            emit("CREDIT", author);
        }
    } else {
        modeled_song.insert("VERSION");
    }
    emit_background(modeled_song);
    emit_preview(modeled_song);
    append_unknown_fields(output_, song_group_, modeled_song, options_.preserve_unknown_fields,
                          result_.diagnostics, options_.max_output_bytes);
    }
    auto shared_preview() -> std::optional<song_preview_t> {
        const auto& first = song_.effective_preview(*charts_.front());
        if (std::ranges::any_of(charts_, [&](const auto* chart) { return song_.effective_preview(*chart) != first; }))
            report(stepmania_write_diagnostic_code_t::conflicting_song_metadata,
                "Selected charts have different previews; export them separately.", std::string{stepmania_sample_start_field});
        return first;
    }
    // The typed preview owns SAMPLESTART/SAMPLELENGTH. Retained fields that still
    // encode it pass through in place with their spelling.
    void emit_preview(std::set<std::string>& modeled_song) {
        const auto preview = shared_preview();
        const auto has_start = has_group_field(song_group_, stepmania_sample_start_field);
        const auto retained_length = has_group_field(song_group_, stepmania_sample_length_field)
            ? std::optional{group_value(song_group_, stepmania_sample_length_field)} : std::nullopt;
        if (!has_start && !preview) return;
        if (has_start && song_preview_t::from_stepmania_sample(group_value(song_group_, stepmania_sample_start_field),
                             retained_length) == preview) return;
        modeled_song.insert(std::string{stepmania_sample_start_field});
        modeled_song.insert(std::string{stepmania_sample_length_field});
        if (!preview) return;
        emit(stepmania_sample_start_field, preview->stepmania_sample_start_text());
        if (const auto length = preview->stepmania_sample_length_text()) emit(stepmania_sample_length_field, *length);
    }
    void prepare_timing() {
        timing_by_chart_.reserve(charts_.size());
        for (const auto* chart : charts_)
            timing_by_chart_.push_back(make_timing_fields(*chart, options_, result_.diagnostics));
        if (options_.profile == stepmania_profile_t::sm) emit_shared_sm_timing();
        else emit_shared_ssc_timing();
    }
    void emit_shared_sm_timing() {
        for (std::size_t index = 1; index < timing_by_chart_.size(); ++index) {
            if (timing_by_chart_.front() != timing_by_chart_[index])
                report(stepmania_write_diagnostic_code_t::conflicting_song_timing,
                       "SM stores timing at song scope; selected charts have different timing maps",
                       "BPMS/STOPS/DELAYS/WARPS/SCROLLS/SPEEDS");
        }
        for (const auto& [key, value] : timing_by_chart_.front())
            emit(key, value);
    }
    void emit_shared_ssc_timing() {
        constexpr std::array<std::string_view, 7> timing_keys{
            "OFFSET", "BPMS", "STOPS", "DELAYS", "WARPS", "SCROLLS", "SPEEDS"};
        for (const auto key : timing_keys) {
            if (!has_group_field(song_group_, key))
                continue;
            bool chart_override{};
            for (const auto* chart : charts_)
                chart_override = chart_override ||
                                 has_group_field(family_group(chart->metadata.format_groups), key);
            if (chart_override)
                continue;
            const auto first = std::ranges::find(timing_by_chart_.front(), key,
                                                 &stepmania_timing_field_t::key);
            if (first == timing_by_chart_.front().end())
                continue;
            const bool shared = std::ranges::all_of(timing_by_chart_, [&](const auto& timing) {
                const auto found =
                    std::ranges::find(timing, key, &stepmania_timing_field_t::key);
                return found != timing.end() && found->value == first->value;
            });
            if (shared) {
                global_timing_keys_.insert(std::string(key));
                emit(first->key, first->value);
            }
        }
    }
    auto chart_step_type(const chart_document_t& chart, const format_metadata_t* group)
        -> std::optional<std::string> {
        auto step_type = group_value(group, "STEPSTYPE");
        if (step_type.empty() && !chart.lane_layouts.empty()) {
            constexpr std::string_view prefix{"stepmania:"};
            const auto& profile_id = chart.lane_layouts.front().layout.profile_id;
            if (profile_id.starts_with(prefix))
                step_type = profile_id.substr(prefix.size());
        }
        if (step_type.empty() && !chart.lane_layouts.empty()) {
            const auto fallback =
                fallback_step_type_for_count(chart.lane_layouts.front().layout.lanes.size());
            if (!fallback) {
                report(stepmania_write_diagnostic_code_t::invalid_note_layout,
                       "No truthful StepMania step type is known for this lane count", "STEPSTYPE");
                return std::nullopt;
            }
            step_type = *fallback;
        }
        step_type = step_type.empty() ? "dance-single" : canonical_step_type(step_type);
        const auto declared_columns = note_column_count(step_type);
        if (!declared_columns || chart.lane_layouts.empty() ||
            chart.lane_layouts.front().layout.lanes.size() != *declared_columns) {
            report(stepmania_write_diagnostic_code_t::invalid_note_layout,
                   "Step type and lane layout do not have the same known column count",
                   "STEPSTYPE");
            return std::nullopt;
        }
        return step_type;
    }
    void emit_ssc_chart(const chart_document_t& chart, const format_metadata_t* group,
                        std::size_t chart_index, const std::string& step_type,
                        const std::string& description, const std::string& difficulty,
                        const std::string& meter, const std::string& radar,
                        const std::string& note_text) {
        const std::set<std::string> modeled_chart{
            "NOTEDATA", "STEPSTYPE",   "DESCRIPTION", "CHARTNAME", "CHARTSTYLE", "DIFFICULTY",
            "METER",    "RADARVALUES", "CREDIT",      "NOTES",     "OFFSET",     "BPMS",
            "STOPS",    "DELAYS",      "WARPS",       "SCROLLS",   "SPEEDS"};
        emit("NOTEDATA", "");
        emit("STEPSTYPE", step_type);
        if (!description.empty()) emit("DESCRIPTION", description);
        emit("DIFFICULTY", difficulty);
        emit("METER", meter);
        emit("RADARVALUES", radar);
        const auto chart_name = !chart.metadata.name.empty() ? chart.metadata.name
                                                             : group_value(group, "CHARTNAME");
        const auto chart_style = group_value(group, "CHARTSTYLE");
        if (!chart_name.empty()) emit("CHARTNAME", chart_name);
        if (!chart_style.empty()) emit("CHARTSTYLE", chart_style);
        if (!chart.metadata.author.empty()) emit("CREDIT", chart.metadata.author);
        append_unknown_fields(output_, group, modeled_chart, options_.preserve_unknown_fields,
                              result_.diagnostics, options_.max_output_bytes);
        for (const auto& [key, value] : timing_by_chart_[chart_index])
            if (!global_timing_keys_.contains(key)) emit(key, value);
        emit("NOTES", note_text);
    }
    void emit_sm_chart(const std::string& step_type, const std::string& description,
                       const std::string& difficulty, const std::string& meter,
                       const std::string& radar, const std::string& note_text) {
        const auto note_header = step_type + ":\n" + description + ":\n" + difficulty + ":\n" +
                                 meter + ":\n" + radar + ":\n";
        emit("NOTES", note_header + note_text);
    }
    auto emit_chart(const chart_document_t& chart, std::size_t chart_index) -> bool {
        const auto* group = family_group(chart.metadata.format_groups);
        const auto resolved_step_type = chart_step_type(chart, group);
        if (!resolved_step_type) return false;
        const auto& step_type = *resolved_step_type;
        const auto retained_description = group_value(group, "DESCRIPTION");
        const auto description =
            options_.profile == stepmania_profile_t::sm
                ? (!chart.metadata.name.empty() ? chart.metadata.name : retained_description)
                : retained_description;
        const auto difficulty =
            group_value(group, "DIFFICULTY").empty() ? "Edit" : group_value(group, "DIFFICULTY");
        const auto meter =
            chart.metadata.rating
                ? rational_decimal(*chart.metadata.rating).value_or("1")
                : (group_value(group, "METER").empty() ? "1" : group_value(group, "METER"));
        const auto radar = group_value(group, "RADARVALUES").empty()
                               ? "0,0,0,0,0"
                               : group_value(group, "RADARVALUES");
        const auto note_text = note_map_text(
            chart, result_.diagnostics, options_.max_rows_per_measure, options_.max_output_bytes,
            keysounds_);
        if (!note_text)
            return false;
        if (options_.profile == stepmania_profile_t::ssc) {
            emit_ssc_chart(chart, group, chart_index, step_type, description, difficulty, meter,
                           radar, *note_text);
        } else {
            emit_sm_chart(step_type, description, difficulty, meter, radar, *note_text);
        }
        if (!chart.semantic_layers.empty() || !chart.bookmarks.empty() || !chart.sections.empty())
            report(stepmania_write_diagnostic_code_t::unsupported_feature,
                   "Semantic layers, bookmarks, or sections are editor metadata and are not "
                   "emitted to StepMania",
                   "editor metadata", diagnostic_severity_t::warning);
        return true;
    }
  public:
    auto run() -> stepmania_write_outcome_t {
        if (!resolve_options() || !select_and_bake_charts() || !validate_inherited_metadata()) return std::move(result_);
        emit_song_metadata();
        prepare_timing();
        for (std::size_t index = 0; index < charts_.size(); ++index)
            emit_chart(*charts_[index], index);
        if (result_.ok()) result_.value = std::move(output_);
        return std::move(result_);
    }
};

} // namespace

} // namespace wormedit::stepmania_detail

namespace wormedit {

auto stepmania_write_options_t::from(stepmania_export_policy_t policy)
    -> stepmania_export_policy_outcome_t {
    if (auto validation = policy.validate(); !validation)
        return std::unexpected(std::move(validation.error()));

    stepmania_write_options_t options;
    options.profile = policy.file_profile;
    options.target_timing_syntax = policy.timing_syntax;
    options.target_implementation_profile = policy.implementation_profile;
    switch (policy.timing_syntax) {
    case stepmania_timing_syntax_t::native_warps:
        options.warp_encoding = warp_encoding_t::native;
        break;
    case stepmania_timing_syntax_t::legacy_negative_bpm:
        options.warp_encoding = warp_encoding_t::negative_bpm;
        break;
    case stepmania_timing_syntax_t::legacy_negative_stop:
        options.warp_encoding = warp_encoding_t::negative_stop;
        break;
    case stepmania_timing_syntax_t::unspecified:
        break;
    }
    return options;
}

auto write_stepmania(const song_document_t& song, stepmania_write_options_t options)
    -> stepmania_write_outcome_t {
    if (!song.export_cuts.empty())
        return {.diagnostics = {{.severity = diagnostic_severity_t::error,
            .code = stepmania_write_diagnostic_code_t::unsupported_feature,
            .message = "Export cuts require convert_document so chart transformation and generated audio are planned together.", .location = "export_cuts"}}};
    return stepmania_detail::stepmania_writer_t{song, std::move(options)}.run();
}

} // namespace wormedit
