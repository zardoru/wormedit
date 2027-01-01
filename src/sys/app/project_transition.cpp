#include "sys/app/project_transition.h"
#include "ui/frontend/session_requests.h"
#include "ui/frontend/workspace.h"

#include <wormedit/formats/bms_encoding_guess.h>

#include <utility>

namespace wormedit::sys {

auto project_transition_t::make_confirmation(decision_t decision) const -> confirmation_t {
    std::optional<import_options_t> interrupted;
    if (const auto* options = import_options()) interrupted = *options;
    else if (const auto* pending = confirmation()) interrupted = pending->interrupted_import;
    return {.decision = std::move(decision), .interrupted_import = std::move(interrupted)};
}

void project_transition_t::begin(project_intent_t intent, project_open_identity_t origin) {
    phase_ = deciding_t{.confirmation = make_confirmation({.intent = std::move(intent), .origin = origin})};
}

void project_transition_t::wait_for_autosave(decision_t approved, bool keep_prompt) {
    phase_ = waiting_for_autosave_t{.confirmation = make_confirmation(std::move(approved)),
                                    .keep_prompt = keep_prompt};
}

auto project_transition_t::resume_after_autosave(project_open_identity_t current) -> std::optional<decision_t> {
    auto* waiting = std::get_if<waiting_for_autosave_t>(&phase_);
    if (!waiting) return {};
    auto approved = std::move(waiting->confirmation.decision);
    if (approved.origin != current) {
        // An edit made during the wait was never approved for discard.
        begin(std::move(approved.intent), current);
        return {};
    }
    cancel();
    return approved;
}

void project_transition_t::cancel() { phase_ = std::monostate{}; }

auto project_transition_t::decision() const -> const decision_t* {
    const auto* pending = confirmation();
    return pending ? &pending->decision : nullptr;
}

auto project_transition_t::confirmation() const -> const confirmation_t* {
    if (const auto* deciding = std::get_if<deciding_t>(&phase_)) return &deciding->confirmation;
    if (const auto* waiting = std::get_if<waiting_for_autosave_t>(&phase_)) return &waiting->confirmation;
    if (const auto* choosing = std::get_if<choosing_save_path_t>(&phase_)) return &choosing->confirmation;
    if (const auto* saving = std::get_if<saving_t>(&phase_)) return &saving->confirmation;
    return nullptr;
}

void project_transition_t::cancel_confirmation() {
    auto interrupted = confirmation()->interrupted_import;
    if (interrupted) phase_ = std::move(*interrupted);
    else cancel();
}

auto project_transition_t::respond(const ui::close_request_t& request, project_open_identity_t current) -> response_t {
    const auto* pending = decision();
    if (request.decision == WORM_UI_CLOSE_NONE) return response_t::proceed;
    if (!pending || request.project_id != pending->origin.document.project ||
        request.revision != pending->origin.document.revision)
        return response_t::ignored;
    if (request.decision == WORM_UI_CLOSE_CANCEL) {
        cancel_confirmation();
        return response_t::proceed;
    }
    if (current != pending->origin) {
        begin(pending->intent, current);
        return response_t::review;
    }
    if (request.decision == WORM_UI_CLOSE_DISCARD) return response_t::discard;
    if (request.decision == WORM_UI_CLOSE_SAVE)
        phase_ = choosing_save_path_t{.confirmation = *confirmation()};
    return response_t::proceed;
}

auto project_transition_t::is_choosing_save_path() const -> bool {
    return std::holds_alternative<choosing_save_path_t>(phase_);
}

void project_transition_t::save_started(document_stamp_t stamp) {
    if (const auto* pending = std::get_if<choosing_save_path_t>(&phase_))
        phase_ = saving_t{.confirmation = pending->confirmation, .stamp = stamp};
}

void project_transition_t::save_rejected(std::string message) {
    if (is_choosing_save_path()) show_save_failure(std::move(message));
}

void project_transition_t::save_failed(document_stamp_t stamp, std::string message) {
    const auto* saving = std::get_if<saving_t>(&phase_);
    if (saving && saving->stamp == stamp) show_save_failure(std::move(message));
}

auto project_transition_t::save_completed(document_stamp_t stamp, bool dirty) -> const decision_t* {
    const auto* pending = decision();
    if (pending && pending->origin.document == stamp && !dirty) return pending;
    const auto* saving = std::get_if<saving_t>(&phase_);
    if (saving && saving->stamp == stamp) phase_ = deciding_t{.confirmation = saving->confirmation};
    return nullptr;
}

auto project_transition_t::close_view(bool has_native_path, std::string_view project_title) const
    -> ui::close_confirmation_view_t {
    const auto* pending = decision();
    if (!pending) return {};
    std::string_view status;
    if (const auto* waiting = std::get_if<waiting_for_autosave_t>(&phase_)) {
        if (!waiting->keep_prompt) return {};
        status = "Waiting for autosave…";
    } else if (const auto* deciding = std::get_if<deciding_t>(&phase_)) {
        status = deciding->save_failure;
    }
    return {.visible = true, .application = std::holds_alternative<close_application_t>(pending->intent),
            .has_native_path = has_native_path, .project_id = pending->origin.document.project,
            .revision = pending->origin.document.revision,
            .status_text = status,
            .project_title = project_title};
}

void project_transition_t::open_started(open_project_t intent, project_open_identity_t origin) {
    phase_ = opening_t{.intent = std::move(intent), .origin = origin};
}

auto project_transition_t::complete_open(project_open_identity_t captured, project_open_identity_t current,
                                         const project_open_result_t* result) -> bool {
    const auto* opening = std::get_if<opening_t>(&phase_);
    if (!opening || opening->origin != captured) return false;
    if (captured != current) {
        cancel();
        return false;
    }
    if (result && !result->is_success() && (result->needs_encoding_choice || result->needs_profile_choice)) {
        auto intent = opening->intent;
        intent.path = result->source_path.string();
        intent.encoding = result->bms_encoding.value_or(text_encoding_t::unknown);
        phase_ = import_options_t{.intent = std::move(intent), .origin = captured,
                                  .profile_required = result->needs_profile_choice,
                                  .encoding_guess = result->encoding_guess};
    } else {
        cancel();
    }
    return true;
}

auto project_transition_t::import_options() const -> const import_options_t* {
    return std::get_if<import_options_t>(&phase_);
}

void project_transition_t::fill_view(ui::workspace_view_t& view) const {
    view.pending_new_project_audio_path = audio_drop_path_;
    const auto* options = import_options();
    view.pending_bms_encoding_path = options ? std::string_view{options->intent.path} : std::string_view{};
    view.pending_bms_profile_required = options && options->profile_required;
    view.pending_bms_encoding = options ? options->intent.encoding : text_encoding_t::unknown;
    view.pending_bms_encoding_samples.clear();
    if (!options || !options->encoding_guess) return;
    for (const auto& sample : options->encoding_guess->samples)
        view.pending_bms_encoding_samples.push_back({.id = sample.encoding, .label = sample.text});
}

auto project_transition_t::retry(const open_project_t& choices, project_open_identity_t current) const
    -> std::optional<decision_t> {
    const auto* options = import_options();
    if (!options || options->intent.path != choices.path || options->origin != current) return {};
    auto intent = options->intent;
    intent.encoding = choices.encoding;
    intent.lane_profile_id = choices.lane_profile_id;
    return decision_t{.intent = std::move(intent), .origin = options->origin};
}

auto project_transition_t::chart_drop_path() -> std::string& { return chart_drop_path_; }

auto project_transition_t::audio_drop_path() -> std::string& { return audio_drop_path_; }

void project_transition_t::reset_session() {
    cancel();
    audio_drop_path_.clear();
}

void project_transition_t::show_save_failure(std::string message) {
    phase_ = deciding_t{.confirmation = *confirmation(), .save_failure = "Save failed: " + message};
}

} // namespace wormedit::sys
