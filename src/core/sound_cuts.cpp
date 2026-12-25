#include <wormedit/core/command.h>
#include <wormedit/core/sound_cuts.h>

#include <algorithm>
#include <functional>
#include <utility>

namespace wormedit {
namespace {

void normalize_cuts(std::vector<std::uint64_t>& cuts) {
    std::ranges::sort(cuts);
    const auto repeated = std::ranges::unique(cuts);
    cuts.erase(repeated.begin(), repeated.end());
    if (!cuts.empty() && cuts.front() == 0) cuts.erase(cuts.begin());
}

auto stage_sound_cuts(document_command_transaction_t& transaction, set_sound_cuts_action_t action)
    -> attempt_t<document_edit_effect_t> {
    normalize_cuts(action.cut_frames);
    return transaction.stage([&](song_document_t& song) -> attempt_t<document_edit_effect_t> {
        const auto sound = std::ranges::find(song.resources, action.sound, &resource_entry_t::id);
        if (!action.sound || sound == song.resources.end())
            return {.diagnostics = {error(diagnostic_code_t::invalid_id, "The sound to cut is not in this project.")}};
        if (action.cut_frames.size() > maximum_sound_cuts)
            return {.diagnostics = {error(diagnostic_code_t::unsupported_feature, "A sound holds at most 20000 cuts.")}};
        if (sound->cut_frames == action.cut_frames) return {.value = document_edit_effect_t{}};
        const auto* label = action.cut_frames.empty() ? "Clear sound cuts" : "Cut sound";
        sound->cut_frames = std::move(action.cut_frames);
        return {.value = document_edit_effect_t{.changed = true, .command_label = label}};
    });
}

} // namespace

auto is_valid_sound_cuts(std::span<const std::uint64_t> cut_frames) -> bool {
    return cut_frames.size() <= maximum_sound_cuts && (cut_frames.empty() || cut_frames.front() != 0) &&
           std::ranges::adjacent_find(cut_frames, std::ranges::greater_equal{}) == cut_frames.end();
}

auto apply_sound_cuts(document_history_t& history, set_sound_cuts_action_t action) -> document_command_result_t {
    document_command_transaction_t transaction(history);
    return transaction.finish_execution(stage_sound_cuts(transaction, std::move(action)));
}

} // namespace wormedit
