#include "text_util.h"
#include <wormedit/core/sound_group_proposal.h>

#include <wormedit/core/natural_order.h>

#include <algorithm>
#include <map>
#include <ranges>
#include <string_view>
#include <utility>

namespace wormedit {
namespace {
using wormedit::text_util::ascii_lowercase;

auto filename_part(std::string_view name) -> std::string_view {
    const auto separator = name.find_last_of("/\\");
    return separator == std::string_view::npos ? name : name.substr(separator + 1);
}

// A name with its filename already found, so that sorting does not look for it in every comparison.
struct path_name_t {
    std::string_view full;
    std::string_view filename;

    [[nodiscard]] static auto from(std::string_view name) -> path_name_t { return {name, filename_part(name)}; }
};

auto filename_order_less(const path_name_t& left, const path_name_t& right) -> bool {
    // Natural order ties only on identical text, so one comparison settles two different filenames.
    if (left.filename != right.filename) return natural_name_less(left.filename, right.filename);
    return natural_name_less(left.full, right.full);
}

auto without_extension(std::string_view name) -> std::string_view {
    const auto dot = name.find_last_of('.');
    if (dot == std::string_view::npos || dot == 0) return name;
    return name.substr(0, dot);
}

// What a sample name ends with to tell the sounds of one instrument apart: a number, a pitch, a take letter.
struct mark_t {
    std::size_t begin{};
    // `piano2_001`: 2 may name another instrument. A pitch or a take letter behind a number never does.
    bool may_name_series{};
};
using found_mark_t = std::optional<mark_t>;

constexpr std::string_view separators = "_-. ";
constexpr auto is_digit(char value) -> bool { return value >= '0' && value <= '9'; }
constexpr auto is_lower(char value) -> bool { return value >= 'a' && value <= 'z'; }
constexpr auto is_letter(char value) -> bool { return is_lower(value) || (value >= 'A' && value <= 'Z'); }
constexpr auto is_separator(char value) -> bool { return separators.contains(value); }
constexpr auto is_note_letter(char value) -> bool { return std::string_view{"abcdefgABCDEFG"}.contains(value); }
constexpr auto is_sharp(char value) -> bool { return value == '#' || value == '+'; }

auto without_trailing_separators(std::string_view text) -> std::string_view {
    return text.substr(0, text.find_last_not_of(separators) + 1);
}

// Where the characters at the end that all satisfy `matches` begin.
auto begin_of_trailing(std::string_view text, auto&& matches) -> std::size_t {
    auto begin = text.size();
    while (begin > 0 && matches(text[begin - 1])) --begin;
    return begin;
}

// Takes the characters at the front that satisfy `matches`; tells whether there were any.
auto take(std::string_view& text, auto&& matches) -> bool {
    const auto end = static_cast<std::size_t>(std::ranges::find_if_not(text, matches) - text.begin());
    text.remove_prefix(end);
    return end > 0;
}

auto take_one(std::string_view& text, auto&& matches) -> bool {
    if (text.empty() || !matches(text.front())) return false;
    text.remove_prefix(1);
    return true;
}

auto take_one(std::string_view& text, char value) -> bool {
    return take_one(text, [value](char next) { return next == value; });
}

// The music that mid2bms puts in its file names: v100l16-3o5cp is volume 100, length 16-3 and a C#5.
auto is_mid2bms_note(std::string_view text) -> bool {
    if (take_one(text, 'v') && !take(text, is_digit)) return false;
    if (!take_one(text, 'l') || !take_one(text, is_digit)) return false;
    take(text, [](char value) { return is_digit(value) || (is_separator(value) && value != ' '); });
    return take_one(text, 'o') && take_one(text, is_digit) &&
           std::ranges::all_of(text, [](char value) { return is_digit(value) || is_lower(value) || is_sharp(value) || value == '-'; });
}

// One of C4, c#4, Db4, Cs4, C4#, 4c# and c#.
auto take_pitch(std::string_view& text) -> bool {
    if (take_one(text, is_digit)) return take_one(text, is_note_letter) && take_one(text, is_sharp);
    if (!take_one(text, is_note_letter)) return false;
    const bool has_sharp = take_one(text, is_sharp);
    if (!has_sharp && text.size() > 1 && is_digit(text[1])) take_one(text, [](char value) { return value == 'b' || value == 's'; });
    if (!take_one(text, is_digit)) return has_sharp;
    if (!has_sharp) take_one(text, is_sharp);
    return text.empty() || !is_digit(text.front());
}

// One pitch, or a chord such as C4E4G4.
auto is_pitches(std::string_view text) -> bool {
    if (text.empty()) return false;
    while (!text.empty())
        if (!take_pitch(text)) return false;
    return true;
}

auto find_mid2bms_note(std::string_view text) -> found_mark_t {
    for (auto at = text.find_first_of(separators); at != std::string_view::npos; at = text.find_first_of(separators, at + 1))
        if (is_mid2bms_note(text.substr(at + 1))) return mark_t{at + 1};
    return std::nullopt;
}

// The notes that mid2bms puts behind a number: piano_00012_gcp.
auto find_notes_after_number(std::string_view text) -> found_mark_t {
    const auto begin = begin_of_trailing(text, [](char value) {
        return (is_note_letter(value) && is_lower(value)) || value == 'r' || value == 'p' || is_sharp(value);
    });
    if (begin == text.size() || begin < 2 || !is_separator(text[begin - 1]) || !is_digit(text[begin - 2])) return std::nullopt;
    return mark_t{begin};
}

// bass_C#4, and bassC4, where the capital shows that a note begins.
auto find_pitches(std::string_view text) -> found_mark_t {
    const auto separator = text.find_last_of(separators);
    const auto word = separator == std::string_view::npos ? 0 : separator + 1;
    if (word > 0 && is_pitches(text.substr(word))) return mark_t{word};
    for (auto begin = word + 1; begin < text.size(); ++begin)
        if (is_lower(text[begin - 1]) && !is_lower(text[begin]) && is_letter(text[begin]) && is_pitches(text.substr(begin)))
            return mark_t{begin};
    return std::nullopt;
}

// fill(14), fill [3]
auto find_bracketed_number(std::string_view text) -> found_mark_t {
    if (!text.ends_with(')') && !text.ends_with(']')) return std::nullopt;
    const auto begin = text.find_last_of("([");
    if (begin == std::string_view::npos || std::ranges::none_of(text.substr(begin), is_digit)) return std::nullopt;
    return mark_t{begin, true};
}

auto find_number(std::string_view text) -> found_mark_t {
    const auto begin = begin_of_trailing(text, is_digit);
    return begin == text.size() ? std::nullopt : found_mark_t{{begin, true}};
}

// snare_12b, and hihat_c.
auto find_take_letter(std::string_view text) -> found_mark_t {
    if (text.size() < 2 || !is_letter(text.back())) return std::nullopt;
    const auto letter = text.size() - 1;
    if (is_separator(text[letter - 1])) return mark_t{letter, true};
    const auto number = begin_of_trailing(text.substr(0, letter), is_digit);
    return number == letter ? std::nullopt : found_mark_t{{number}};
}

auto find_last_mark(std::string_view text) -> found_mark_t {
    for (const auto find : {find_mid2bms_note, find_notes_after_number, find_pitches, find_bracketed_number, find_number,
                            find_take_letter})
        if (const auto mark = find(text)) return mark;
    return std::nullopt;
}

struct name_prefix_t {
    std::string_view text;
    bool may_name_series{};
};

// Views the name that it is made from, which must outlive it.
struct sample_name_t {
    path_name_t name;
    // piano, piano2, piano2_001: the instrument first, then with each mark behind it. Empty when only marks are there.
    std::vector<name_prefix_t> prefixes;

