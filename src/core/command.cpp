#include <wormedit/core/command.h>
#include "id_ceiling.h"
#include <wormedit/core/bms_program_edit.h>
#include <wormedit/core/timing_links.h>
#include <wormedit/core/sv_recipe.h>
#include <wormedit/core/timing.h>

#include <wormedit/core/virtual_canvas.h>
#include <wormedit/core/sound_slice.h>

#include <algorithm>
#include <limits>
#include <memory>
#include <ranges>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace wormedit {
auto document_command_transaction_t::next_recipe_id(std::size_t count) const -> std::optional<recipe_id_t> {
    auto ceiling = id_ceiling_t<recipe_id_t>::from(history_);
    if (has_copy())
        ceiling.reserve(recipe_id_t{id_ceiling_t<recipe_id_t>::from(current_document()).maximum});
    return ceiling.next(count);
}

auto document_command_transaction_t::stage(chart_id_t id, std::string_view unknown_chart_message,
    chart_edit_mutation_t mutation,
    const std::function<attempt_t<document_edit_effect_t>(chart_document_t&,
        const song_document_t&, std::vector<object_id_t>&)>& edit)
    -> attempt_t<document_edit_effect_t> {
    if (!has_bms_program(id) || mutation.storage == chart_edit_storage_support_t::legacy_only)
        return stage(id, unknown_chart_message, [&](chart_document_t& chart, song_document_t& document) {
            return edit(chart, document, mutation.objects);
        });
    return stage([&](song_document_t&) { return stage_prepared_mutation(id, mutation, edit); });
}

auto document_command_transaction_t::stage_prepared_mutation(chart_id_t id,
    chart_edit_mutation_t& mutation,
    const std::function<attempt_t<document_edit_effect_t>(chart_document_t&,
        const song_document_t&, std::vector<object_id_t>&)>& edit)
    -> attempt_t<document_edit_effect_t> {
    if (mutation.storage == chart_edit_storage_support_t::objects) {
        if (mutation.objects.empty()) return {.value = document_edit_effect_t{}};
        const auto objects = mutation.objects;
        return stage_bms_native_objects(id, objects, bms_existing_edit_kind_t::update,
            [&](chart_document_t& chart) {
                return edit(chart, current_document(), mutation.objects);
            });
    }
    if (mutation.storage != chart_edit_storage_support_t::layer_settings_and_objects)
        return {.diagnostics = {error(diagnostic_code_t::unsupported_feature,
            "Prepared chart edit has an unsupported mutation scope.")}};
    const auto target = bms_target(id);
    if (!target) return {.diagnostics = {error(diagnostic_code_t::invalid_id, target.error().message)}};
    // Keep the exact owner's catalog alive across immutable replacements by nested stages.
    const auto* owner = current_document().find_bms_program(id);
    const auto projection = owner->read_projection(owner->evaluation(),
        target->authoring ? std::optional{target->chart} : std::nullopt);
    if (!projection->value) return {.diagnostics = {error(diagnostic_code_t::invalid_id,
        "Prepared chart edit has no source catalog.")}};
    const auto apply = [&](chart_document_t& chart) {
        return edit(chart, projection->value->song(), mutation.objects);
    };
    auto settings = stage_bms_layer_settings(id, apply);
    if (!settings.value || !settings.ok() || mutation.objects.empty()) return settings;
    const auto objects = mutation.objects;
    auto content = stage_bms_native_objects(id, objects, bms_existing_edit_kind_t::update,
        [&](chart_document_t& chart) {
            std::vector<object_id_t> replayed_objects;
            return edit(chart, projection->value->song(), replayed_objects);
        });
    if (content.value) content.value->changed = content.value->changed || settings.value->changed;
    return content;
}

auto document_stamp_t::from(const document_history_t& history) noexcept -> document_stamp_t {
    return {.project = history.document.id, .revision = history.document.revision,
        .bms_target = history.bms_edit_target};
}

