// Random and S-Random: which lane each selected note moves to. lane_transform.cpp applies the result.
#include "lane_shuffle.h"
#include "lane_occupancy.h"

#include <wormedit/core/lane_transform.h>

#include <algorithm>
#include <map>
#include <numeric>
#include <optional>
#include <random>

namespace wormedit {
namespace {

constexpr int maximum_shuffle_attempts = 32;

using lane_choices_t = std::vector<std::vector<bool>>; // choices[item][lane]

// One selected note on a playable lane.
struct shuffled_note_t {
    std::size_t note{}; // Index in the selection.
    std::size_t lane{}; // Index in the stage's lanes.
    lane_occupant_t rows;
    const lane_layout_t* head_layout{};
    const lane_layout_t* tail_layout{};
};

struct shuffled_stage_t {
    std::vector<lane_id_t> lanes;
    std::vector<shuffled_note_t> notes;
};

// Gives every item its own lane, chosen at random among the lanes it may use. Kuhn's matching
// starts from a random assignment, so it finds one whenever one exists.
class lane_matching_t {
  public:
    lane_matching_t(const lane_choices_t& choices, std::size_t lane_count, std::mt19937_64& random)
        : choices_(choices), lane_order_(lane_count), item_of_(lane_count) {
        std::iota(lane_order_.begin(), lane_order_.end(), std::size_t{});
        std::ranges::shuffle(lane_order_, random);
    }

    [[nodiscard]] auto solve() -> std::optional<std::vector<std::size_t>> {
        if (choices_.size() > lane_order_.size()) return std::nullopt;
        for (std::size_t item = 0; item < choices_.size(); ++item)
            if (choices_[item][lane_order_[item]]) item_of_[lane_order_[item]] = item;
        for (std::size_t item = 0; item < choices_.size(); ++item) {
            if (std::ranges::contains(item_of_, std::optional{item})) continue;
            visited_.assign(lane_order_.size(), false);
            if (!place(item)) return std::nullopt;
        }
        std::vector<std::size_t> lanes(choices_.size());
        for (std::size_t lane = 0; lane < item_of_.size(); ++lane)
            if (item_of_[lane]) lanes[*item_of_[lane]] = lane;
        return lanes;
    }

  private:
    // Takes a free lane, or one whose item can move elsewhere.
    auto place(std::size_t item) -> bool {
        for (const auto lane : lane_order_) {
            if (!choices_[item][lane] || visited_[lane]) continue;
            visited_[lane] = true;
            if (item_of_[lane] && !place(*item_of_[lane])) continue;
            item_of_[lane] = item;
            return true;
        }
        return false;
    }

