#include <wormedit/formats/osu_mania.h>
#include <algorithm>
#include <map>
#include <tuple>
#include <vector>

namespace wormedit {
namespace {
// Notes with equal keys play the same samples at the same moment.
using row_sound_t = std::tuple<std::uint64_t, std::uint64_t, osu_sample_set_t, osu_sample_set_t,
                               std::int64_t, std::int64_t, std::string>;
struct member_t {
    std::uint64_t note{};
    std::int64_t volume{};
};

auto is_played(const note_t& note) -> bool {
    return note.kind == note_kind_t::tap || note.kind == note_kind_t::hold || note.kind == note_kind_t::roll;
}

auto build_row_sound(const note_t& note, const osu_hitsample_t& sample, std::uint64_t row,
                     const osu_sample_context_t& context) -> row_sound_t {
    const auto normal = sample.normal_set == osu_sample_set_t::automatic ? context.normal_set : sample.normal_set;
    const auto addition = sample.addition_set == osu_sample_set_t::automatic ? normal : sample.addition_set;
    return {row, note.sound ? note.sound->value : 0, normal,
            // Without additions the addition set is not heard.
            sample.additions() == 0 ? normal : addition, sample.additions(),
            sample.custom_index == 0 ? context.custom_index : sample.custom_index, sample.filename};
}
} // namespace

auto osu_row_volumes_t::from(const chart_document_t& chart) -> osu_row_volumes_t {
    osu_row_volumes_t result;
    if (!chart.normalize_hitsound_volume) return result;
    const auto contexts = osu_sample_context_index_t::from(chart);
    if (!contexts) return result;
    std::map<row_sound_t, std::vector<member_t>> sounds;
    for (const auto& measure : chart.measures) {
        for (const auto& note : measure.notes) {
            const auto row = contexts->measures.row_of(note.position);
            if (!row || !is_played(note)) continue;
            // osu! plays the default hitsound for a note without settings of its own.
            const auto sample = note.osu_hitsample.value_or(osu_hitsample_t{});
            const auto context = contexts->at(note.position);
            const auto volume = sample.volume == 0 ? context.volume : sample.volume;
            // Volume zero means "inherit", so a silent note has to stay silent through its timing point.
            if (volume > 0) sounds[build_row_sound(note, sample, *row, context)].push_back({note.id.value, volume});
        }
    }
    for (const auto& [sound, members] : sounds) {
        const auto count = static_cast<std::int64_t>(members.size());
        if (count < 2) continue;
        for (const auto& member : members)
            result.shares.emplace(member.note, share_t{
                .volume = std::max<std::int64_t>(1, (member.volume + count / 2) / count), .note_count = members.size()});
    }
    return result;
}

auto osu_row_volumes_t::find(object_id_t note) const -> const share_t* {
    const auto found = shares.find(note.value);
    return found == shares.end() ? nullptr : &found->second;
}
} // namespace wormedit