auto document_stamp_t::from(std::uint64_t revision) noexcept -> document_stamp_t {
    return {.project = {}, .revision = revision};
}

auto document_stamp_t::from(const song_document_t& document) noexcept -> document_stamp_t {
    return {.project = document.id, .revision = document.revision};
}

auto document_stamp_t::is_revision_current(std::uint64_t current_revision) const noexcept -> bool {
    return revision == current_revision;
}

auto document_stamp_t::is_current(const song_document_t& document,
    document_identity_policy_t policy) const noexcept -> bool {
    return is_revision_current(document.revision) &&
           (policy == document_identity_policy_t::revision_only || project == document.id);
}

auto chart_stamp_t::from(const song_document_t& document, chart_id_t chart) noexcept -> chart_stamp_t {
    chart_stamp_t result{.document = document_stamp_t::from(document), .chart = chart};
    if (const auto* owner = document.find_bms_program(chart)) {
        const auto root = owner->prepared().program.target_chart(owner->prepared().program.root());
        if (root) result.document.bms_target = {.difficulty = chart, .chart = *root};
    }
    return result;
}

auto chart_stamp_t::from(const document_history_t& history, chart_id_t chart) noexcept -> chart_stamp_t {
    auto result = from(history.document, chart);
    if (history.bms_edit_target) result.document.bms_target = history.bms_edit_target;
    return result;
}

auto chart_stamp_t::is_identity_current(const song_document_t& current,
                                          chart_id_t selected) const noexcept -> bool {
    return document.project == current.id && chart == selected;
}

auto chart_stamp_t::is_current(chart_id_t current_chart,
                                std::uint64_t current_revision) const noexcept -> bool {
    return chart == current_chart && document.is_revision_current(current_revision);
}

auto chart_stamp_t::is_current(const song_document_t& current, chart_id_t selected,
    document_identity_policy_t policy) const noexcept -> bool {
    return document.is_current(current, policy) && chart == selected;
}

auto stale_action_message(std::string_view label) -> std::string {
    constexpr std::string_view suffix =
        " ignored because the project, chart or document revision changed.";
    std::string message;
    message.reserve(label.size() + suffix.size());
    message.append(label);
    message.append(suffix);
    return message;
}

void reject(document_command_result_t& result, diagnostic_code_t code, std::string message,
            std::optional<object_id_t> object) {
    result.diagnostics.push_back(error(code, std::move(message), object));
}

