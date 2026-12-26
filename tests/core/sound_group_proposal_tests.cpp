#include <wormedit/core/sound_group_proposal.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <chrono>
#include <span>
#include <string>
#include <vector>

using namespace wormedit;

TEST_CASE("sound_group_proposal collect numbered stems across sources") {
    const auto result = propose_sound_groups(
        {"/one/kick_001.wav", "snare-01.ogg", "C:\\two\\kick.002.wav", "snare-02.ogg",
         "hihat 01.wav", "hihat 02.wav", "loose.wav"}, {});

    REQUIRE(result.groups.size() == 3);
    CHECK(result.groups[0].name == "hihat");
    CHECK(result.groups[1].name == "kick");
    CHECK(result.groups[2].name == "snare");
    CHECK(result.groups[1].members == std::vector<std::string>{
        "C:\\two\\kick.002.wav", "/one/kick_001.wav"});
    CHECK(result.ungrouped_names == std::vector<std::string>{"loose.wav"});
}

TEST_CASE("sound_group_proposal use natural ordering and leave lone numbered names loose") {
    const auto result = propose_sound_groups(
        {"snd12.wav", "snd2.wav", "snd10.wav", "snd1.wav", "snd_fx.wav", "solo_001.wav"}, {});

    REQUIRE(result.groups.size() == 1);
    CHECK(result.groups.front().name == "snd");
    CHECK(result.groups.front().members == std::vector<std::string>{
        "snd1.wav", "snd2.wav", "snd10.wav", "snd12.wav"});
    CHECK(result.ungrouped_names == std::vector<std::string>{"snd_fx.wav", "solo_001.wav"});
}

TEST_CASE("sound_group_proposal join an existing group and fold case") {
    const auto groups = std::vector<sound_group_t>{{.id = sound_group_id_t{7}, .name = "Drums"}};
    const auto result = propose_sound_groups(
        {"DRUMS_02.wav", "drums_01.wav", "Drums.wav", "KiCk_01.wav", "kick_02.wav"}, groups);

    REQUIRE(result.groups.size() == 2);
    CHECK(result.groups[0].name == "Drums");
    CHECK(result.groups[0].existing_group == sound_group_id_t{7});
    CHECK(result.groups[0].members == std::vector<std::string>{
        "Drums.wav", "drums_01.wav", "DRUMS_02.wav"});
    CHECK(result.groups[1].name == "KiCk");
    CHECK_FALSE(result.groups[1].existing_group.has_value());
}

TEST_CASE("sound_group_proposal handles 1300 names efficiently") {
    auto names = std::vector<std::string>{};
    names.reserve(1300);
    for (auto index = 0; index < 1300; ++index) {
        names.push_back("stem_" + std::to_string(index + 1) + ".wav");
    }

#ifdef NDEBUG
    const auto start = std::chrono::steady_clock::now();
#endif
    const auto result = propose_sound_groups(names, {});
#ifdef NDEBUG
    const auto elapsed = std::chrono::steady_clock::now() - start;
#endif

    REQUIRE(result.groups.size() == 1);
    CHECK(result.groups.front().members.size() == 1300);
#ifdef NDEBUG
    CHECK(elapsed < std::chrono::milliseconds{10});
#endif
}

TEST_CASE("sound_group_proposal are empty and permutation deterministic") {
    const auto empty = propose_sound_groups({}, {});
    CHECK(empty.groups.empty());
    CHECK(empty.ungrouped_names.empty());

    const auto first = propose_sound_groups(
        {"snd10.wav", "SND2.wav", "snd1.wav", "single_001.wav", "001.wav"}, {});
    const auto second = propose_sound_groups(
        {"001.wav", "single_001.wav", "snd1.wav", "SND2.wav", "snd10.wav"}, {});
    REQUIRE(first.groups.size() == 1);
    CHECK(first.groups == second.groups);
    CHECK(first.ungrouped_names == second.ungrouped_names);
    CHECK(first.ungrouped_names == std::vector<std::string>{"001.wav", "single_001.wav"});
}

