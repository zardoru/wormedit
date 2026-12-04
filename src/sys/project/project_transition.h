#pragma once

#include <wormedit/core/document_command_types.h>
#include <wormedit/core/vocabulary.h>

#include <string>
#include <string_view>
#include <utility>

namespace wormedit::sys {

enum class project_transition_target_t { none, application, project, new_project, open_file };

struct project_transition_request_t {
    project_transition_target_t target{project_transition_target_t::none};
    std::string path;
    std::string layout;
    text_encoding_t encoding{text_encoding_t::unknown};
    std::string lane_profile;
};

// Captures the document and the requested operation independently of the frame
// action that admitted it. Completion and retries consume these same values.
class project_transition_t {
public:
    void capture(project_transition_request_t request, document_stamp_t stamp) {
        request_ = std::move(request);
        stamp_ = stamp;
        phase_ = phase_t::confirmation;
        save_failure_.clear();
    }

    [[nodiscard]] auto request() const -> const project_transition_request_t& { return request_; }
    [[nodiscard]] auto stamp() const -> document_stamp_t { return stamp_; }
    [[nodiscard]] auto save_failure() const -> const std::string& { return save_failure_; }

    [[nodiscard]] auto captures(document_stamp_t stamp) const -> bool {
        return phase_ != phase_t::idle && stamp_.project == stamp.project &&
               stamp_.revision == stamp.revision;
    }

    [[nodiscard]] auto is_confirming() const -> bool {
        return phase_ == phase_t::confirmation || phase_ == phase_t::save_requested;
    }

    void refresh_stamp(document_stamp_t stamp) { stamp_ = stamp; }
    void request_save() { phase_ = phase_t::save_requested; }
    [[nodiscard]] auto is_save_requested() const -> bool { return phase_ == phase_t::save_requested; }
    void set_save_failure(std::string text) { save_failure_ = std::move(text); }

    void await_import_options() { phase_ = phase_t::import_options; }
    [[nodiscard]] auto is_awaiting_import_options() const -> bool {
        return phase_ == phase_t::import_options;
    }

    [[nodiscard]] auto resume_import(document_stamp_t stamp, std::string_view path,
                                     text_encoding_t encoding, std::string lane_profile) -> bool {
        if (!is_awaiting_import_options() || !captures(stamp) || request_.path != path)
            return false;
        request_.encoding = encoding;
        request_.lane_profile = std::move(lane_profile);
        phase_ = phase_t::confirmation;
        return true;
    }

private:
    enum class phase_t { idle, confirmation, save_requested, import_options };
    project_transition_request_t request_;
    document_stamp_t stamp_;
    phase_t phase_{phase_t::idle};
    std::string save_failure_;
};

} // namespace wormedit::sys