namespace {

void trim_undo_history(document_history_t& history) {
    if (history.undo.size() <= history.maximum_undo_entries) {
        return;
    }
    const auto excess = history.undo.size() - history.maximum_undo_entries;
    const auto retired_sequence = history.undo[excess - 1].sequence;
    history.undo.erase(history.undo.begin(),
                       history.undo.begin() + static_cast<std::ptrdiff_t>(excess));
    std::erase_if(history.selections.undo, [retired_sequence](const auto& record) {
        return record.sequence <= retired_sequence;
    });
}

// A program's projections take far more memory than the program, and older steps can
// rebuild theirs. The newest step on each side keeps its own, both to return to it at
// once and because the caller of the edit may still hold a view of it.
void release_older_projections(document_history_t& history) {
    using owner_t = std::shared_ptr<const bms_program_document_t>;
    std::unordered_set<const bms_program_document_t*> kept;
    const auto keep = [&](const song_document_t& document) {
        for (const auto& owner : document.prepared_bms_programs) kept.insert(owner.get());
    };
    keep(history.document);
    for (const auto* records : {&history.undo, &history.redo})
        if (!records->empty()) keep(records->back().snapshot);
    // Steps that shared an owner go on sharing its replacement.
    std::unordered_map<const bms_program_document_t*, owner_t> released;
    for (auto* records : {&history.undo, &history.redo})
        for (auto& record : *records)
            for (auto& owner : record.snapshot.prepared_bms_programs) {
                if (!owner || kept.contains(owner.get())) continue;
                auto [entry, is_new] = released.try_emplace(owner.get());
                if (is_new) entry->second = owner->without_projections();
                if (!entry->second) continue;
                owner = entry->second;
                record.snapshot.chart_read_slot = {}; // It holds the owners it was built from.
            }
}

auto mark_retained_sources_changed(song_document_t& document) -> diagnostic_list_t {
    for (auto& group : document.metadata.format_groups) {
        group.encoding.unchanged_since_import = false;
    }
    for (auto& chart : document.charts) {
        for (auto& group : chart.metadata.format_groups) {
            group.encoding.unchanged_since_import = false;
        }
    }
    for (auto& owner : document.prepared_bms_programs) {
        if (!owner->prepared().source.unchanged_since_import) continue;
        auto prepared = owner->prepared();
        prepared.source.unchanged_since_import = false;
        auto replacement = bms_program_document_t::from(owner->difficulty(), std::move(prepared), owner->evaluation());
        if (!replacement.value || !replacement.ok()) return {error(diagnostic_code_t::invalid_binding,
            "Scoped source flags cannot be updated on an invalid owner.")};
        owner = std::move(*replacement.value);
    }
    return {};
}

auto is_quantized_stem_audio_valid(const song_document_t& song, const chart_document_t& before,
                                const chart_document_t& chart,
                                diagnostic_list_t& diagnostics) -> bool {
    for (std::size_t i = 0; i < chart.sound_channels.size(); ++i) {
        const auto& channel = chart.sound_channels[i];
        const auto& previous = before.sound_channels[i];
        const auto unchanged = std::ranges::equal(channel.events, previous.events, [](const auto& a, const auto& b) {
            return a.position == b.position && a.end == b.end;
        });
        if (unchanged) continue;
        const auto asset = song.find_audio_asset(channel.source_clip.source);
        if (asset == nullptr || asset->stream.sample_rate == 0) continue;
        if (!derive_sound_channel_slices(chart, channel, asset->stream.sample_rate,
                                         asset->stream.frame_count)) {
            diagnostics.push_back(error(diagnostic_code_t::invalid_resolution,
                "quantizing these points would leave the stem with unusable slices"));
            return false;
        }
    }
    return true;
}

} // namespace

auto document_command_transaction_t::preview(const song_document_t& document,
    const std::function<document_command_result_t(document_history_t&)>& edit) -> document_command_result_t {
    auto history = document_history_t::from(document, 0);
    return edit(history);
}

auto document_command_transaction_t::preview(const document_history_t& source,
    const std::function<document_command_result_t(document_history_t&)>& edit) -> document_command_result_t {
    return preview(source.document, [&](document_history_t& snapshot) {
        snapshot.bms_edit_target = source.bms_edit_target;
        return edit(snapshot);
    });
}

static auto has_large_authored_note_catalog(const song_document_t& document) -> bool {
    if (document.charts.size() < 2) return false;
    std::size_t remaining = 250'000;
    for (const auto& chart : document.charts) {
        for (const auto& measure : chart.measures) {
            if (measure.notes.size() >= remaining) return true;
            remaining -= measure.notes.size();
        }
    }
    return false;
}

auto document_history_t::from(song_document_t document, std::size_t maximum_undo_entries,
                              bool initially_saved) -> document_history_t {
    if (document.revision == 0) {
        document.revision = 1;
    }
    document.reset_chart_indices();
    sync_virtual_tails(document);
    const auto current_revision = document.revision;
    const auto next_revision = current_revision == std::numeric_limits<std::uint64_t>::max()
                                   ? current_revision
                                   : current_revision + 1;
    auto history = document_history_t{
        .document = std::move(document),
        .next_revision = next_revision,
        .saved_revision =
            initially_saved ? std::optional<std::uint64_t>{current_revision} : std::nullopt,
        .maximum_undo_entries = maximum_undo_entries,
    };
    if (maximum_undo_entries > 1 && has_large_authored_note_catalog(history.document))
        (void)history.validation.validate(history.document);
    return history;
}