TEST_CASE("sound_group_proposal members use natural filenames before directory names") {
    const auto result = propose_sound_groups(
        {"/z/stem2.wav", "/a/stem10.wav", "/m/stem1.wav",
         "/a/zeta.wav", "/z/alpha.wav"}, {});

    REQUIRE(result.groups.size() == 1);
    CHECK(result.groups.front().members == std::vector<std::string>{
        "/m/stem1.wav", "/z/stem2.wav", "/a/stem10.wav"});
    CHECK(result.ungrouped_names == std::vector<std::string>{"/z/alpha.wav", "/a/zeta.wav"});
}

namespace {
using names_t = std::vector<std::string>;

// Every group as "name: number of members", then the number of loose names.
auto summary_of(const names_t& names, std::span<const sound_group_t> existing = {}) -> names_t {
    const auto result = propose_sound_groups(names, existing);
    names_t summary;
    for (const auto& group : result.groups) summary.push_back(group.name + ": " + std::to_string(group.members.size()));
    summary.push_back(std::to_string(result.ungrouped_names.size()) + " loose");
    return summary;
}
} // namespace

// The spellings below are common in published BMS files.
TEST_CASE("sound_group_proposal reads what tells the sounds of one instrument apart") {
    struct case_t { const char* what; names_t names; const char* group; };
    const auto& [what, names, group] = GENERATE(values<case_t>({
        {"mid2bms notes", {"b_Lead 2_v100l16o5cp.wav", "b_Lead 2_v87l16-9o6c.wav", "b_Lead 2_l16_3o5gp.wav"}, "b_Lead 2: 3"},
        {"mid2bms chords", {"b_Piano_00012_gcp.wav", "b_Piano_00013_f.wav", "b_Piano_00014.wav"}, "b_Piano: 3"},
        {"pitches", {"bass_C#4.wav", "bass_Db3.wav", "bass_fs2.wav", "bass_4g#.wav", "bass_C4E4G4.wav"}, "bass: 5"},
        {"pitches after small letters", {"pianoC5-1.wav", "pianoF#3-2.wav", "pianoA4.wav"}, "piano: 3"},
        {"pitch and length", {"saw_A5_010.wav", "saw_A5_020.wav", "saw_E6_010.wav", "saw_E6_020.wav"}, "saw: 4"},
        {"take letters", {"crash_l.wav", "crash_r.wav", "crash_12b.wav"}, "crash: 3"},
        {"brackets", {"fill(14).wav", "fill (2).wav", "fill [3].wav"}, "fill: 3"},
        {"a first sound without a number", {"kick.wav", "kick2.wav", "kick3.wav"}, "kick: 3"},
        {"start and length", {"bell_045_0646.wav", "bell_046_0650.wav", "bell_047_0660.wav"}, "bell: 3"},
        {"a number for a name", {"303_001.wav", "303_002.wav"}, "303: 2"},
    }));
    INFO(what);
    CHECK(summary_of(names) == names_t{group, "0 loose"});
}

TEST_CASE("sound_group_proposal keeps numbered instruments apart when each has a series") {
    names_t names{"piano9_001.wav"};
    for (const auto* piano : {"piano1_00", "piano2_00"})
        for (auto take = 1; take <= 6; ++take) names.push_back(piano + std::to_string(take) + ".wav");
    CHECK(summary_of(names) == names_t{"piano1: 6", "piano2: 6", "1 loose"});
}

TEST_CASE("sound_group_proposal makes no series of names that are slots or pitches") {
    CHECK(summary_of({"A1.wav", "A2.wav", "0A.wav", "7F.wav", "ZZ.wav", "12.wav", "kick_1.wav", "kick_2.wav"}) == names_t{"kick: 2", "6 loose"});
    CHECK(summary_of({"C4.wav", "C5.wav", "C#4.wav", "C#5.wav"}) == names_t{"4 loose"});
    CHECK(summary_of({"v1.wav", "v2.wav", "k1.wav", "k2.wav"}) == names_t{"k: 2", "v: 2", "0 loose"});
}

TEST_CASE("sound_group_proposal joins the existing group of the same instrument only") {
    const auto groups = std::vector<sound_group_t>{{.id = sound_group_id_t{7}, .name = "Piano"}, {.id = sound_group_id_t{8}, .name = "melo4"}};
    CHECK(summary_of({"piano_C4.wav", "piano_D4.wav", "melo4_220.wav", "piano2_001.wav"}, groups) == names_t{"melo4: 1", "Piano: 2", "1 loose"});
}