    [[nodiscard]] static auto from(std::string_view name) -> sample_name_t {
        sample_name_t result{.name = path_name_t::from(name), .prefixes = {}};
        auto text = without_trailing_separators(without_extension(result.name.filename));
        for (auto mark = find_last_mark(text); mark; mark = find_last_mark(text)) {
            const auto before = without_trailing_separators(text.substr(0, mark->begin));
            if (before.empty()) break;
            result.prefixes.push_back({text, mark->may_name_series});
            text = before;
        }
        // Only a number, or only a pitch.
        if (result.prefixes.empty() && find_last_mark(text)) return result;
        if (!text.empty()) result.prefixes.push_back({text});
        std::ranges::reverse(result.prefixes);
        return result;
    }
    // 7F, A1 or C#4. In some lists such a name is a series, as v1 and v2 are.
    [[nodiscard]] auto is_slot_or_pitch() const -> bool {
        return prefixes.empty() || prefixes.back().text.size() <= 2 || is_pitches(prefixes.back().text);
    }
    [[nodiscard]] auto has_marks_behind(std::size_t depth) const -> bool { return prefixes.size() > depth + 1; }
};

// 0A, 7F and C#4 say that the list names its files by slot or by pitch, so A1 and A2 are no series either.
auto has_slot_names(const std::vector<std::string>& names) -> bool {
    return std::ranges::any_of(names, [](std::string_view name) {
        const auto stem = without_extension(filename_part(name));
        return (stem.size() == 2 && is_digit(stem[0]) && is_letter(stem[1])) ||
               (stem.size() == 3 && is_note_letter(stem[0]) && stem[1] == '#' && is_digit(stem[2]));
    });
}

struct sample_group_t {
    std::string name;
    std::vector<std::string> members;
};

struct sample_groups_t {
    std::vector<sample_group_t> groups;
    std::vector<std::string> ungrouped;