namespace {
auto read_interactive_chart(const song_document_t& document, chart_id_t id,
    const std::optional<bms_program_target_key_t>& target) -> const chart_document_t* {
    const auto* owner = document.find_bms_program(id);
    if (owner && target && target->difficulty == id) return owner->read_authoring_chart(target->chart);
    return document.read_chart(id);
}
} // namespace
auto document_history_t::read_chart(chart_id_t id) const -> const chart_document_t* {
    return read_interactive_chart(document, id, bms_edit_target);
}
auto document_command_transaction_t::read_chart(chart_id_t id) const -> const chart_document_t* {
    return read_interactive_chart(current_document(), id, bms_target_);
}

auto document_history_t::indices_storage(const chart_document_t& chart) const
    -> const std::shared_ptr<const chart_indices_t>& {
    auto& slot = chart.indices_slot.value_;
    if (!slot) slot = std::make_shared<const chart_indices_t>(chart_indices_t::from(chart));
    return slot;
}

auto document_history_t::indices(chart_id_t id) const -> const chart_indices_t* {
    const auto* chart = read_chart(id);
    return chart ? indices_storage(*chart).get() : nullptr;
}

auto document_history_t::indices_snapshot(chart_id_t id) const
    -> std::shared_ptr<const chart_indices_t> {
    const auto* chart = read_chart(id);
    return chart ? indices_storage(*chart) : std::shared_ptr<const chart_indices_t>{};
}

auto is_document_dirty(const document_history_t& history) noexcept -> bool {
    return !history.saved_revision.has_value() ||
           *history.saved_revision != history.document.revision;
}

namespace {
// Session selection is outside semantic Undo; repair only dangling prepared IDs.
void reconcile_bms_edit_target(document_history_t& history, const song_document_t& before) {
    if (!history.bms_edit_target) return;
    if (before.id != history.document.id) {
        history.bms_edit_target.reset();
        return;
    }
    auto& target = *history.bms_edit_target;
    const auto* current = history.document.find_bms_program(target.difficulty);
    if (!current) {
        history.bms_edit_target.reset();
        return;
    }
    const auto& program = current->prepared().program;
    if (program.target_chart(target.chart) == target.chart) return;
    const auto* previous = before.find_bms_program(target.difficulty);
    auto ancestor = previous ? previous->prepared().program.parent(target.chart) : std::nullopt;
    while (ancestor) {
        if (const auto chart = program.target_chart(*ancestor)) {
            target.chart = *chart;
            return;
        }
        ancestor = previous->prepared().program.parent(*ancestor);
    }
    history.bms_edit_target.reset();
}
} // namespace

static auto commit_validated_document(document_history_t& history, song_document_t&& proposed,
                             std::string label, document_command_options_t options)
    -> document_command_result_t {
    document_command_result_t result{.revision = history.document.revision};
    if (history.next_revision == std::numeric_limits<std::uint64_t>::max()) {
        result.diagnostics.push_back(
            error(diagnostic_code_t::invalid_id, "document revision sequence is exhausted"));
        return result;
    }

    // Direct publication and chart replacement can carry slots from an older snapshot.
    proposed.reset_chart_indices();
    result.diagnostics = reconcile_bms_program_catalogs(history.document, proposed);
    if (diagnostic_queries::has_errors(result.diagnostics)) return result;
    result.diagnostics = reconcile_timing_links(history.document, proposed);
    if (diagnostic_queries::has_errors(result.diagnostics)) return result;
    result.diagnostics = reconcile_sv_recipe_definitions(history.document, proposed);
    if (diagnostic_queries::has_errors(result.diagnostics)) return result;
    result.diagnostics = validate_bms_program_publication(history.document, proposed);
    if (diagnostic_queries::has_errors(result.diagnostics)) return result;
    proposed.revision = history.next_revision;
    if (!options.preserve_retained_source_flags) {
        result.diagnostics = mark_retained_sources_changed(proposed);
        if (!result.diagnostics.empty()) return result;
    }
    sync_virtual_tails(proposed);
    result.diagnostics = history.validation.validate(proposed);
    if (diagnostic_queries::has_errors(result.diagnostics)) {
        return result;
    }

    history.publications.prepare(history.document);
    document_command_record_t record{
        .label = std::move(label),
        .snapshot = std::move(history.document),
        .sequence = history.next_history_sequence++,
    };
    history.document = std::move(proposed);
    reconcile_bms_edit_target(history, record.snapshot);
    history.undo.push_back(std::move(record));
    history.publications.notify(history.document, history.undo.back().snapshot.revision, history.undo.back().label);
    trim_undo_history(history);
    history.redo.clear();
    history.selections.redo.clear();
    release_older_projections(history);
    ++history.next_revision;
    result.applied = true;
    result.revision = history.document.revision;
    return result;
}

