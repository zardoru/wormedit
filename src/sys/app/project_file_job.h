#pragma once

#include "ui/frontend/file_jobs.h"

namespace wormedit::sys {

// Frame snapshot. The same member that supplied progress receives the frame's Cancel.
template <class Owner>
struct project_file_job_t {
    enum class slot_t { none, opening, exporting, saving };

    ui::file_job_view_t progress;
    slot_t slot{slot_t::none};
    void (*request_cancel)(Owner&){};

    template <auto... Jobs>
    [[nodiscard]] static auto from(const Owner& owner, slot_t slot) -> project_file_job_t {
        project_file_job_t active;
        static_cast<void>((active.template select<Jobs>(owner, slot) || ...));
        return active;
    }

    void refill(ui::file_jobs_view_t& view) const {
        view.opening = slot == slot_t::opening ? progress : ui::file_job_view_t{};
        view.exporting = slot == slot_t::exporting ? progress : ui::file_job_view_t{};
        view.saving = slot == slot_t::saving ? progress : ui::file_job_view_t{};
    }

    void cancel(Owner& owner, const ui::file_jobs_action_t& action) const {
        if (request_cancel && ((slot == slot_t::opening && action.cancel_open) ||
                               (slot == slot_t::exporting && action.cancel_export)))
            request_cancel(owner);
    }

private:
    template <auto Job>
    auto select(const Owner& owner, slot_t target_slot) -> bool {
        if (!(owner.*Job).is_busy()) return false;
        progress = (owner.*Job).view();
        slot = target_slot;
        request_cancel = [](Owner& target) { (target.*Job).cancel(); };
        return true;
    }
};

} // namespace wormedit::sys
