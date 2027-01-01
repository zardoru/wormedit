#pragma once

#include "sys/project/project_open.h"

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <variant>

namespace wormedit::ui {
struct close_confirmation_view_t;
struct close_request_t;
struct workspace_view_t;
} // namespace wormedit::ui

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
        std::shared_ptr<const bms_encoding_guess_t> encoding_guess{};
    };

    enum class response_t { proceed, ignored, review, discard };

    void begin(project_intent_t intent, project_open_identity_t origin);
    void cancel();
    void wait_for_autosave(decision_t approved, bool keep_prompt);
    [[nodiscard]] auto resume_after_autosave(project_open_identity_t current) -> std::optional<decision_t>;
    [[nodiscard]] auto decision() const -> const decision_t*;
    auto respond(const ui::close_request_t& request, project_open_identity_t current) -> response_t;
    [[nodiscard]] auto is_choosing_save_path() const -> bool;
    void save_started(document_stamp_t stamp);
    void save_rejected(std::string message);
    void save_failed(document_stamp_t stamp, std::string message);
    [[nodiscard]] auto save_completed(document_stamp_t stamp, bool dirty) -> const decision_t*;
    [[nodiscard]] auto close_view(bool has_native_path, std::string_view project_title = {}) const -> ui::close_confirmation_view_t;
    void open_started(open_project_t intent, project_open_identity_t origin);
    auto complete_open(project_open_identity_t captured, project_open_identity_t current,
                       const project_open_result_t* result) -> bool;
    [[nodiscard]] auto import_options() const -> const import_options_t*;
    // Shows the dropped song and the import choices still waiting for an answer. The view borrows their text.
    void fill_view(ui::workspace_view_t& view) const;
    [[nodiscard]] auto retry(const open_project_t& choices, project_open_identity_t current) const
        -> std::optional<decision_t>;
    // SDL fills these before dispatching a chart drop or presenting the audio wizard.
    auto chart_drop_path() -> std::string&;
    auto audio_drop_path() -> std::string&;
    void reset_session();

private:
    void show_save_failure(std::string message);

    struct confirmation_t {
        decision_t decision;
        std::optional<import_options_t> interrupted_import;
    };
    [[nodiscard]] auto make_confirmation(decision_t decision) const -> confirmation_t;
    [[nodiscard]] auto confirmation() const -> const confirmation_t*;
    void cancel_confirmation();

    struct deciding_t {
        confirmation_t confirmation;
        std::string save_failure;
    };
    struct waiting_for_autosave_t {
        confirmation_t confirmation;
        bool keep_prompt{};
    };
    struct choosing_save_path_t {
        confirmation_t confirmation;
    };
    struct saving_t {
        confirmation_t confirmation;
        document_stamp_t stamp;
    };
    struct opening_t {
        open_project_t intent;
        project_open_identity_t origin;
    };
    std::variant<std::monostate, deciding_t, choosing_save_path_t, saving_t,
                 waiting_for_autosave_t, opening_t, import_options_t> phase_;
    std::string chart_drop_path_;
    std::string audio_drop_path_;
};

} // namespace wormedit::sys