auto commit_document_command(document_history_t& history, song_document_t proposed,
    std::string label, document_command_options_t options) -> document_command_result_t {
    return commit_validated_document(history, std::move(proposed), std::move(label), options);
}

document_command_transaction_t::document_command_transaction_t(document_history_t& history)
    : history_(history), outcome_{.revision = history.document.revision},
      bms_target_(history.bms_edit_target) {}

document_command_transaction_t::document_command_transaction_t(document_history_t& history,
    const document_stamp_t& stamp, std::string_view label, document_identity_policy_t policy,
    diagnostic_code_t stale_code)
    : document_command_transaction_t(history) {
    bms_target_ = stamp.bms_target;
    if (stamp.bms_target && stamp.project) policy = document_identity_policy_t::project_and_revision;
    if (!stamp.is_current(source_document(), policy)) {
        outcome_ = rejection(source_document().revision, stale_code, stale_action_message(label));
        finished_ = true;
    }
}

document_command_transaction_t::document_command_transaction_t(document_history_t& history,
    const chart_stamp_t& stamp, std::string_view label, document_identity_policy_t policy,
    diagnostic_code_t stale_code)
    // The proposal owns its target chart; its missing-target validation follows this guard.
    : document_command_transaction_t(history, stamp.document, label, policy, stale_code) {}

auto document_command_transaction_t::is_ready() const noexcept -> bool {
    return !finished_ && !diagnostic_queries::has_errors(outcome_.diagnostics);
}

auto document_command_transaction_t::has_copy() const noexcept -> bool {
    return document_.has_value();
}

auto document_command_transaction_t::current_document() const noexcept -> const song_document_t& {
    return document_ ? *document_ : history_.document;
}

auto document_command_transaction_t::source_document() const noexcept -> const song_document_t& {
    return history_.document;
}

auto document_command_transaction_t::outcome() noexcept -> document_command_result_t& {
    return outcome_;
}

auto document_command_transaction_t::outcome() const noexcept -> const document_command_result_t& {
    return outcome_;
}

auto document_command_transaction_t::source_chart(chart_id_t id) const -> const chart_document_t* {
    return read_interactive_chart(source_document(), id, bms_target_);
}

auto document_command_transaction_t::document() -> song_document_t& {
    if (!document_) {
        document_.emplace(history_.document);
        document_->reset_chart_indices();
    }
    return *document_;
}

void document_command_transaction_t::adopt_document(song_document_t&& document) {
    document_.emplace(std::move(document));
    document_->reset_chart_indices();
}

auto document_command_transaction_t::chart(chart_id_t id) -> chart_document_t* {
    if (!source_chart(id)) return nullptr;
    const auto found = document().find_chart(id);
    return found == nullptr ? nullptr : &*found;
}

