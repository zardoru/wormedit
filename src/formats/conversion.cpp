#include <wormedit/core/bms_program_edit.h>
#include <wormedit/core/bms36.h>
#include <wormedit/core/catalogs.h>
#include "../core/text_util.h"
#include <wormedit/core/metadata_inheritance.h>
#include <wormedit/core/rational.h>
#include <wormedit/core/relative_path.h>
#include "conversion_target_diagnostics.h"
#include "song_folder_names.h"
#include <wormedit/formats/conversion.h>
#include <wormedit/formats/slice_spans.h>

#include <wormedit/core/quantize.h>
#include <wormedit/core/lane_profiles.h>
#include <wormedit/core/timing.h>
#include <wormedit/core/measure_editor.h>
#include "../core/chart_position_storage.h"
#include "../core/id_ceiling.h"
#include <wormedit/formats/bms.h>
#include <wormedit/formats/bms_writer.h>
#include <wormedit/formats/bmson.h>
#include <wormedit/formats/native_project.h>
#include <wormedit/formats/osu_mania.h>
#include <wormedit/formats/stepmania.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <set>
#include <tuple>
#include <ranges>
#include <span>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace wormedit {
namespace {

struct conversion_context_t {
    const conversion_request_t& request;
    const conversion_limits_t& limits;
    conversion_outcome_t& result;
    const conversion_execution_t& execution;
    [[nodiscard]] auto can_continue() -> bool;
    void advance() const {
        if (execution.progress) ++execution.progress->completed;
    }
};
auto byte_span(std::string_view bytes) -> std::span<const std::byte> {
    return {reinterpret_cast<const std::byte*>(bytes.data()), bytes.size()};
}

auto conversion_context_t::can_continue() -> bool {
    if (!execution.stop.stop_requested()) return true;
    if (result.ok())
        add_conversion_diagnostic(result, diagnostic_severity_t::error,
                       conversion_diagnostic_code_t::cancelled, conversion_stage_t::serialize,
                       request.target, request.chart, "Conversion cancelled.");
    return false;
}

auto selected_chart_ids(conversion_context_t& context, const song_document_t& song)
    -> std::vector<chart_id_t> {
    if (context.request.chart && !context.request.charts.empty()) {
        add_conversion_diagnostic(context.result, diagnostic_severity_t::error,
                       conversion_diagnostic_code_t::invalid_request, conversion_stage_t::request,
                       context.request.target, context.request.chart,
                       "Select either one chart or an ordered chart set");
        return {};
    }
    if (!context.request.charts.empty()) {
        std::unordered_set<std::uint64_t> seen;
        for (const auto id : context.request.charts) {
            const auto count = std::ranges::count(song.read_charts(), id, [](const auto* chart) { return chart->id; });
            if (!id || !seen.insert(id.value).second || count != 1) {
                add_conversion_diagnostic(context.result, diagnostic_severity_t::error,
                               conversion_diagnostic_code_t::invalid_request,
                               conversion_stage_t::request, context.request.target, id,
                               "Chart set contains a duplicate, missing, or ambiguous identity");
                return {};
            }
        }
        return context.request.charts;
    }
    if (context.request.chart) {
        const auto count =
            std::ranges::count(song.read_charts(), *context.request.chart, [](const auto* chart) { return chart->id; });
        if (count != 1) {
            add_conversion_diagnostic(context.result, diagnostic_severity_t::error,
                           conversion_diagnostic_code_t::chart_not_found,
                           conversion_stage_t::request, context.request.target,
                           context.request.chart,
                           count == 0 ? "Conversion chart was not found"
                                      : "Conversion chart identity is ambiguous");
            return {};
        }
        return {*context.request.chart};
    }
    std::vector<chart_id_t> ids;
    ids.reserve(song.read_charts().size());
    for (const auto* chart : song.read_charts())
        ids.push_back(chart->id);
    if (ids.empty())
        add_conversion_diagnostic(context.result, diagnostic_severity_t::error,
                       conversion_diagnostic_code_t::chart_not_found, conversion_stage_t::request,
                       context.request.target, std::nullopt,
                       "Conversion requires at least one chart");
    return ids;
}

auto slug(std::string_view source, std::string_view fallback, std::size_t capacity) -> std::string {
    std::string result;
    result.reserve(std::min(source.size(), capacity));
    bool separator{};
    for (const auto byte : source) {
        const auto value = static_cast<unsigned char>(byte);
        if (std::isalnum(value) != 0) {
            if (separator && !result.empty() && result.size() < capacity)
                result.push_back('-');
            separator = false;
            if (result.size() < capacity)
                result.push_back(static_cast<char>(text_util::ascii_lowercase(static_cast<char>(value))));
        } else {
            separator = true;
        }
        if (result.size() >= capacity)
            break;
    }
    while (!result.empty() && result.back() == '-')
        result.pop_back();
    if (result.empty())
        result.assign(fallback.substr(0, capacity));
    return result;
}

auto filename_for(const song_document_t& song, const chart_document_t* chart,
                  std::string_view extension, const conversion_limits_t& limits)
    -> std::optional<std::string> {
    const auto identity = chart ? chart->id.value : song.id.value;
    const auto suffix = std::string{"-"} + std::to_string(identity) + std::string(extension);
    if (suffix.size() >= limits.maximum_filename_bytes)
        return std::nullopt;
    const auto& label = chart ? chart->metadata.name : song.metadata.title;
    const auto fallback = chart ? "chart" : "project";
    return slug(label, fallback, limits.maximum_filename_bytes - suffix.size()) + suffix;
}

auto bms_extension(std::string_view profile) -> std::string_view {
    return bms_extension_for_profile(profile);
}

template <typename Diagnostic>
void append_target_diagnostics(conversion_outcome_t& result,
                               const std::vector<Diagnostic>& diagnostics,
                               format_family_t target, std::optional<chart_id_t> chart,
                               loss_policy_t loss_policy) {
    append_routed_diagnostics(result, diagnostics, serialize_route, target, chart, loss_policy);
}

auto selected_chart(const song_document_t& song, chart_id_t id) -> const chart_document_t* {
    const auto found = song.read_chart(id);
    return found == nullptr ? nullptr : &*found;
}

auto is_valid_staged_relative_path(const std::filesystem::path& staged_path) -> bool {
    return staged_path.generic_string().size() <= 4096 && !staged_path.filename().empty() &&
           is_safe_relative_path(staged_path);
}

using file_names_t = std::map<asset_id_t, std::filesystem::path>;

// Points the metadata of a BMS chart at the renamed audio, such as its preview.
void rename_metadata_audio(song_document_t& song, const file_names_t& paths, const file_names_t& names) {
    const auto rename = [&](std::filesystem::path& reference) {
        const auto file = std::ranges::find_if(names, [&](const auto& entry) {
            return paths.at(entry.first).lexically_normal() == reference.lexically_normal();
        });
        if (file != names.end()) reference = file->second;
    };
    for (auto& chart : song.charts) chart.metadata.overrides.transform_audio_paths(rename);
    for (auto& owner : song.prepared_bms_programs) {
        auto prepared = owner->prepared();
        if (!prepared.settings.overrides.transform_audio_paths(rename)) continue;
        auto renamed = bms_program_document_t::from(owner->difficulty(), std::move(prepared), owner->evaluation());
        if (renamed.value && renamed.ok()) owner = std::move(*renamed.value);
    }
}

// Gives files of the detached song the names they have in the export.
void rename_files(song_document_t& song, const file_names_t& names) {
    file_names_t paths;
    for (const auto& asset : song.audio_assets) paths.emplace(asset.id, asset.source_path);
    for (const auto& asset : song.visual_assets) paths.emplace(asset.id, asset.source_path);
    rename_metadata_audio(song, paths, names);
    const auto rename = [&](auto& asset) {
        if (const auto name = names.find(asset.id); name != names.end()) asset.source_path = name->second;
    };
    std::ranges::for_each(song.audio_assets, rename);
    std::ranges::for_each(song.visual_assets, rename);
    for (auto& resource : song.resources)
        if (const auto name = names.find(resource.asset); name != names.end()) resource.name = name->second.generic_string();
}

// The files that a chart plays, shows or lists.
void add_used_files(file_names_t& files, const song_document_t& song, const bms_program_document_t& program) {
    std::set<resource_id_t> used;
    const auto& chart = *program.read_chart();
    for (const auto& measure : chart.measures) {
        for (const auto& note : measure.notes) if (note.sound) used.insert(*note.sound);
        for (const auto& event : measure.bgm_events) if (event.sound) used.insert(*event.sound);
    }
    for (const auto& event : chart.bga_events) used.insert(event.resource);
    for (const auto& node : program.prepared().program.nodes()) {
        const auto* content = std::get_if<bms_chart_content_t>(&node.value);
        if (!content) continue;
        for (const auto& item : content->items)
            if (const auto* declared = std::get_if<bms_resource_declaration_t>(&item.value)) used.insert(declared->resource);
    }
    const auto named = metadata_audio_references_t::from(song, program.prepared().settings.overrides).value.assets;
    std::set<asset_id_t> assets{named.begin(), named.end()};
    for (const auto& resource : song.resources)
        if (used.contains(resource.id)) assets.insert(resource.asset);
    const auto add = [&](const auto& asset) { if (assets.contains(asset.id)) files.emplace(asset.id, asset.source_path); };
    std::ranges::for_each(song.audio_assets, add);
    std::ranges::for_each(song.visual_assets, add);
}

auto prepare_chart_only(conversion_context_t& context, song_document_t& prepared,
                        const std::vector<chart_id_t>& charts) -> bool {
    const auto folder = song_folder_names_t::from(prepared);
    file_names_t files;
    for (const auto id : charts) {
        const auto* program = prepared.find_bms_program(id);
        if (program && !folder.names.empty()) {
            add_used_files(files, prepared, *program);
            continue;
        }
        add_conversion_diagnostic(context.result, diagnostic_severity_t::error,
                       conversion_diagnostic_code_t::invalid_request, conversion_stage_t::request,
                       context.request.target, id,
                       "Exporting only the chart needs a song that was opened from its BMS folder. "
                       "This project does not know the file names there.");
        return false;
    }
    std::erase_if(files, [&](const auto& file) { return folder.names.contains(file.first); });
    auto names = folder.names_beside(files);
    for (const auto& [asset, name] : names) context.result.value.asset_copies.push_back({asset, name});
    names.insert(folder.names.begin(), folder.names.end());
    rename_files(prepared, names);
    return true;
}

auto prepare_staged_assets(conversion_context_t& context, song_document_t& prepared) -> bool {
    std::unordered_map<std::uint64_t, std::size_t> known_assets;
    known_assets.reserve(prepared.audio_assets.size() + prepared.visual_assets.size());
    for (const auto& asset : prepared.audio_assets) {
        ++known_assets[asset.id.value];
    }
    for (const auto& asset : prepared.visual_assets) {
        ++known_assets[asset.id.value];
    }
    file_names_t names;
    std::unordered_set<std::string> paths;
    for (const auto& staged : context.request.staged_assets) {
        const auto path = staged.relative_path.generic_string();
        if (!staged.asset || !is_valid_staged_relative_path(staged.relative_path) ||
            known_assets[staged.asset.value] != 1 ||
            !names.emplace(staged.asset, staged.relative_path).second ||
            !paths.insert(path).second) {
            add_conversion_diagnostic(context.result, diagnostic_severity_t::error,
                           conversion_diagnostic_code_t::invalid_request,
                           conversion_stage_t::request, context.request.target,
                           context.request.chart,
                           "Staged asset mapping has an invalid, duplicate, or unknown path");
            return false;
        }
    }
    rename_files(prepared, names);
    return true;
}

auto apply_quantization(conversion_context_t& context, song_document_t& prepared,
                        const std::vector<chart_id_t>& charts) -> bool {
    if (!context.request.quantization->objects.empty() && charts.size() != 1) {
        add_conversion_diagnostic(context.result, diagnostic_severity_t::error,
                       conversion_diagnostic_code_t::invalid_request, conversion_stage_t::transform,
                       context.request.target, std::nullopt,
                       "Object-scoped quantization requires one selected chart");
        return false;
    }
    for (const auto chart_id : charts) {
        const auto found = prepared.find_chart(chart_id);
        if (found == nullptr) {
            add_conversion_diagnostic(context.result, diagnostic_severity_t::error,
                           conversion_diagnostic_code_t::chart_not_found,
                           conversion_stage_t::transform, context.request.target, chart_id,
                           "Quantization chart was not found in the detached document");
            return false;
        }
        auto quantized = quantization_plan_t::from(*found, *context.request.quantization);
        for (const auto& diagnostic : quantized.diagnostics) {
            add_conversion_diagnostic(context.result, diagnostic.severity,
                           conversion_diagnostic_code_t::transform_failed,
                           conversion_stage_t::transform, context.request.target, chart_id,
                           diagnostic.message);
        }
        if (!quantized.value.chart) {
            return false;
        }
        const auto moved = quantized.value.resolution_moves.size() + quantized.value.quantized_moves.size();
        *found = std::move(*quantized.value.chart);
        add_conversion_diagnostic(context.result, diagnostic_severity_t::info,
                       conversion_diagnostic_code_t::target_diagnostic,
                       conversion_stage_t::transform, context.request.target, chart_id,
                       "Quantization prepared " + std::to_string(moved) + " exact movement(s)");
    }
    return true;
}

auto prepare_document(conversion_context_t& context, const song_document_t& song,
                      const std::vector<chart_id_t>& charts) -> std::optional<song_document_t> {
    auto prepared = song;
    if (context.request.target != format_family_t::bms && context.request.target != format_family_t::native_project) {
        for (const auto& owner : song.prepared_bms_programs) prepared.charts.push_back(*owner->read_chart());
        prepared.prepared_bms_programs.clear();
    }
    if (!context.request.charts.empty() && context.request.target == format_family_t::stepmania) {
        std::vector<chart_document_t> selected;
        selected.reserve(charts.size());
        for (const auto id : charts) {
            const auto found = prepared.find_chart(id);
            selected.push_back(*found);
        }
        prepared.charts = std::move(selected);
        prepared.chart_order = charts;
    }
    if (!context.request.staged_assets.empty() && !prepare_staged_assets(context, prepared)) {
        return std::nullopt;
    }
    if (context.request.bms_chart_only && !prepare_chart_only(context, prepared, charts)) return std::nullopt;
    if (!context.request.quantization)
        return prepared;
    if (!apply_quantization(context, prepared, charts)) {
        return std::nullopt;
    }
    return prepared;
}

// Span resources are local to the detached export document.
auto next_slice_resource(const song_document_t& song) -> std::uint64_t {
    std::uint64_t next{};
    for (const auto& resource : song.resources) next = std::max(next, resource.id.value);
    return next;
}

auto next_slice_asset(const song_document_t& song) -> std::uint64_t {
    std::uint64_t next{};
    for (const auto& asset : song.audio_assets) next = std::max(next, asset.id.value);
    for (const auto& asset : song.visual_assets) next = std::max(next, asset.id.value);
    for (const auto& asset : song.midi_assets) next = std::max(next, asset.id.value);
    return next;
}

using slice_identity_t = std::tuple<std::uint64_t, std::uint64_t, std::uint64_t>;
struct shared_slice_resource_t { resource_id_t resource; std::string filename; };
using shared_slices_t = std::map<slice_identity_t, shared_slice_resource_t>;

auto append_slice_resource(song_document_t& song, const slice_span_t& span) -> resource_id_t {
    const auto asset = asset_id_t{next_slice_asset(song) + 1};
    song.audio_assets.push_back({asset, span.filename,
        {slice_span_sample_rate, 2, span.end_frame - span.begin_frame, true}, {}, {}});
    resource_entry_t entry;
    entry.id = resource_id_t{next_slice_resource(song) + 1};
    entry.asset = asset;
    entry.name = span.filename;
    entry.roles = {resource_role_t::sample, resource_role_t::bgm};
    entry.sound_kind = sound_kind_t::keysound;
    const auto id = entry.id;
    song.resources.push_back(std::move(entry));
    return id;
}

auto append_slice_resources(song_document_t& song, slice_span_plan_outcome_t& plan,
    shared_slices_t& shared, slice_span_plan_outcome_t& render_plan) -> std::vector<resource_id_t> {
    std::vector<resource_id_t> resources;
    render_plan.value.sources = plan.value.sources;
    for (auto& span : plan.value.spans) {
        const slice_identity_t identity{span.asset.value, span.begin_frame, span.end_frame};
        auto found = shared.find(identity);
        if (found == shared.end()) {
            const auto resource = append_slice_resource(song, span);
            found = shared.emplace(identity, shared_slice_resource_t{resource, span.filename}).first;
            render_plan.value.spans.push_back(span);
        }
        span.filename = found->second.filename;
        resources.push_back(found->second.resource);
    }
    return resources;
}

using slice_bindings_t = std::unordered_map<std::uint64_t, std::optional<resource_id_t>>;
auto slice_bindings(const slice_span_plan_outcome_t& plan, const std::vector<resource_id_t>& resources,
                    slice_span_event_kind_t kind) -> slice_bindings_t {
    slice_bindings_t result;
    for (const auto& mapping : plan.value.mappings) {
        if (mapping.kind != kind) continue;
        result.emplace(mapping.event.value, mapping.span_index
            ? std::optional{resources.at(*mapping.span_index)} : std::nullopt);
    }
    return result;
}

template <typename Event>
void bind_slice_event(Event& event, const slice_bindings_t& bindings) {
    event.sound = bindings.at(event.id.value);
    event.sound_channel_event.reset();
}

void apply_slice_bindings(chart_document_t& chart, const slice_span_plan_outcome_t& plan,
                         const std::vector<resource_id_t>& resources) {
    const auto notes = slice_bindings(plan, resources, slice_span_event_kind_t::note);
    const auto bgm = slice_bindings(plan, resources, slice_span_event_kind_t::bgm_event);
    for (auto& measure : chart.measures) {
        for (auto& note : measure.notes) bind_slice_event(note, notes);
        for (auto& event : measure.bgm_events) bind_slice_event(event, bgm);
        // An EOF-silent autoplay mapping emits no sample; gameplay notes remain.
        std::erase_if(measure.bgm_events, [](const auto& event) { return !event.sound; });
    }
    chart.sound_channels.clear();
    for (auto& lane : chart.bgm_source_lanes) lane.stem_channel.reset();
}

auto referenced_slice_export_resources(const song_document_t& song,
    const std::vector<chart_id_t>& charts) -> std::unordered_set<std::uint64_t> {
    std::unordered_set<std::uint64_t> ids;
    for (const auto& resource : song.resources)
        if (std::ranges::find(resource.roles, resource_role_t::music) != resource.roles.end())
            ids.insert(resource.id.value);
    for (const auto id : charts) {
        const auto* chart = selected_chart(song, id);
        for (const auto& measure : chart->measures) {
            for (const auto& note : measure.notes) if (note.sound) ids.insert(note.sound->value);
            for (const auto& event : measure.bgm_events) if (event.sound) ids.insert(event.sound->value);
        }
        for (const auto& event : chart->bga_events) ids.insert(event.resource.value);
    }
    return ids;
}

template <typename Asset>
void retain_slice_export_assets(std::vector<Asset>& assets,
    const std::unordered_set<std::uint64_t>& retained, conversion_outcome_t& result,
    std::span<chart_document_t> charts = {}) {
    for (auto& asset : assets) {
        if (!retained.contains(asset.id.value)) continue;
        auto extension = asset.source_path.extension().string();
        if (extension.size() > 16 || std::ranges::any_of(extension, [](unsigned char c) {
                return c != '.' && !std::isalnum(c);
            })) extension.clear();
        const auto filename = "retained-" + std::to_string(asset.id.value) + extension;
        result.value.asset_copies.push_back({asset.id, filename});
        for (auto& chart : charts)
            chart.metadata.overrides.transform_audio_paths([&](std::filesystem::path& reference) {
                if (reference.lexically_normal() == asset.source_path.lexically_normal()) reference = filename;
            });
        asset.source_path = filename;
    }
}

void prepare_retained_slice_assets(song_document_t& song, const std::vector<chart_id_t>& charts,
    const shared_slices_t& shared, const std::unordered_set<std::uint64_t>& silent_resources,
    conversion_outcome_t& result) {
    const auto resources = referenced_slice_export_resources(song, charts);
    auto generated = silent_resources;
    for (const auto& [identity, item] : shared) {
        (void)identity;
        generated.insert(item.resource.value);
    }
    std::unordered_set<std::uint64_t> retained;
    for (const auto& resource : song.resources)
        if (resources.contains(resource.id.value) && !generated.contains(resource.id.value))
            retained.insert(resource.asset.value);
    retain_slice_export_assets(song.audio_assets, retained, result, song.charts);
    retain_slice_export_assets(song.visual_assets, retained, result);
    for (auto& resource : song.resources) {
        const auto copy = std::ranges::find(result.value.asset_copies, resource.asset, &conversion_asset_copy_t::asset);
        if (copy != result.value.asset_copies.end()) resource.name = copy->relative_path.generic_string();
    }
}

auto sliced_bgm_timestamp_error(const chart_document_t& chart) -> long double {
    const auto timing = timing_index_t::from(chart);
    const auto measures = measure_index_t::from(chart);
    if (!timing.value || !measures.has_value()) return 0;
    long double maximum{};
    for (const auto& measure : chart.measures) {
        for (const auto& event : measure.bgm_events) {
            if (!event.sound) continue;
            const auto time = timing.value->query_seconds(measures.value(), event.position);
            if (!time) continue;
            const auto milliseconds = to_long_double(time->value) * 1000;
            maximum = std::max(maximum, std::abs(std::round(milliseconds) - milliseconds));
        }
    }
    return maximum;
}

void report_slice_timestamp_loss(conversion_context_t& context, const chart_document_t& chart) {
    if (context.request.target != format_family_t::osu_mania ||
        context.request.target_profile == "lazer-v128")
        return;
    const auto error = sliced_bgm_timestamp_error(chart);
    if (error < 1e-9L) return;
    const auto severity = context.request.loss_policy == loss_policy_t::allow
                              ? diagnostic_severity_t::info
                              : diagnostic_severity_t::warning;
    add_conversion_diagnostic(
        context.result, severity, conversion_diagnostic_code_t::target_diagnostic,
        conversion_stage_t::transform, context.request.target, chart.id,
        "Stable-v14 autoplay sample timestamps round to integer milliseconds; maximum offset " +
            std::to_string(static_cast<double>(error)) + " ms (at most 0.5 ms)",
        "Events.Sample", true);
}

void prepare_osu_slice_layout(chart_document_t& chart) {
    // Scratch columns become sampled osu! columns in the same display order.
    // Their typed lane IDs and note bindings remain intact in the detached document.
    for (auto& segment : chart.lane_layouts) {
        for (auto& lane : segment.layout.lanes)
            if (lane.role == lane_role_t::scratch) lane.role = lane_role_t::playable;
        // Both sides of a double chart count their lanes from 0; osu! has one row of columns.
        std::uint32_t column{};
        for (const auto& lane : segment.layout.lanes_in_stage_order())
            segment.layout.find(lane.id)->display_order = column++;
    }
}

void prepare_bms_osu_layouts(song_document_t& song, const conversion_request_t& request,
                             const std::vector<chart_id_t>& charts) {
    if (request.target != format_family_t::osu_mania) return;
    for (const auto id : charts) {
        auto* chart = song.find_chart(id);
        if (chart && chart->source_family == format_family_t::bms)
            prepare_osu_slice_layout(*chart);
    }
}

auto add_bms_silent_binding(song_document_t& song, const std::vector<chart_id_t>& charts,
    conversion_outcome_t& result, std::unordered_set<std::uint64_t>& silent_resources) -> bool {
    std::optional<resource_id_t> silence;
    for (auto& chart : song.charts) {
        if (chart.source_family != format_family_t::bmson ||
            std::ranges::find(charts, chart.id) == charts.end()) continue;
        for (auto& measure : chart.measures) {
            for (auto& note : measure.notes) {
                if (note.sound) continue;
                if (!silence) {
                    if (std::max(next_slice_asset(song), next_slice_resource(song)) ==
                        std::numeric_limits<std::uint64_t>::max()) return false;
                    const auto filename = "conversion-silence.wav";
                    silence = append_slice_resource(song, {.begin_frame = 0, .end_frame = 1,
                        .filename = filename});
                    result.value.silent_files.emplace_back(filename);
                    silent_resources.insert(silence->value);
                }
                note.sound = silence;
            }
        }
    }
    return true;
}

auto prepare_bms_slice_resources(conversion_context_t& context, song_document_t& song,
                                 const std::vector<chart_id_t>& charts,
                                 std::unordered_set<std::uint64_t>& silent_resources) -> bool {
    if (context.request.target != format_family_t::bms)
        return true;
    if (!add_bms_silent_binding(song, charts, context.result, silent_resources)) {
        add_conversion_diagnostic(context.result, diagnostic_severity_t::error,
                       conversion_diagnostic_code_t::transform_failed,
                       conversion_stage_t::transform, context.request.target, {},
                       "Generated silence asset/resource ID capacity exceeded");
        return false;
    }
    const auto used = referenced_slice_export_resources(song, charts);
    std::erase_if(song.resources, [&](const auto& resource) { return !used.contains(resource.id.value); });
    // Each BMS file declares only the sounds its own chart plays, so the limit applies per chart.
    for (const auto id : charts) {
        const auto own = referenced_slice_export_resources(song, {id});
        const auto count = std::ranges::count_if(song.resources, [&](const auto& resource) {
            return own.contains(resource.id.value) && song.find_audio_asset(resource.asset) != nullptr;
        });
        constexpr std::size_t capacity = bms_max_slot;
        if (static_cast<std::size_t>(count) <= capacity) continue;
        add_conversion_diagnostic(context.result, diagnostic_severity_t::error,
                       conversion_diagnostic_code_t::transform_failed, conversion_stage_t::transform,
                       context.request.target, id,
                       "needs " + std::to_string(count) + " sounds, BMS holds " +
                           std::to_string(capacity));
        return false;
    }
    return true;
}

void map_bms_slice_lanes(lane_layout_t& source, const lane_layout_t& target) {
    std::map<std::pair<stage_group_t, lane_role_t>, std::size_t> next;
    for (auto& lane : source.lanes) {
        std::vector<const lane_definition_t*> matches;
        for (const auto& candidate : target.lanes)
            if (candidate.role == lane.role && candidate.stage == lane.stage) matches.push_back(&candidate);
        std::ranges::sort(matches, {}, [](const auto* value) { return value->display_order; });
        lane.bms_channels = matches.at(next[{lane.stage, lane.role}]++)->bms_channels;
    }
    source.profile_id = target.profile_id;
}

auto prepare_bms_slice_layout(conversion_context_t& context, chart_document_t& chart) -> bool {
    for (auto& segment : chart.lane_layouts) {
        const auto profiles = built_in_bms_lane_profiles();
        const auto found = std::ranges::find_if(profiles, [&](const auto& descriptor) {
            return (context.request.target_profile.empty() ||
                    bms_write_options_t::from_profile(context.request.target_profile).has_value() ||
                    descriptor.profile.layout.profile_id == context.request.target_profile) &&
                   is_bms_lane_layout_compatible(segment.layout, descriptor.profile.layout);
        });
        if (found == profiles.end()) {
            add_conversion_diagnostic(context.result, diagnostic_severity_t::error,
                           conversion_diagnostic_code_t::transform_failed,
                           conversion_stage_t::transform, context.request.target, chart.id,
                           "BMSON lane layout has no compatible BMS channel profile");
            return false;
        }
        map_bms_slice_lanes(segment.layout, found->profile.layout);
    }
    return true;
}

auto has_target_stem_slices(format_family_t target) -> bool {
    return target == format_family_t::osu_mania || target == format_family_t::bms ||
           target == format_family_t::stepmania;
}

auto prepare_slice_exports(conversion_context_t& context, song_document_t& prepared,
                           const std::vector<chart_id_t>& charts) -> bool {
    if (!has_target_stem_slices(context.request.target) && prepared.export_cuts.empty())
        return true;
    auto options = context.request.slice_options;
    shared_slices_t shared;
    for (const auto id : charts) {
        auto chart = prepared.find_chart(id);
        if (!chart || chart->source_family != format_family_t::bmson) continue;
        auto plan = slice_span_plan_payload_t::from(prepared, id, context.request.slice_sources, options);
        if (!plan.ok()) {
            for (const auto& diagnostic : plan.diagnostics)
                add_conversion_diagnostic(context.result, diagnostic_severity_t::error,
                               conversion_diagnostic_code_t::transform_failed,
                               conversion_stage_t::transform, context.request.target, id,
                               diagnostic.message);
            return false;
        }
        const auto available = std::numeric_limits<std::uint64_t>::max() -
            std::max(next_slice_asset(prepared), next_slice_resource(prepared));
        if (plan.value.spans.size() > available) {
            add_conversion_diagnostic(context.result, diagnostic_severity_t::error,
                           conversion_diagnostic_code_t::transform_failed,
                           conversion_stage_t::transform, context.request.target, id,
                           "Generated slice asset/resource ID capacity exceeded");
            return false;
        }
        slice_span_plan_outcome_t render_plan;
        const auto resources = append_slice_resources(prepared, plan, shared, render_plan);
        apply_slice_bindings(*chart, plan, resources);
        if (context.request.target == format_family_t::osu_mania ||
            context.request.target == format_family_t::stepmania)
            prepare_osu_slice_layout(*chart);
        else if (context.request.target == format_family_t::bms && !prepare_bms_slice_layout(context, *chart))
            return false;
        report_slice_timestamp_loss(context, *chart);
        for (const auto& span : plan.value.spans) options.occupied_filenames.push_back(span.filename);
        if (!render_plan.value.spans.empty())
            context.result.value.slice_plans.push_back(std::move(render_plan));
    }
    if (std::ranges::any_of(charts, [&](const auto id) {
            return selected_chart(prepared, id)->source_family == format_family_t::bmson;
        })) {
        std::unordered_set<std::uint64_t> silent_resources;
        if (!prepare_bms_slice_resources(context, prepared, charts, silent_resources))
            return false;
        prepare_retained_slice_assets(prepared, charts, shared, silent_resources, context.result);
    }
    return true;
}

auto has_bms_tree(const song_document_t& song, const std::vector<chart_id_t>& charts) -> bool {
    return std::ranges::any_of(charts, [&](const auto id) {
        const auto* chart = selected_chart(song, id);
        const auto* owner = song.find_bms_program(id);
        return (chart && chart->bms_control_tree.has_value()) || (owner &&
            (owner->prepared().source.original_bytes || owner->prepared().program.has_control_flow()));
    });
}

// Unset leaves the choice to the writer.
auto bms_output_encoding(const conversion_request_t& request, const song_document_t& song, chart_id_t chart)
    -> std::optional<text_encoding_t> {
    const auto* program = song.find_bms_program(chart);
    if (request.encoding || !request.bms_chart_only || !program) return request.encoding;
    const auto& source = program->prepared().source;
    const auto opened = source.user_override.value_or(source.detected);
    const bool has_encoding = opened != text_encoding_t::unknown && opened != text_encoding_t::ascii;
    return has_encoding ? opened : text_encoding_t::cp932;
}

auto make_bms_reimport_options(const conversion_request_t& request, const conversion_output_t& output,
                               std::optional<text_encoding_t> encoding) -> bms_parse_options_t {
    bms_parse_options_t options;
    options.file_extension = output.suggested_filename.substr(
        output.suggested_filename.find_last_of('.'));
    const auto player = bms_write_options_t::from_profile(request.target_profile);
    if (!request.target_profile.empty() && !player)
        options.lane_profile_id = request.target_profile;
    if (request.bms_profile.value_or(player ? player->profile : bms_export_profile_t::beatoraja) ==
        bms_export_profile_t::lr2_compatible)
        options.encoding_override = text_encoding_t::cp932;
    if (encoding && *encoding != text_encoding_t::ascii && *encoding != text_encoding_t::utf8)
        options.encoding_override = encoding;
    return options;
}

// The reimported song of an outcome; BMS reports it beside its encoding provenance.
template <class Diagnostics>
auto reimported_song(const attempt_t<song_document_t, Diagnostics>& parsed)
    -> const song_document_t* {
    return parsed.value ? &*parsed.value : nullptr;
}
auto reimported_song(const bms_parse_outcome_t& parsed) -> const song_document_t* {
    return parsed.value.song ? &*parsed.value.song : nullptr;
}

// One success test for every target: the bytes read back into a song without error
// diagnostics. Otherwise the reader's diagnostics are routed to the reimport stage.
template <class Outcome>
auto passes_reimport(conversion_context_t& context, const conversion_output_t& output,
                     const Outcome& parsed) -> bool {
    if (reimported_song(parsed) != nullptr && parsed.ok())
        return true;
    append_routed_diagnostics(context.result, parsed.diagnostics, reimport_route, output.target,
                              output.chart, loss_policy_t::warn);
    return false;
}

auto reimports_output(conversion_context_t& context, const conversion_output_t& output,
                      const stepmania_export_policy_outcome_t* stepmania_options,
                      const song_document_t& prepared) -> bool {
    switch (output.target) {
    case format_family_t::native_project:
        return passes_reimport(context, output, parse_native_project(output.bytes));
    case format_family_t::bms: {
        const auto* chart = output.chart ? prepared.read_chart(*output.chart) : nullptr;
        auto options = make_bms_reimport_options(context.request, output,
            bms_output_encoding(context.request, prepared, output.chart.value_or(chart_id_t{})));
        if (!options.lane_profile_id && chart && !chart->lane_layouts.empty())
            options.authored_lane_profile = lane_input_profile_t{chart->lane_layouts.front().layout, chart->input_profile};
        return passes_reimport(context, output,
                               parse_bms_bytes(byte_span(output.bytes), std::move(options)));
    }
    case format_family_t::stepmania: {
        if (!stepmania_options || !(*stepmania_options))
            return false;
        const auto& write = **stepmania_options;
        return passes_reimport(
            context, output,
            parse_stepmania_bytes(
                byte_span(output.bytes),
                {.profile = write.profile,
                 .source_timing_syntax = write.target_timing_syntax,
                 .source_implementation_profile = write.target_implementation_profile}));
    }
    case format_family_t::osu_mania:
        return passes_reimport(context, output, parse_osu_mania_bytes(byte_span(output.bytes)));
    case format_family_t::bmson:
        return passes_reimport(context, output, parse_bmson_bytes(byte_span(output.bytes)));
    case format_family_t::midi:
    case format_family_t::quaver:
        return false;
    }
    return false;
}

auto validate_reimport(conversion_context_t& context, const conversion_output_t& output,
                       const stepmania_export_policy_outcome_t* stepmania_options,
                       const song_document_t& prepared) -> bool {
    if (reimports_output(context, output, stepmania_options, prepared))
        return true;
    add_conversion_diagnostic(context.result, diagnostic_severity_t::error,
                   conversion_diagnostic_code_t::reimport_failed, conversion_stage_t::reimport,
                   output.target, output.chart,
                   "Serialized conversion output did not pass bounded reimport validation",
                   output.suggested_filename);
    return false;
}

auto validate_request_policies(conversion_context_t& context, const song_document_t& song,
                               bool allow_native_selection = false) -> bool {
    const auto reject = [&](conversion_diagnostic_code_t code, std::string message) {
        add_conversion_diagnostic(context.result, diagnostic_severity_t::error, code,
                       conversion_stage_t::request, context.request.target, context.request.chart,
                       std::move(message));
        return false;
    };
    if (context.limits.maximum_outputs == 0 || context.limits.maximum_total_output_bytes == 0 ||
        context.limits.maximum_filename_bytes < 16) {
        return reject(conversion_diagnostic_code_t::invalid_request,
                      "Conversion limits must permit outputs, bytes, and bounded filenames");
    }
    if (!context.request.bms_output_extension.empty() &&
        (context.request.target != format_family_t::bms ||
         !is_bms_extension(context.request.bms_output_extension))) {
        return reject(conversion_diagnostic_code_t::invalid_request,
                      "Output extension does not match the BMS format family");
    }
    if (context.request.target != format_family_t::stepmania && context.request.stepmania) {
        return reject(conversion_diagnostic_code_t::invalid_request,
                      "StepMania export policy was supplied for a different target");
    }
    if (context.request.target != format_family_t::bms &&
        (context.request.encoding || context.request.bms_profile || context.request.bms_chart_only)) {
        return reject(conversion_diagnostic_code_t::invalid_request,
                      "Output text encoding, BMS player profiles and chart-only output are BMS-family policies");
    }
    if (context.request.target == format_family_t::native_project && !allow_native_selection &&
        (context.request.chart || !context.request.charts.empty())) {
        return reject(conversion_diagnostic_code_t::invalid_request,
                      "Native project conversion preserves the whole project; chart selection "
                      "is not applicable");
    }
    if (!context.request.staged_assets.empty() && context.request.target != format_family_t::bms &&
        context.request.target != format_family_t::bmson &&
        context.request.target != format_family_t::osu_mania &&
        context.request.target != format_family_t::stepmania) {
        return reject(conversion_diagnostic_code_t::invalid_request,
                      "This target does not yet serialize staged resource paths");
    }
    if (context.request.staged_assets.size() >
        song.audio_assets.size() + song.visual_assets.size()) {
        return reject(conversion_diagnostic_code_t::invalid_request,
                      "Staged asset mapping exceeds the document asset count");
    }
    if (context.request.target == format_family_t::midi ||
        context.request.target == format_family_t::quaver) {
        return reject(conversion_diagnostic_code_t::unsupported_target,
                      "The selected conversion target has no paired writer yet");
    }
    return true;
}

auto validate_selected_target(conversion_context_t& context, const song_document_t& song,
                              const std::vector<chart_id_t>& charts) -> bool {
    if (charts.size() > context.limits.maximum_outputs &&
        context.request.target != format_family_t::stepmania &&
        context.request.target != format_family_t::native_project) {
        add_conversion_diagnostic(context.result, diagnostic_severity_t::error,
                       conversion_diagnostic_code_t::output_limit, conversion_stage_t::request,
                       context.request.target, context.request.chart,
                       "Conversion output count exceeds its configured limit");
        return false;
    }
    if (context.request.target == format_family_t::bms ||
        context.request.target == format_family_t::native_project ||
        !has_bms_tree(song, charts)) {
        return true;
    }
    if (context.request.branches != branch_projection_t::active_projection) {
        add_conversion_diagnostic(context.result, diagnostic_severity_t::error,
                       conversion_diagnostic_code_t::invalid_request, conversion_stage_t::request,
                       context.request.target, context.request.chart,
                       "The target cannot preserve a BMS branch tree; enable Flatten BMS branches "
                       "on this output group (active projection)");
        return false;
    }
    const auto severity = context.request.loss_policy == loss_policy_t::allow
                              ? diagnostic_severity_t::info
                              : diagnostic_severity_t::warning;
    add_conversion_diagnostic(context.result, severity, conversion_diagnostic_code_t::target_diagnostic,
                   conversion_stage_t::transform, context.request.target, context.request.chart,
                   "BMS control flow will be flattened to its active materialized projection",
                   "branches", true);
    return true;
}

void append_conversion_output(conversion_context_t& context, const song_document_t& prepared,
                              std::optional<chart_id_t> chart, std::string extension,
                              std::optional<std::string> bytes,
                              const chart_document_t* chart_document) {
    if (!context.can_continue() || !bytes) {
        return;
    }
    const auto filename = filename_for(prepared, chart_document, extension, context.limits);
    if (!filename) {
        add_conversion_diagnostic(context.result, diagnostic_severity_t::error,
                       conversion_diagnostic_code_t::output_limit, conversion_stage_t::serialize,
                       context.request.target, chart,
                       "Conversion filename cannot fit its configured byte limit");
        return;
    }
    context.result.value.outputs.push_back(
        {context.request.target, chart, *filename, std::move(*bytes), false});
    context.advance();
}

void write_native_output(conversion_context_t& context, const song_document_t& prepared) {
    if (!context.request.target_profile.empty() && context.request.target_profile != "1") {
        add_conversion_diagnostic(context.result, diagnostic_severity_t::error,
                       conversion_diagnostic_code_t::unknown_target_profile,
                       conversion_stage_t::request, context.request.target, std::nullopt,
                       "Unknown native-project target profile: " + context.request.target_profile);
    }
    if (!context.result.ok()) {
        return;
    }
    const auto written = write_native_project(prepared);
    append_target_diagnostics(context.result, written.diagnostics, context.request.target,
                              std::nullopt, context.request.loss_policy);
    append_conversion_output(context, prepared, std::nullopt, ".wormedit", written.value, nullptr);
}

void write_bms_outputs(conversion_context_t& context, const song_document_t& prepared,
                       const std::vector<chart_id_t>& charts) {
    const auto player = bms_write_options_t::from_profile(context.request.target_profile);
    if (player && context.request.bms_profile && player->profile != *context.request.bms_profile) {
        add_conversion_diagnostic(context.result, diagnostic_severity_t::error,
            conversion_diagnostic_code_t::invalid_request, conversion_stage_t::request,
            context.request.target, context.request.chart, "Conflicting BMS player profiles");
        return;
    }
    for (const auto chart_id : charts) {
        if (!context.can_continue()) return;
        auto options = player.value_or(bms_write_options_t{});
        options.profile = context.request.bms_profile.value_or(options.profile);
        options.chart = chart_id;
        options.preserve_unchanged_source = context.request.staged_assets.empty();
        options.branch_policy = context.request.branches == branch_projection_t::preserve_tree
                                    ? bms_branch_policy_t::preserve_tree
                                    : bms_branch_policy_t::flatten_active;
        options.output_encoding = bms_output_encoding(context.request, prepared, chart_id);
        options.keep_path_separators = context.request.bms_chart_only;
        if (!context.request.target_profile.empty() && !player &&
            selected_chart(prepared, chart_id)->source_family != format_family_t::bmson) {
            options.lane_profile_id = context.request.target_profile;
        }
        const auto written = write_bms(prepared, std::move(options));
        append_target_diagnostics(context.result, written.diagnostics, context.request.target,
                                  chart_id, context.request.loss_policy);
        const auto* chart = selected_chart(prepared, chart_id);
        const auto profile = (context.request.target_profile.empty() || player) && !chart->lane_layouts.empty()
                                 ? chart->lane_layouts.front().layout.profile_id
                                 : context.request.target_profile;
        const auto extension = context.request.bms_output_extension.empty()
                                   ? std::string(bms_extension(profile))
                                   : context.request.bms_output_extension;
        append_conversion_output(context, prepared, chart_id, extension, written.value, chart);
    }
}

auto resolve_stepmania_options(conversion_context_t& context)
    -> std::optional<stepmania_export_policy_outcome_t> {
    if (!context.request.target_profile.empty()) {
        add_conversion_diagnostic(context.result, diagnostic_severity_t::error,
                       conversion_diagnostic_code_t::unknown_target_profile,
                       conversion_stage_t::request, context.request.target, context.request.chart,
                       "StepMania target profiles use the typed export policy");
        return std::nullopt;
    }
    if (!context.request.stepmania) {
        add_conversion_diagnostic(context.result, diagnostic_severity_t::error,
                       conversion_diagnostic_code_t::invalid_request, conversion_stage_t::request,
                       context.request.target, context.request.chart,
                       "StepMania conversion requires explicit file, syntax, and implementation "
                       "choices");
        return std::nullopt;
    }
    auto resolved = stepmania_write_options_t::from(*context.request.stepmania);
    if (!resolved) {
        add_conversion_diagnostic(context.result, diagnostic_severity_t::error,
                       conversion_diagnostic_code_t::unknown_target_profile,
                       conversion_stage_t::request, context.request.target, context.request.chart,
                       resolved.error().message);
        return std::nullopt;
    }
    return resolved;
}

auto write_stepmania_output(conversion_context_t& context, const song_document_t& prepared)
    -> std::optional<stepmania_export_policy_outcome_t> {
    auto resolved = resolve_stepmania_options(context);
    if (!resolved.has_value()) {
        return std::nullopt;
    }
    auto options = resolved->value();
    options.chart = context.request.chart;
    options.allow_timing_approximation = true;
    const auto written = write_stepmania(prepared, std::move(options));
    append_target_diagnostics(context.result, written.diagnostics, context.request.target,
                              context.request.chart, context.request.loss_policy);
    const auto extension =
        context.request.stepmania->file_profile == stepmania_profile_t::sm ? ".sm" : ".ssc";
    append_conversion_output(
        context, prepared, context.request.chart, extension, written.value,
        context.request.chart ? selected_chart(prepared, *context.request.chart) : nullptr);
    return resolved;
}

auto osu_profile(conversion_context_t& context) -> std::optional<osu_mania_file_profile_t> {
    if (context.request.target_profile.empty()) {
        return std::nullopt;
    }
    if (context.request.target_profile == "stable-v14") {
        return osu_mania_file_profile_t::stable_v14;
    }
    if (context.request.target_profile == "lazer-v128") {
        return osu_mania_file_profile_t::lazer_v128;
    }
    add_conversion_diagnostic(context.result, diagnostic_severity_t::error,
                   conversion_diagnostic_code_t::unknown_target_profile,
                   conversion_stage_t::request, context.request.target, context.request.chart,
                   "Unknown osu!mania target profile: " + context.request.target_profile);
    return std::nullopt;
}

void write_osu_outputs(conversion_context_t& context, const song_document_t& prepared,
                       const std::vector<chart_id_t>& charts) {
    const auto profile = osu_profile(context);
    if (!context.request.target_profile.empty() && !profile.has_value()) {
        return;
    }
    for (const auto chart_id : charts) {
        if (!context.can_continue()) return;
        const auto written = write_osu_mania(prepared, {.profile = profile, .chart = chart_id,
            .max_rows_per_measure = std::numeric_limits<std::size_t>::max()});
        append_target_diagnostics(context.result, written.diagnostics, context.request.target,
                                  chart_id, context.request.loss_policy);
        append_conversion_output(context, prepared, chart_id, ".osu", written.value,
                                 selected_chart(prepared, chart_id));
    }
}

void write_bmson_outputs(conversion_context_t& context, const song_document_t& prepared,
                         const std::vector<chart_id_t>& charts) {
    if (!context.request.target_profile.empty() && context.request.target_profile != "1.0") {
        add_conversion_diagnostic(context.result, diagnostic_severity_t::error,
                       conversion_diagnostic_code_t::unknown_target_profile,
                       conversion_stage_t::request, context.request.target, context.request.chart,
                       "Unknown BMSON target profile: " + context.request.target_profile);
        return;
    }
    for (const auto chart_id : charts) {
        if (!context.can_continue()) return;
        const auto written = write_bmson(prepared, {.chart = chart_id});
        append_target_diagnostics(context.result, written.diagnostics, context.request.target,
                                  chart_id, context.request.loss_policy);
        append_conversion_output(context, prepared, chart_id, ".bmson", written.value,
                                 selected_chart(prepared, chart_id));
    }
}

auto serialize_conversion(conversion_context_t& context, const song_document_t& prepared,
                          const std::vector<chart_id_t>& charts)
    -> std::optional<stepmania_export_policy_outcome_t> {
    switch (context.request.target) {
    case format_family_t::native_project:
        write_native_output(context, prepared);
        break;
    case format_family_t::bms:
        write_bms_outputs(context, prepared, charts);
        break;
    case format_family_t::stepmania:
        return write_stepmania_output(context, prepared);
    case format_family_t::osu_mania:
        write_osu_outputs(context, prepared, charts);
        break;
    case format_family_t::bmson:
        write_bmson_outputs(context, prepared, charts);
        break;
    case format_family_t::midi:
    case format_family_t::quaver:
        break;
    }
    return std::nullopt;
}

auto validate_conversion_outputs(conversion_context_t& context,
                                 const stepmania_export_policy_outcome_t* stepmania_options,
                                 const song_document_t& prepared)
    -> bool {
    if (!context.result.ok()) {
        context.result.value.outputs.clear();
        return false;
    }
    if (context.request.loss_policy == loss_policy_t::reject &&
        std::ranges::any_of(context.result.diagnostics, &conversion_diagnostic_t::loss)) {
        add_conversion_diagnostic(context.result, diagnostic_severity_t::error,
                       conversion_diagnostic_code_t::loss_rejected, conversion_stage_t::serialize,
                       context.request.target, context.request.chart,
                       "Conversion produced a loss diagnostic under the reject policy");
        context.result.value.outputs.clear();
        return false;
    }
    if (context.result.value.outputs.empty()) {
        add_conversion_diagnostic(context.result, diagnostic_severity_t::error,
                       conversion_diagnostic_code_t::target_diagnostic,
                       conversion_stage_t::serialize, context.request.target, context.request.chart,
                       "Target writer produced no conversion output");
        return false;
    }
    std::size_t total_bytes{};
    for (const auto& output : context.result.value.outputs) {
        if (output.bytes.size() > context.limits.maximum_total_output_bytes - total_bytes) {
            add_conversion_diagnostic(context.result, diagnostic_severity_t::error,
                           conversion_diagnostic_code_t::output_limit,
                           conversion_stage_t::serialize, context.request.target, output.chart,
                           "Conversion output set exceeds its configured byte limit");
            context.result.value.outputs.clear();
            return false;
        }
        total_bytes += output.bytes.size();
    }
    for (auto& output : context.result.value.outputs) {
        if (!context.can_continue() || !validate_reimport(context, output, stepmania_options, prepared)) {
            context.result.value.outputs.clear();
            return false;
        }
        output.reimport_validated = true;
        context.advance();
    }
    return true;
}

} // namespace