    // The names share their prefix at `depth`. A number behind it that repeats often names a series of its own:
    // piano1_001 to piano1_040 and piano2_001 to piano2_040 are two groups, tom_64_01 and tom_65_01 are one.
    void add(const std::vector<const sample_name_t*>& names, std::size_t depth) {
        auto rest = std::vector<const sample_name_t*>{};
        auto series = std::map<std::string, std::vector<const sample_name_t*>>{};
        for (const auto* name : names) {
            if (name->has_marks_behind(depth + 1)) series[ascii_lowercase(name->prefixes[depth + 1].text)].push_back(name);
            else rest.push_back(name);
        }
        const auto may_split = [&](const auto& entry) {
            return std::ranges::all_of(entry.second, [&](const auto* name) { return name->prefixes[depth + 1].may_name_series; });
        };
        constexpr std::size_t least_mean_size = 4;
        const bool share_more = rest.empty() && series.size() == 1;
        const bool splits = share_more || (names.size() - rest.size() >= least_mean_size * series.size() &&
                                           std::ranges::all_of(series, may_split));
        for (const auto& [text, members] : series) {
            if (splits && members.size() > 1) add(members, depth + 1);
            else rest.insert(rest.end(), members.begin(), members.end());
        }
        add_group(rest, depth);
    }

  private:
    void add_group(std::vector<const sample_name_t*> names, std::size_t depth) {
        if (names.size() < 2) {
            for (const auto* name : names) ungrouped.emplace_back(name->name.full);
            return;
        }
        // Imported files usually arrive in this order.
        if (!std::ranges::is_sorted(names, filename_order_less, &sample_name_t::name))
            std::ranges::sort(names, filename_order_less, &sample_name_t::name);
        auto& group = groups.emplace_back(std::string(names.front()->prefixes[depth].text));
        group.members.reserve(names.size());
        for (const auto* name : names) group.members.emplace_back(name->name.full);
    }
};

// The groups that the project has, and the sounds that go to them.
struct existing_groups_t {
    std::map<std::string, const sound_group_t*> by_name;
    std::map<sound_group_id_t, proposed_sound_group_t> joined;

    [[nodiscard]] static auto from(std::span<const sound_group_t> groups) -> existing_groups_t {
        existing_groups_t result;
        for (const auto& group : groups) result.by_name.emplace(ascii_lowercase(group.name), &group);
        return result;
    }
    auto join(std::string_view group_name, const auto& names) -> bool {
        if (by_name.empty()) return false;
        const auto found = by_name.find(ascii_lowercase(group_name));
        if (found == by_name.end()) return false;
        const auto& group = *found->second;
        auto& proposal = joined.try_emplace(group.id, proposed_sound_group_t{group.name, group.id, {}}).first->second;
        proposal.members.insert(proposal.members.end(), names.begin(), names.end());
        return true;
    }
    // piano2_005 joins piano2, not piano: piano2 may be another instrument.
    auto join(const sample_name_t& sample) -> bool {
        return std::ranges::any_of(sample.prefixes | std::views::reverse | std::views::take(2),
                                   [&](const auto& prefix) { return join(prefix.text, std::views::single(sample.name.full)); });
    }
};

} // namespace

auto propose_sound_groups(const std::vector<std::string>& names, std::span<const sound_group_t> existing_groups)
    -> sound_group_proposals_t {
    const bool ignores_slots = has_slot_names(names);
    auto samples = std::vector<sample_name_t>{};
    samples.reserve(names.size());
    for (const auto& name : names) samples.push_back(sample_name_t::from(name));

    auto existing = existing_groups_t::from(existing_groups);
    auto instruments = std::map<std::string, std::vector<const sample_name_t*>>{};
    auto found = sample_groups_t{};
    for (const auto& sample : samples) {
        if (existing.join(sample)) continue;
        if (sample.prefixes.empty() || (ignores_slots && sample.is_slot_or_pitch()))
            found.ungrouped.emplace_back(sample.name.full);
        else instruments[ascii_lowercase(sample.prefixes.front().text)].push_back(&sample);
    }
    for (const auto& [text, members] : instruments) {
        // The same name twice, in two folders, is no series.
        if (std::ranges::any_of(members, [](const auto* name) { return name->has_marks_behind(0); })) found.add(members, 0);
        else for (const auto* name : members) found.ungrouped.emplace_back(name->name.full);
    }

    auto result = sound_group_proposals_t{.groups = {}, .ungrouped_names = std::move(found.ungrouped)};
    for (auto& group : found.groups)
        if (!existing.join(group.name, group.members))
            result.groups.push_back({.name = std::move(group.name), .existing_group = std::nullopt, .members = std::move(group.members)});
    for (auto& entry : existing.joined) {
        std::ranges::sort(entry.second.members, filename_order_less, path_name_t::from);
        result.groups.push_back(std::move(entry.second));
    }
    std::ranges::sort(result.groups, natural_name_less, &proposed_sound_group_t::name);
    std::ranges::sort(result.ungrouped_names, filename_order_less, path_name_t::from);
    return result;
}

} // namespace wormedit