auto document_command_transaction_t::rejection(std::uint64_t revision, diagnostic_code_t code,
    std::string message, std::optional<object_id_t> object) -> document_command_result_t {
    document_command_result_t result{.revision = revision};
    wormedit::reject(result, code, std::move(message), object);
    return result;
}

auto document_command_transaction_t::rejection(std::uint64_t revision,
    diagnostic_list_t diagnostics) -> document_command_result_t {
    return {.revision = revision, .diagnostics = std::move(diagnostics)};
}

auto document_command_transaction_t::finish_without_commit() -> document_command_result_t {
    finished_ = true;
    document_.reset();
    return std::move(outcome_);
}

auto document_command_transaction_t::finish_with(document_command_result_t result)
    -> document_command_result_t {
    if (finished_) return result;
    outcome_ = std::move(result);
    return finish_without_commit();
}

auto document_command_transaction_t::reject(diagnostic_code_t code, std::string message,
    std::optional<object_id_t> object) -> document_command_result_t {
    wormedit::reject(outcome_, code, std::move(message), object);
    finished_ = true;
    return std::move(outcome_);
}

auto document_command_transaction_t::commit(std::string label, document_command_options_t options)
    -> document_command_result_t {
    if (!is_ready() || !document_) return std::move(outcome_);
    finished_ = true;
    auto working_document = std::move(*document_);
    return commit_validated_document(history_, std::move(working_document), std::move(label), options);
}

auto document_command_transaction_t::finish_execution(attempt_t<document_edit_effect_t> staged,
                                                      command_noop_policy_t noop_policy)
    -> document_command_result_t {
    if (!staged.value || !staged.ok()) {
        auto result = finish_without_commit();
        if (result.diagnostics.empty())
            result.diagnostics = std::move(staged.diagnostics);
        return result;
    }
    const auto changed = staged.value->changed;
    auto result =
        changed ? commit(std::move(staged.value->command_label), staged.value->options) : finish_without_commit();
    result.diagnostics.insert(result.diagnostics.begin(), staged.diagnostics.begin(),
                              staged.diagnostics.end());
    if (!changed && noop_policy == command_noop_policy_t::accept_without_diagnostics &&
        result.diagnostics.empty())
        result.applied = true;
    return result;
}

namespace {
auto apply_scoped_quantize(document_history_t& history, chart_id_t difficulty,
    const quantize_request_t& request) -> quantize_command_result_t {
    quantize_command_result_t result{.command = {.revision = history.document.revision}};
    document_command_transaction_t transaction(history);
    if (!request.selection) {
        result.command = transaction.reject(diagnostic_code_t::unsupported_feature,
            "Scoped quantization requires an explicit note/BGM selection.");
        return result;
    }
    auto objects = request.selection->notes;
    objects.insert(objects.end(), request.selection->bgm_events.begin(), request.selection->bgm_events.end());
    auto staged = transaction.stage_bms_native_objects(difficulty, objects, bms_existing_edit_kind_t::update,
        [&](chart_document_t& chart) -> attempt_t<document_edit_effect_t> {
            if (!chart.sound_channels.empty()) return {.diagnostics = {error(diagnostic_code_t::unsupported_feature,
                "Scoped quantization cannot rewrite retained sound-channel timing.")}};
            auto plan = quantization_plan_t::from(chart, request);
            result.payload.resolution_moves = std::move(plan.value.resolution_moves);
            result.payload.quantized_moves = std::move(plan.value.quantized_moves);
            result.payload.promoted_from = plan.value.promoted_from;
            result.payload.promoted_to = plan.value.promoted_to;
            if (!plan.value.chart) return {.diagnostics = std::move(plan.diagnostics)};
            chart = std::move(*plan.value.chart);
            return {.value = document_edit_effect_t{.changed = true, .command_label = "Quantize selection"}};
        });
    result.command = transaction.finish_execution(std::move(staged), command_noop_policy_t::accept_without_diagnostics);
    return result;
}
} // namespace