auto conversion_result_t::from(conversion_outcome_t&& outcome) -> conversion_result_t {
    return {.outputs = std::move(outcome.value.outputs), .slice_plans = std::move(outcome.value.slice_plans),
        .cut_audio_plans = std::move(outcome.value.cut_audio_plans),
        .asset_copies = std::move(outcome.value.asset_copies), .silent_files = std::move(outcome.value.silent_files),
        .diagnostics = std::move(outcome.diagnostics)};
}

auto conversion_result_t::has_errors() const -> bool {
    return diagnostic_queries::has_errors(diagnostics);
}

conversion_result_t::operator bool() const noexcept {
    return !outputs.empty() && !has_errors();
}

auto is_conversion_needs_slice_spans(const song_document_t& song, const conversion_request_t& request) -> bool {
    if (!has_target_stem_slices(request.target) && song.export_cuts.empty()) return false;
    return std::ranges::any_of(song.charts, [&](const auto& chart) {
        const bool selected = request.chart ? chart.id == *request.chart :
            request.charts.empty() || std::ranges::find(request.charts, chart.id) != request.charts.end();
        return selected && chart.source_family == format_family_t::bmson;
    });
}

namespace {
auto quantize_cut_chart(conversion_context_t& context, chart_document_t& chart) -> bool {
    // 192 rows per 4/4 measure is the traditional StepMania compatibility grid.
    // Reuse quantization's collision and hold validation on the detached export.
    auto quantized = quantization_plan_t::from(chart, {.divisions = 192, .allow_resolution_promotion = true});
    for (const auto& diagnostic : quantized.diagnostics)
        add_conversion_diagnostic(context.result, diagnostic.severity, conversion_diagnostic_code_t::transform_failed,
            conversion_stage_t::transform, context.request.target, chart.id, diagnostic.message);
    if (!quantized.value.chart) return false;
    if (!quantized.value.quantized_moves.empty())
        add_conversion_diagnostic(context.result, diagnostic_severity_t::warning, conversion_diagnostic_code_t::target_diagnostic,
            conversion_stage_t::transform, context.request.target, chart.id,
            "Export-cut positions were rounded to the StepMania grid (192 rows per measure)", {}, true);
    chart = std::move(*quantized.value.chart);
    return true;
}
auto standardize_cut_chart(conversion_context_t& context, song_document_t& song, chart_document_t& chart) -> bool {
    std::set<measure_id_t> existing;
    for (const auto& measure : chart.measures) existing.insert(measure.id);
    const auto diagnostics = rebar_standard_measures(chart,
        {.maximum_measures = 65'536, .maximum_rows_per_measure = std::numeric_limits<std::uint64_t>::max()});
    for (const auto& diagnostic : diagnostics)
        add_conversion_diagnostic(context.result, diagnostic.severity, conversion_diagnostic_code_t::transform_failed,
            conversion_stage_t::transform, context.request.target, chart.id, diagnostic.message);
    if (diagnostic_queries::has_errors(diagnostics)) return false;
    auto identities = id_ceiling_t<measure_id_t>::from(song);
    std::map<measure_id_t, measure_id_t> replacements;
    for (auto& measure : chart.measures) {
        if (existing.contains(measure.id)) continue;
        const auto allocated = identities.next();
        if (!allocated) return false;
        identities.reserve(*allocated);
        replacements.emplace(measure.id, *allocated);
        measure.id = *allocated;
    }
    for_each_chart_position(chart, [&](local_position_t& position, measure_chart_end_policy_t) {
        const auto replacement = replacements.find(position.measure);
        if (replacement != replacements.end()) position.measure = replacement->second;
    });
    return quantize_cut_chart(context, chart);
}
auto standardize_cut_bars(conversion_context_t& context, song_document_t& song,
                          const std::vector<chart_id_t>& charts) -> bool {
    if (context.request.target != format_family_t::stepmania) return true;
    for (const auto id : charts) {
        auto* chart = song.find_chart(id);
        if (!chart || !standardize_cut_chart(context, song, *chart)) return false;
    }
    return true;
}
auto prepare_export_cuts(conversion_context_t& context, song_document_t& prepared,
                         const std::vector<chart_id_t>& charts) -> bool {
    if (prepared.export_cuts.empty()) return true;
    auto transformed = export_cut_transform_t::from(prepared, charts, context.request.export_cut_sources, context.request.audio);
    for (const auto& diagnostic : transformed.diagnostics) {
        add_conversion_diagnostic(context.result, diagnostic.severity,
            diagnostic.code == diagnostic_code_t::dropped_feature
                ? conversion_diagnostic_code_t::target_diagnostic : conversion_diagnostic_code_t::transform_failed,
            conversion_stage_t::transform, context.request.target, diagnostic.location.chart,
            diagnostic.message);
        context.result.diagnostics.back().object = diagnostic.location.object;
    }
    if (!transformed.ok() || !transformed.value) return false;
    context.result.value.cut_audio_plans = std::move(transformed.value->audio_plans);
    prepared = std::move(transformed.value->document);
    return standardize_cut_bars(context, prepared, charts);
}
}

namespace {
struct prepared_conversion_t { song_document_t document; std::vector<chart_id_t> charts; };
// osu! finds skin-named samples only beside the chart, under their exact names.
auto prepare_osu_skin_samples(conversion_context_t& context, song_document_t& prepared) -> bool {
    if (context.request.target != format_family_t::osu_mania) return true;
    std::unordered_set<std::string> filenames;
    for (const auto& found : build_osu_skin_sample_assets(prepared)) {
        if (std::ranges::contains(context.result.value.asset_copies, found.asset, &conversion_asset_copy_t::asset))
            continue;
        const auto filename = found.export_filename();
        if (found.missing) {
            add_conversion_diagnostic(context.result, diagnostic_severity_t::warning,
                           conversion_diagnostic_code_t::target_diagnostic, conversion_stage_t::transform,
                           context.request.target, std::nullopt,
                           "Missing osu! hitsound sample was not exported: " + filename, {}, true);
            continue;
        }
        if (!filenames.insert(filename).second) {
            add_conversion_diagnostic(context.result, diagnostic_severity_t::error,
                           conversion_diagnostic_code_t::transform_failed, conversion_stage_t::transform,
                           context.request.target, std::nullopt,
                           "Two sounds would both export as the osu! hitsound sample " + filename);
            return false;
        }
        context.result.value.asset_copies.push_back({found.asset, filename});
        prepared.find_audio_asset(found.asset)->source_path = filename;
        for (auto& resource : prepared.resources)
            if (resource.asset == found.asset) resource.name = filename;
    }
    return true;
}

auto prepare_conversion(conversion_context_t& context, const song_document_t& song,
                        bool diagnostics_only = false) -> std::optional<prepared_conversion_t> {
    if (!context.can_continue() || !validate_request_policies(context, song, diagnostics_only)) {
        return {};
    }
    const auto charts = selected_chart_ids(context, song);
    if (!context.result.ok() || !validate_selected_target(context, song, charts)) {
        return {};
    }
    if (context.execution.progress) {
        context.execution.progress->phase.store(job_phase_t::preparing);
        context.execution.progress->completed.store(0);
        const auto count = context.request.target == format_family_t::native_project ||
                                   context.request.target == format_family_t::stepmania ? 1 : charts.size();
        context.execution.progress->total.store(count * 2);
    }
    auto prepared = prepare_document(context, song, charts);
    if (!prepared || !context.result.ok()) {
        context.result.value.outputs.clear();
        return {};
    }
    prepare_bms_osu_layouts(*prepared, context.request, charts);
    if (!prepare_slice_exports(context, *prepared, charts) || !prepare_export_cuts(context, *prepared, charts) ||
        !prepare_osu_skin_samples(context, *prepared)) {
        context.result.value = {};
        return {};
    }
    if (!context.can_continue()) {
        context.result.value = {};
        return {};
    }
    return prepared_conversion_t{std::move(*prepared), charts};
}
}

auto diagnose_conversion_preparation(const song_document_t& song, const conversion_request_t& request,
    conversion_execution_t execution) -> std::vector<conversion_diagnostic_t> {
    conversion_outcome_t result;
    const conversion_limits_t limits;
    conversion_context_t context{request, limits, result, execution};
    (void)prepare_conversion(context, song, true);
    return std::move(result.diagnostics);
}

auto conversion_result_t::from(const song_document_t& song, const conversion_request_t& request,
                      conversion_limits_t limits, conversion_execution_t execution) -> conversion_outcome_t {
    conversion_outcome_t result{};
    conversion_context_t context{request, limits, result, execution};
    auto prepared = prepare_conversion(context, song);
    if (!prepared) return result;
    auto stepmania_options = serialize_conversion(context, prepared->document, prepared->charts);
    if (!validate_conversion_outputs(context, stepmania_options ? &*stepmania_options : nullptr, prepared->document)) {
        result.value = {};
        return result;
    }
    return result;
}

auto convert_document(const song_document_t& song, const conversion_request_t& request,
    conversion_limits_t limits, conversion_execution_t execution) -> conversion_result_t {
    return conversion_result_t::from(conversion_result_t::from(song, request, limits, execution));
}

} // namespace wormedit
