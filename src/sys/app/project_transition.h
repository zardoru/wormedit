#pragma once

#include "sys/project/project_open.h"
#include "ui/frontend/session_requests.h"

#include <optional>
#include <string>
#include <utility>
#include <variant>

namespace wormedit::sys {

struct close_application_t {};
struct close_project_t {};
struct new_project_t {
    std::string layout_id;
    std::string audio_path;
};
struct open_project_t {
    std::string path;
    text_encoding_t encoding{text_encoding_t::unknown};
    std::string lane_profile_id;
};

using project_intent_t = std::variant<close_application_t, close_project_t, new_project_t, open_project_t>;

class project_transition_t {
public:
    struct decision_t {
        project_intent_t intent;
        project_open_identity_t origin;
    };

    struct import_options_t {
        open_project_t intent;
        project_open_identity_t origin;
        bool profile_required{};
    };

    void begin(project_intent_t intent, project_open_identity_t origin) {
        phase_ = deciding_t{.decision = {.intent = std::move(intent), .origin = origin}};
    }

    void cancel() { phase_ = std::monostate{}; }

    [[nodiscard]] auto decision() const -> const decision_t* {
        if (const auto* deciding = std::get_if<deciding_t>(&phase_)) return &deciding->decision;
        if (const auto* choosing = std::get_if<choosing_save_path_t>(&phase_)) return &choosing->decision;
        if (const auto* saving = std::get_if<saving_t>(&phase_)) return &saving->decision;
        return nullptr;
    }

    enum class response_t { proceed, ignored, review, discard };

    auto respond(const ui::close_request_t& request, project_open_identity_t current) -> response_t {
        const auto* pending = decision();
        if (request.decision == WORM_UI_CLOSE_NONE) return response_t::proceed;
        if (!pending || request.project_id != pending->origin.document.project ||
            request.revision != pending->origin.document.revision)
            return response_t::ignored;
        if (request.decision == WORM_UI_CLOSE_CANCEL) {
            cancel();
            return response_t::proceed;
        }
        if (current != pending->origin) {
            begin(pending->intent, current);
            return response_t::review;
        }
        if (request.decision == WORM_UI_CLOSE_DISCARD) return response_t::discard;
        if (request.decision == WORM_UI_CLOSE_SAVE)
            phase_ = choosing_save_path_t{.decision = *pending};
        return response_t::proceed;
    }

    [[nodiscard]] auto is_choosing_save_path() const -> bool {
        return std::holds_alternative<choosing_save_path_t>(phase_);
    }

    void save_started(document_stamp_t stamp) {
        if (const auto* pending = std::get_if<choosing_save_path_t>(&phase_))
            phase_ = saving_t{.decision = pending->decision, .stamp = stamp};
    }

    void save_rejected(std::string message) {
        if (is_choosing_save_path()) show_save_failure(std::move(message));
    }

    void save_failed(document_stamp_t stamp, std::string message) {
        const auto* saving = std::get_if<saving_t>(&phase_);
        if (saving && saving->stamp == stamp) show_save_failure(std::move(message));
    }

    [[nodiscard]] auto save_completed(document_stamp_t stamp, bool dirty) -> const decision_t* {
        const auto* pending = decision();
        if (pending && pending->origin.document == stamp && !dirty) return pending;
        const auto* saving = std::get_if<saving_t>(&phase_);
        if (saving && saving->stamp == stamp) phase_ = deciding_t{.decision = saving->decision};
        return nullptr;
    }

    [[nodiscard]] auto close_view(bool has_native_path) const -> ui::close_confirmation_view_t {
        const auto* pending = decision();
        if (!pending) return {};
        const auto* deciding = std::get_if<deciding_t>(&phase_);
        return {.visible = true, .application = std::holds_alternative<close_application_t>(pending->intent),
                .has_native_path = has_native_path, .project_id = pending->origin.document.project,
                .revision = pending->origin.document.revision,
                .status_text = deciding ? std::string_view{deciding->save_failure} : std::string_view{}};
    }

    void open_started(open_project_t intent, project_open_identity_t origin) {
        phase_ = opening_t{.intent = std::move(intent), .origin = origin};
    }

    auto complete_open(project_open_identity_t captured, project_open_identity_t current,
                       const project_open_result_t* result) -> bool {
        const auto* opening = std::get_if<opening_t>(&phase_);
        if (!opening || opening->origin != captured) return false;
        if (captured != current) {
            cancel();
            return false;
        }
        if (result && (result->needs_encoding_choice || result->needs_profile_choice)) {
            auto intent = opening->intent;
            intent.path = result->source_path.string();
            intent.encoding = result->bms_encoding.value_or(text_encoding_t::unknown);
            phase_ = import_options_t{.intent = std::move(intent), .origin = captured,
                                      .profile_required = result->needs_profile_choice};
        } else {
            cancel();
        }
        return true;
    }

    [[nodiscard]] auto import_options() const -> const import_options_t* {
        return std::get_if<import_options_t>(&phase_);
    }

    [[nodiscard]] auto retry(const open_project_t& choices, project_open_identity_t current) const
        -> std::optional<decision_t> {
        const auto* options = import_options();
        if (!options || options->intent.path != choices.path || options->origin != current) return {};
        auto intent = options->intent;
        intent.encoding = choices.encoding;
        intent.lane_profile_id = choices.lane_profile_id;
        return decision_t{.intent = std::move(intent), .origin = options->origin};
    }

    // SDL fills these before the frame dispatches a chart drop or presents the
    // audio wizard. Neither carries approval to replace the active project.
    auto chart_drop_path() -> std::string& { return chart_drop_path_; }
    auto audio_drop_path() -> std::string& { return audio_drop_path_; }

    void reset_session() {
        cancel();
        audio_drop_path_.clear();
    }

private:
    void show_save_failure(std::string message) {
        phase_ = deciding_t{.decision = *decision(), .save_failure = "Save failed: " + message};
    }

    struct deciding_t {
        decision_t decision;
        std::string save_failure;
    };
    struct choosing_save_path_t {
        decision_t decision;
    };
    struct saving_t {
        decision_t decision;
        document_stamp_t stamp;
    };
    struct opening_t {
        open_project_t intent;
        project_open_identity_t origin;
    };
    std::variant<std::monostate, deciding_t, choosing_save_path_t, saving_t, opening_t, import_options_t> phase_;
    std::string chart_drop_path_;
    std::string audio_drop_path_;
};

} // namespace wormedit::sys