auto apply_quantize_command(document_history_t& history, chart_id_t chart_id,
                            const quantize_request_t& request) -> quantize_command_result_t {
    if (history.document.find_bms_program(chart_id)) return apply_scoped_quantize(history, chart_id, request);
    quantize_command_result_t result;
    result.command.revision = history.document.revision;
    const auto chart = history.read_chart(chart_id);
    if (chart == nullptr) {
        result.command.diagnostics.push_back(error(
            diagnostic_code_t::invalid_id, "quantization command refers to an unknown chart"));
        return result;
    }

    auto proposal = quantization_plan_t::from(*chart, request);
    result.payload.resolution_moves = std::move(proposal.value.resolution_moves);
    result.payload.quantized_moves = std::move(proposal.value.quantized_moves);
    result.payload.promoted_from = proposal.value.promoted_from;
    result.payload.promoted_to = proposal.value.promoted_to;
    if (!proposal.value.chart) {
        result.command.diagnostics = std::move(proposal.diagnostics);
        return result;
    }

    if (request.selection && !is_quantized_stem_audio_valid(history.document, *chart, *proposal.value.chart,
                                                        result.command.diagnostics)) return result;
    auto transaction = document_command_transaction_t(history);
    auto& proposed_document = transaction.document();
    const auto proposed_chart = proposed_document.find_chart(chart_id);
    *proposed_chart = std::move(*proposal.value.chart);
    result.command =
        transaction.commit("Quantize chart");
    return result;
}

auto apply_redivision_command(document_history_t& history,
                              chart_id_t chart_id, std::uint64_t new_resolution)
    -> redivision_command_result_t {
    redivision_command_result_t result;
    result.command.revision = history.document.revision;
    const auto chart = history.read_chart(chart_id);
    if (chart == nullptr) {
        result.command.diagnostics.push_back(
            error(diagnostic_code_t::invalid_id, "redivision command refers to an unknown chart"));
        return result;
    }
    if (chart->divisions_per_standard_measure == new_resolution) {
        return result;
    }

    auto proposal = redivision_plan_t::from(*chart, new_resolution);
    if (!proposal.value.chart) {
        result.command.diagnostics = std::move(proposal.diagnostics);
        return result;
    }
    result.payload.moves = std::move(proposal.value.moves);

    auto transaction = document_command_transaction_t(history);
    if (transaction.has_bms_program(chart_id)) {
        const auto staged = transaction.stage_bms_structure_edit(chart_id,
            [&](chart_document_t& target) -> attempt_t<document_edit_effect_t> {
                target = std::move(*proposal.value.chart);
                return {.value = document_edit_effect_t{.changed = true, .command_label = "Change chart resolution"}};
            });
        result.command = transaction.finish_execution(staged, command_noop_policy_t::accept_without_diagnostics);
        return result;
    }
    auto& proposed_document = transaction.document();
    const auto proposed_chart = proposed_document.find_chart(chart_id);
    *proposed_chart = std::move(*proposal.value.chart);
    result.command =
        transaction.commit("Change chart resolution");
    return result;
}

namespace {
auto restore_snapshot(document_history_t& history, std::vector<document_command_record_t>& source,
                      std::vector<document_command_record_t>& destination, std::string_view label) -> bool {
    if (source.empty()) return false;
    history.publications.prepare(history.document);
    auto record = std::move(source.back());
    source.pop_back();
    std::swap(history.document, record.snapshot);
    reconcile_bms_edit_target(history, record.snapshot);
    history.publications.notify(history.document, record.snapshot.revision, label);
    destination.push_back(std::move(record));
    release_older_projections(history);
    return true;
}
} // namespace

auto undo_document_command(document_history_t& history) -> bool {
    return restore_snapshot(history, history.undo, history.redo, "Undo");
}

auto redo_document_command(document_history_t& history) -> bool {
    if (!restore_snapshot(history, history.redo, history.undo, "Redo")) return false;
    trim_undo_history(history);
    return true;
}

} // namespace wormedit