    const lane_choices_t& choices_;
    std::vector<std::size_t> lane_order_;
    std::vector<std::optional<std::size_t>> item_of_;
    std::vector<bool> visited_;
};

auto playable_lanes(const lane_layout_t& layout, stage_group_t stage) -> std::vector<lane_id_t> {
    std::vector<lane_id_t> lanes;
    for (const auto& lane : layout.lanes)
        if (lane.role == lane_role_t::playable && lane.stage == stage) lanes.push_back(lane.id);
    return lanes;
}

// Each side's lanes come from the layout at its first selected note.
auto collect_stages(const chart_document_t& chart, const measure_index_t& index,
                    std::span<note_t* const> notes) -> std::map<stage_group_t, shuffled_stage_t> {
    std::map<stage_group_t, shuffled_stage_t> stages;
    for (std::size_t at = 0; at < notes.size(); ++at) {
        const auto& note = *notes[at];
        const auto* head = layout_at(chart, index, note.position);
        const auto* lane = head ? head->find(note.lane) : nullptr;
        const auto rows = lane_occupant_t::from(note, index);
        if (!rows || !lane || lane->role != lane_role_t::playable) continue;
        auto& stage = stages[lane->stage];
        if (stage.lanes.empty()) stage.lanes = playable_lanes(*head, lane->stage);
        const auto position = std::ranges::find(stage.lanes, note.lane);
        if (position == stage.lanes.end()) continue;
        stage.notes.push_back({.note = at,
                               .lane = static_cast<std::size_t>(position - stage.lanes.begin()),
                               .rows = *rows,
                               .head_layout = head,
                               .tail_layout = note.end ? layout_at(chart, index, *note.end) : head});
    }
    return stages;
}

auto can_use_lane(const shuffled_note_t& note, lane_id_t lane, const lane_occupancy_t& others) -> bool {
    return note.head_layout->has_lane(lane) && note.tail_layout && note.tail_layout->has_lane(lane) &&
           !others.collides(lane, note.rows.begin, note.rows.end);
}

// Random: every note of one lane moves to the same new lane.
auto shuffle_whole_lanes(const shuffled_stage_t& stage, const lane_occupancy_t& others,
                         std::mt19937_64& random) -> std::optional<std::vector<std::size_t>> {
    const auto count = stage.lanes.size();
    lane_choices_t choices(count, std::vector<bool>(count, true));
    for (const auto& note : stage.notes)
        for (std::size_t lane = 0; lane < count; ++lane)
            if (choices[note.lane][lane] && !can_use_lane(note, stage.lanes[lane], others))
                choices[note.lane][lane] = false;
    std::optional<std::vector<std::size_t>> best;
    for (int attempt = 0; attempt < maximum_shuffle_attempts; ++attempt) {
        const auto matched = lane_matching_t{choices, count, random}.solve();
        if (!matched) return std::nullopt;
        best.emplace();
        bool moved = false;
        for (const auto& note : stage.notes) {
            best->push_back((*matched)[note.lane]);
            moved = moved || best->back() != note.lane;
        }
        if (moved) return best; // A shuffle that changes nothing is not what was asked for.
    }
    return best;
}

// S-Random: every row draws again. A chord takes separate lanes and skips the ones still held.
auto shuffle_rows_once(const shuffled_stage_t& stage, const lane_occupancy_t& others,
                       std::mt19937_64& random) -> std::optional<std::vector<std::size_t>> {
    const auto count = stage.lanes.size();
    std::vector<std::size_t> order(stage.notes.size());
    std::iota(order.begin(), order.end(), std::size_t{});
    std::ranges::stable_sort(order, {}, [&](std::size_t at) { return stage.notes[at].rows.begin; });
    std::vector<std::size_t> lanes(stage.notes.size());
    std::vector<std::optional<std::uint64_t>> last_row(count);
    for (std::size_t first = 0; first < order.size();) {
        const auto row = stage.notes[order[first]].rows.begin;
        auto after = first;
        lane_choices_t choices;
        for (; after < order.size() && stage.notes[order[after]].rows.begin == row; ++after) {
            auto& allowed = choices.emplace_back(count);
            for (std::size_t lane = 0; lane < count; ++lane)
                allowed[lane] = (!last_row[lane] || *last_row[lane] < row) &&
                                can_use_lane(stage.notes[order[after]], stage.lanes[lane], others);
        }
        const auto matched = lane_matching_t{choices, count, random}.solve();
        if (!matched) return std::nullopt;
        for (std::size_t at = first; at < after; ++at) {
            lanes[order[at]] = (*matched)[at - first];
            last_row[lanes[order[at]]] = stage.notes[order[at]].rows.end;
        }
        first = after;
    }
    return lanes;
}

// An early hold can leave a later chord without room; another draw usually avoids it.
auto shuffle_rows(const shuffled_stage_t& stage, const lane_occupancy_t& others, std::mt19937_64& random)
    -> std::optional<std::vector<std::size_t>> {
    std::optional<std::vector<std::size_t>> best;
    for (int attempt = 0; attempt < maximum_shuffle_attempts; ++attempt) {
        auto lanes = shuffle_rows_once(stage, others, random);
        if (!lanes) continue;
        best = std::move(lanes);
        if (!std::ranges::equal(*best, stage.notes, {}, {}, &shuffled_note_t::lane)) return best;
    }
    return best;
}

} // namespace

auto shuffled_lanes(const chart_document_t& chart, const measure_index_t& index,
                    std::span<note_t* const> notes, lane_shuffle_t scope, std::uint64_t seed)
    -> std::expected<std::vector<lane_id_t>, std::string> {
    std::unordered_set<std::uint64_t> selected;
    std::vector<lane_id_t> targets;
    for (const auto* note : notes) {
        selected.insert(note->id.value);
        targets.push_back(note->lane);
    }
    const auto others = lane_occupancy_t::from(chart, index, &selected);
    std::mt19937_64 random{seed};
    for (const auto& [side, stage] : collect_stages(chart, index, notes)) {
        const auto lanes = scope == lane_shuffle_t::whole_lanes ? shuffle_whole_lanes(stage, others, random)
                                                                : shuffle_rows(stage, others, random);
        if (!lanes)
            return std::unexpected("No shuffle fits between the notes outside the selection.");
        for (std::size_t at = 0; at < stage.notes.size(); ++at)
            targets[stage.notes[at].note] = stage.lanes[(*lanes)[at]];
    }
    return targets;
}

} // namespace wormedit
