#include <wormedit/formats/bms.h>
#include <wormedit/formats/bms_writer.h>
#include "formats/bms_program_import_internal.h"
#include "../support/bms_program_fixture.h"
#include <wormedit/core/rational.h>
#include <wormedit/core/bms_program_edit.h>
#include <wormedit/core/interaction_dispatch.h>
#include <algorithm>
#include <future>
#include <map>
#include <unordered_set>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

using namespace wormedit;
using namespace wormedit::test::bms_program;
namespace {
struct comparison_t {
    bms_program_projection_t typed;
    song_document_t legacy;
};
auto compare(std::string_view source, std::vector<std::int64_t> values = {},
    std::string profile = "bme-7k-outside-scratch") -> comparison_t {
    auto input = prepared(source, profile);
    auto legacy = parse_bms_legacy_witness(bytes(source), {.lane_profile_id = profile});
    REQUIRE(legacy.value.song);
    std::vector<std::size_t> orders;
    const auto visit = [&](auto&& self, const bms_control_node_t& node) -> void {
        if (node.kind == bms_control_kind_t::random || node.kind == bms_control_kind_t::switch_block) orders.push_back(node.source_order);
        for (const auto& child : node.children) self(self, child);
    };
    visit(visit, *legacy.value.song->charts.front().bms_control_tree);
    const auto controls = selectors(input.program);
    REQUIRE(controls.size() == orders.size());
    bms_program_evaluation_t evaluation;
    bms_parse_options_t options{.lane_profile_id = profile};
    for (std::size_t index = 0; index < values.size(); ++index) if (values[index]) {
        evaluation.selections.push_back({controls[index], values[index]});
        options.branch_choices.push_back({orders[index], values[index]});
    }
    legacy = parse_bms_legacy_witness(bytes(source), options);
    REQUIRE(legacy.value.song);
    return {projected(input, evaluation), std::move(*legacy.value.song)};
}

}

TEST_CASE("Typed scoped projection matches legacy notes for every mixed control outcome", "[bms-program-projection]") {
    const auto random = GENERATE(0, 1, 2);
    const auto selection = GENERATE(0, 1, 2, 3);
    const auto nested = GENERATE(0, 1, 2);
    if (selection != 1 && nested != 0) return; // A nested choice is valid only when reachable.
    const auto result = compare(fixture("control-flow-mixed.bms"), {random, selection, nested});
    CHECK(note_keys(result.typed.song()) == note_keys(result.legacy));
    CHECK(event_keys(result.typed.song()) == event_keys(result.legacy));
}
TEST_CASE("Scoped projections validate without a second legacy control tree", "[bms-program-projection]") {
    const auto choice = GENERATE(1, 2, 3);
    auto input = prepared(scoped_source);
    const auto projection = projected(input, {.selections = {{selectors(input.program).front(), choice}}});
    CHECK_FALSE(diagnostic_queries::has_errors(validate_document(projection.song())));
    CHECK(projection.song().charts.front().active_branch_selection.empty());
    CHECK(projection.selections().size() == 1);
}
TEST_CASE("Fixed selector settings project identically to legacy including explicit overrides", "[bms-program-projection]") {
    const auto random = GENERATE(0, 1, 2, 3);
    const auto selection = GENERATE(0, 1, 2, 9);
    const auto result = compare(fixture("control-flow-fixed-values.bms"), {random, selection});
    CHECK(note_keys(result.typed.song()) == note_keys(result.legacy));
}
TEST_CASE("Typed scoped declarations geometry and cross-scope holds match legacy", "[bms-program-projection]") {
    const auto choice = GENERATE(1, 2, 3);
    const auto result = compare(scoped_source, {choice});
    CHECK(note_keys(result.typed.song()) == note_keys(result.legacy));
    CHECK(event_keys(result.typed.song()) == event_keys(result.legacy));
    CHECK(bgm_keys(result.typed.song()) == bgm_keys(result.legacy));
    CHECK(length_keys(result.typed.song().charts.front()) == length_keys(result.legacy.charts.front()));
    CHECK(result.typed.song().metadata.title == result.legacy.metadata.title);
}
TEST_CASE("Existing bounded non-control fixtures retain all playable semantics", "[bms-program-projection]") {
    const auto name = GENERATE("legacy-long-note.bml", "repeated-bgm-ratio-stop-collision.bms", "non-gameplay-roundtrip.bme");
    const auto result = compare(fixture(name));
    CHECK(note_keys(result.typed.song()) == note_keys(result.legacy));
    CHECK(event_keys(result.typed.song()) == event_keys(result.legacy));
    CHECK(bgm_keys(result.typed.song()) == bgm_keys(result.legacy));
}
TEST_CASE("SKIP inside selected nested scopes stops later cases but retains the current case remainder", "[bms-program-projection]") {
    const auto selected = GENERATE(1, 2);
    const auto result = compare("#WAV01 x.wav\n#SETSWITCH 1\n#SWITCH 2\n#CASE 1\n#RANDOM 2\n#IF 1\n#SKIP\n#00011:01\n#ENDIF\n#ENDRANDOM\n#00111:01\n#CASE 2\n#00211:01\n#ENDSW\n", {0, selected});
    CHECK(note_keys(result.typed.song()) == note_keys(result.legacy));
}
TEST_CASE("Active BGM column ranks exclude inactive earlier lines", "[bms-program-projection]") {
    const auto selected = GENERATE(1, 2);
    const auto result = compare("#WAV01 x.wav\n#RANDOM 2\n#IF 1\n#00001:0100\n#ELSE\n#00001:0001\n#ENDIF\n#ENDRANDOM\n#00001:01\n", {selected});
    CHECK(bgm_keys(result.typed.song()) == bgm_keys(result.legacy));
    CHECK(result.typed.song().charts.front().bgm_source_lanes.size() == 2);
}
TEST_CASE("Projection reports missing references and shares a missing BMP placeholder", "[bms-program-projection]") {
    const auto result = compare("#00011:01\n#00004:01\n#00107:01\n#00008:01\n");
    CHECK(note_keys(result.typed.song()) == note_keys(result.legacy));
    CHECK(event_keys(result.typed.song()) == event_keys(result.legacy));
    CHECK(result.typed.song().resources.size() == 1);
}
TEST_CASE("New Chart program order controls declarations without concatenating musical time", "[bms-program-projection]") {
    auto input = prepared("#TITLE First\n#00011:01\n#TITLE Last\n#00012:01\n");
    auto nodes = std::vector(input.program.nodes().begin(), input.program.nodes().end());
    auto& items = std::get<bms_chart_content_t>(nodes[1].value).items;
    auto first = items.to_vector();
    bms_chart_content_t last{.items = {first[2], first[3]}};
    first.resize(2);
    items = std::move(first);
    nodes.push_back({.id = branch_id_t{9000}, .value = std::move(last)});
    nodes.front().children.push_back(branch_id_t{9000});
    std::ranges::reverse(nodes.front().children);
    input.program = *bms_program_t::from(std::move(nodes));
    const auto result = projected(input);
    CHECK(result.song().metadata.title == "First");
    CHECK(result.song().charts.front().measures.size() == 1);
    CHECK(result.song().charts.front().measures.front().notes.size() == 2);
    CHECK(result.song().charts.front().measures.front().notes.front().position.row == 0);
}
TEST_CASE("A declaration in a namespace that does not exist is refused", "[bms-program-projection]") {
    auto input = prepared("#WAV01 a.wav\n#00011:01\n");
    auto nodes = std::vector(input.program.nodes().begin(), input.program.nodes().end());
    auto& items = std::get<bms_chart_content_t>(nodes.back().value).items;
    const auto declaration = std::ranges::find_if(items, [](const auto& item) {
        return std::holds_alternative<bms_resource_declaration_t>(item.value);
    });
    REQUIRE(declaration != items.end());
    items.update(declaration, [](auto& item) {
        std::get<bms_resource_declaration_t>(item.value).name_space = static_cast<bms_resource_namespace_t>(200);
    });
    input.program = *bms_program_t::from(std::move(nodes));
    CHECK_FALSE(bms_program_projection_t::from(input, {}).ok());
}
TEST_CASE("Projection is detached from original bytes and resolves typed edits", "[bms-program-projection]") {
    auto input = prepared("#BPM 120\n#00003:78\n");
    auto nodes = std::vector(input.program.nodes().begin(), input.program.nodes().end());
    auto& content = std::get<bms_chart_content_t>(nodes.back().value);
    content.items.update(content.items.find(content.items.back().id),
        [](auto& item) { std::get<bms_direct_bpm_t>(item.value).value = {200, 1}; });
    input.program = *bms_program_t::from(std::move(nodes));
    const auto result = projected(input);
    CHECK(result.song().charts.front().bpms.back().beats_per_minute == signed_rational_t{200, 1});
}
TEST_CASE("Visible objects retain stable owners across outcomes and hide stale selections", "[bms-program-projection]") {
    const auto input = prepared("#WAV01 x.wav\n#00011:01\n#RANDOM 2\n#IF 1\n#00111:01\n#ELSE\n#00211:01\n#ENDIF\n#ENDRANDOM\n");
    const auto control = selectors(input.program).front();
    const auto a = projected(input, {{{control, 1}}}), b = projected(input, {{{control, 2}}});
    const auto root = a.song().charts.front().measures.front().notes.front().id;
    const auto hidden = a.song().charts.front().measures[1].notes.front().id;
    CHECK(std::ranges::equal(a.owners(root.value), b.owners(root.value)));
    CHECK(b.owners(hidden.value).empty());
    CHECK_FALSE(b.resolve_owner(hidden.value, a.owners(hidden.value).front()));
    CHECK(a.resolve_owner(hidden.value, a.owners(hidden.value).front()));
}
TEST_CASE("Holds retain both scoped endpoint owners and the winning resource contributor", "[bms-program-projection]") {
    const auto input = prepared(scoped_source);
    const auto result = projected(input, {{{selectors(input.program).front(), 1}}});
    const auto& notes = result.song().charts.front().measures.front().notes;
    const auto hold = std::ranges::find(notes, note_kind_t::hold, &note_t::kind);
    REQUIRE(hold != notes.end());
    const auto owners = result.owners(hold->id.value);
    REQUIRE(owners.size() == 3);
    CHECK(owners[0].scope != owners[1].scope);
    CHECK(owners[0].item == hold->id);
}
TEST_CASE("Invalid duplicate and unreachable evaluation choices refuse the entire candidate", "[bms-program-projection]") {
    const auto input = prepared("#RANDOM 2\n#IF 1\n#RANDOM 2\n#IF 1\n#00011:01\n#ENDIF\n#ENDRANDOM\n#ENDIF\n#ENDRANDOM\n");
    const auto ids = selectors(input.program);
    const auto selections = GENERATE(0, 1, 2, 3);
    bms_program_evaluation_t evaluation;
    switch (selections) {
    case 0: evaluation.selections = {{branch_id_t{999999}, 1}}; break;
    case 1: evaluation.selections = {{ids[0], 3}}; break;
    case 2: evaluation.selections = {{ids[0], 1}, {ids[0], 2}}; break;
    case 3: evaluation.selections = {{ids[0], 2}, {ids[1], 1}}; break;
    }
    const auto result = bms_program_projection_t::from(input, evaluation);
    CHECK_FALSE(result.value);
    CHECK_FALSE(result.ok());
}
TEST_CASE("Projection limits refuse capped candidates without changing accepted output", "[bms-program-projection]") {
    const auto input = prepared("#BPM 120\n#WAV01 x.wav\n#00011:0101\n");
    const auto accepted = projected(input);
    const auto kind = GENERATE(0, 1, 2, 3, 4);
    bms_program_projection_limits_t limits;
    switch (kind) {
    case 0: limits.maximum_active_items = 1; break;
    case 1: limits.maximum_input_items = 1; break;
    case 2: limits.maximum_nodes = 1; break;
    case 3: limits.maximum_depth = 0; break;
    case 4: limits.maximum_resolution = 1; break;
    }
    const auto result = bms_program_projection_t::from(input, {}, limits);
    CHECK_FALSE(result.value);
    CHECK(result.diagnostics.front().code == failure_code_t::capacity_exceeded);
    CHECK(accepted.song().charts.front().measures.front().notes.size() == 2);
}
TEST_CASE("Projection bounds its warnings without refusing the chart", "[bms-program-projection]") {
    const auto input = prepared("#00011:01020304\n");
    const auto result = bms_program_projection_t::from(input, {}, {.maximum_diagnostics = 2});
    REQUIRE(result.value);
    CHECK(result.value->song().charts.front().measures.front().notes.size() == 4);
    REQUIRE(result.diagnostics.size() == 2);
    CHECK(result.diagnostics.front().message == "Undeclared WAV reference remains unbound.");
    CHECK(result.diagnostics.back().severity == diagnostic_severity_t::warning);
    CHECK(result.diagnostics.back().message == "3 more warnings are not listed.");
}
TEST_CASE("An error is reported even when warnings filled the list", "[bms-program-projection]") {
    auto input = prepared("#00011:010203\n#00051:0101\n");
    auto nodes = std::vector(input.program.nodes().begin(), input.program.nodes().end());
    auto& items = std::get<bms_chart_content_t>(nodes.back().value).items;
    items.update(items.find(items.back().id),
        [](auto& item) { std::get<bms_hold_endpoint_t>(item.value).position.fraction = {1, 0}; });
    input.program = *bms_program_t::from(std::move(nodes));
    const auto result = bms_program_projection_t::from(input, {}, {.maximum_diagnostics = 1});
    CHECK_FALSE(result.value);
    REQUIRE(result.diagnostics.size() == 1);
    CHECK(result.diagnostics.front().severity == diagnostic_severity_t::error);
    CHECK(result.diagnostics.front().code == failure_code_t::invalid_geometry);
}
TEST_CASE("An endpoint without a partner is a normal note", "[bms-program-projection]") {
    const auto input = prepared("#WAV01 a.wav\n#00051:01\n#RANDOM 2\n#IF 1\n#00151:01\n#ENDIF\n#ENDRANDOM\n");
    const bool has_partner = GENERATE(true, false);
    const auto result = bms_program_projection_t::from(input,
        {.selections = {{selectors(input.program).front(), has_partner ? 1 : 2}}});
    REQUIRE(result.value);
    const auto& note = result.value->song().charts.front().measures.front().notes.front();
    CHECK(note.sound);
    CHECK((note.kind == note_kind_t::hold) == has_partner);
    CHECK(note.end.has_value() == has_partner);
    CHECK(result.diagnostics.empty() == has_partner);
}
TEST_CASE("Invalid exact positions refuse the projection", "[bms-program-projection]") {
    const auto invalid = GENERATE(1, 2);
    auto input = prepared("#00051:0101\n");
    auto nodes = std::vector(input.program.nodes().begin(), input.program.nodes().end());
    auto& items = std::get<bms_chart_content_t>(nodes.back().value).items;
    items.update(items.begin(), [&](auto& item) {
        auto& position = std::get<bms_hold_endpoint_t>(item.value).position;
        if (invalid == 1) position.measure = measure_id_t{999999};
        if (invalid == 2) position.fraction = {1, 0};
    });
    input.program = *bms_program_t::from(std::move(nodes));
    const auto result = bms_program_projection_t::from(input);
    CHECK_FALSE(result.value);
    CHECK(result.diagnostics.front().code == failure_code_t::invalid_geometry);
}
TEST_CASE("All BMS-family lane profile fixtures project identically to legacy", "[bms-program-projection]") {
    const auto entry = GENERATE_REF(Catch::Generators::from_range(profile_fixtures));
    const auto result = compare(fixture(std::string("profiles/") + entry.first), {}, entry.second);
    CHECK(note_keys(result.typed.song()) == note_keys(result.legacy));
    CHECK(result.typed.song().charts.front().lane_layouts.front().layout.has_same_shape(result.legacy.charts.front().lane_layouts.front().layout));
}
TEST_CASE("Later scoped resources bind earlier channels and retain the chosen declaration owner", "[bms-program-projection]") {
    const auto choice = GENERATE(1, 2);
    const auto result = compare("#00011:01\n#00004:01\n#RANDOM 2\n#IF 1\n#WAV01 a.wav\n#BMP01 a.png\n#ELSE\n#WAV01 b.wav\n#BMP01 b.png\n#ENDIF\n#ENDRANDOM\n", {choice});
    CHECK(note_keys(result.typed.song()) == note_keys(result.legacy));
    CHECK(event_keys(result.typed.song()) == event_keys(result.legacy));
    const auto& note = result.typed.song().charts.front().measures.front().notes.front();
    CHECK(result.typed.owners(note.id.value).size() == 2);
}
TEST_CASE("Initial BPM declaration retains its program order against same-row channel BPM", "[bms-program-projection]") {
    const auto result = compare("#00003:78\n#BPM 180\n");
    const auto& typed = result.typed.song().charts.front().bpms;
    const auto& legacy = result.legacy.charts.front().bpms;
    REQUIRE(typed.size() == legacy.size());
    CHECK(typed.front().beats_per_minute == legacy.front().beats_per_minute);
    CHECK(typed.back().beats_per_minute == legacy.back().beats_per_minute);
}
TEST_CASE("Empty scoped bodies and common RANDOM content preserve legacy evaluation", "[bms-program-projection]") {
    const auto selected = GENERATE(0, 1, 2);
    const auto result = compare("#TITLE Empty\n#RANDOM 2\n#00011:01\n#IF 1\n#ELSE\n#ENDIF\n#ENDRANDOM\n", {selected});
    CHECK(note_keys(result.typed.song()) == note_keys(result.legacy));
    CHECK(result.typed.song().charts.front().measures.size() == 1);
}
TEST_CASE("Fixed selector settings follow global execution order across scopes", "[bms-program-projection]") {
    const auto result = compare("#SETRANDOM 1\n#RANDOM 2\n#IF 1\n#SETRANDOM 2\n#SETSWITCH 3\n#ENDIF\n#ENDRANDOM\n"
        "#RANDOM 2\n#IF 2\n#00011:01\n#ENDIF\n#ENDRANDOM\n#SWITCH 4\n#CASE 1\n#00111:01\n#DEF\n#00211:01\n#ENDSW\n");
    CHECK(note_keys(result.typed.song()) == note_keys(result.legacy));
}
TEST_CASE("Derived identities remain stable when inactive assets and events change the active subset", "[bms-program-projection]") {
    const auto input = prepared("#RANDOM 2\n#IF 1\n#00004:02\n#ELSE\n#00004:03\n#ENDIF\n#ENDRANDOM\n#00104:01\n");
    const auto control = selectors(input.program).front();
    const auto a = projected(input, {{{control, 1}}}), b = projected(input, {{{control, 2}}});
    const auto& left = a.song().charts.front();
    const auto& right = b.song().charts.front();
    CHECK(a.song().id == b.song().id);
    CHECK(left.id == right.id);
    CHECK(left.lane_layouts.front().id == right.lane_layouts.front().id);
    CHECK(left.bga_events.back().resource == right.bga_events.back().resource);
    CHECK(left.bga_events.back().id == right.bga_events.back().id);
}
TEST_CASE("Ambiguous catalog identities and missing or wrong assets refuse projection", "[bms-program-projection]") {
    auto input = prepared("#WAV01 x.wav\n#00011:01\n");
    const auto invalid = GENERATE(0, 1, 2, 3);
    if (invalid == 0) input.audio_assets.clear();
    if (invalid == 1) input.resources.push_back(input.resources.front());
    if (invalid == 2) input.resources.front().id = resource_id_t{input.measures.front().value};
    if (invalid == 3) {
        input.visual_assets.push_back({.id = input.audio_assets.front().id, .source_path = "wrong.png"});
        input.audio_assets.clear();
    }
    const auto result = bms_program_projection_t::from(input);
    CHECK_FALSE(result.value);
    CHECK(result.diagnostics.front().code == failure_code_t::invalid_data);
}

namespace {
struct projection_evidence_t {
    std::vector<std::string> notes, events, bgm;
    std::vector<resource_entry_t> resources;
    std::vector<rational_t> lengths;
    std::optional<branch_id_t> authoring;
    std::unordered_set<std::uint64_t> read_only;
    std::vector<branch_id_t> charts;
    std::vector<branch_selection_t> selections;
    std::map<std::uint64_t, std::vector<bms_program_owner_t>> owners;
    auto operator==(const projection_evidence_t&) const -> bool = default;

    static auto from(const bms_program_projection_t& projection) -> projection_evidence_t {
        const auto& chart = projection.song().charts.front();
        projection_evidence_t result{.notes = note_keys(projection.song()),
            .events = event_keys(projection.song()), .bgm = bgm_keys(projection.song()),
            .resources = projection.song().resources, .lengths = length_keys(chart),
            .authoring = chart.bms_authoring_chart, .read_only = chart.bms_authoring_read_only,
            .charts = {projection.active_charts().begin(), projection.active_charts().end()},
            .selections = {projection.selections().begin(), projection.selections().end()}};
        for (const auto& measure : chart.measures) {
            for (const auto& note : measure.notes) {
                const auto owners = projection.owners(note.id.value);
                result.owners.emplace(note.id.value, std::vector<bms_program_owner_t>{owners.begin(), owners.end()});
            }
        }
        return result;
    }
};

auto cache_owner(bms_prepared_program_t input, bms_program_evaluation_t evaluation = {})
    -> std::shared_ptr<const bms_program_document_t> {
    auto result = bms_program_document_t::from(chart_id_t{9000}, std::move(input), std::move(evaluation));
    REQUIRE(result.value);
    return std::move(*result.value);
}

void check_cached_projection(
    const attempt_t<bms_program_projection_t, bms_program_projection_diagnostics_t>& cached,
    const attempt_t<bms_program_projection_t, bms_program_projection_diagnostics_t>& cold) {
    CHECK(cached.diagnostics == cold.diagnostics);
    REQUIRE(cached.value.has_value() == cold.value.has_value());
    if (cached.value)
        CHECK(projection_evidence_t::from(*cached.value) == projection_evidence_t::from(*cold.value));
}
}

TEST_CASE("Immutable owner projection cache separates evaluation and authoring targets", "[bms-program-projection][cache]") {
    auto input = prepared(scoped_source);
    const auto selector = selectors(input.program).front();
    const auto owned = cache_owner(std::move(input), {.selections = {{selector, 1}}});
    const auto& owner = *owned;
    const auto original = owner.read_projection(owner.evaluation());
    const auto common = owner.prepared().program.target_chart(owner.prepared().program.root());
    REQUIRE(common);
    const auto choice = GENERATE(1, 2, 3);
    const auto target = GENERATE(0, 1, 2);
    const auto chart = target == 0 ? std::optional<branch_id_t>{} :
        std::optional{target == 1 ? *common : branch_id_t{UINT64_MAX}};
    const bms_program_evaluation_t evaluation{.selections = {{selector, choice}}};
    const auto cold = chart ? bms_program_projection_t::for_authoring(owner.prepared(), *chart, evaluation) :
        bms_program_projection_t::from(owner.prepared(), evaluation);
    for (int repeat = 0; repeat < 2; ++repeat) {
        const auto cached = owner.read_projection(evaluation, chart);
        CHECK(cached == owner.read_projection(evaluation, chart));
        check_cached_projection(*cached, cold);
    }
    // A retained result survives eviction by authoring, alternative and failed queries.
    check_cached_projection(*original, *owner.read_projection(owner.evaluation()));
}

TEST_CASE("Concurrent projection readers share one immutable result", "[bms-program-projection][cache]") {
    auto input = prepared(scoped_source);
    const auto selector = selectors(input.program).front();
    const bms_program_evaluation_t evaluation{.selections = {{selector, 2}}};
    const auto owner = cache_owner(std::move(input), {.selections = {{selector, 1}}});
    const auto read = [&] { return owner->read_projection(evaluation); };
    auto first = std::async(std::launch::async, read);
    auto second = std::async(std::launch::async, read);
    const auto result = read();
    CHECK(first.get() == result);
    CHECK(second.get() == result);
    REQUIRE(result->value);
    CHECK(std::ranges::equal(result->value->selections(), evaluation.selections));
}

TEST_CASE("A replacement owner cannot reuse projection settings from its predecessor", "[bms-program-projection][cache]") {
    auto input = prepared("#TITLE Initial\n#BPM 120\n#WAV01 a.wav\n#00011:01\n");
    const auto before = cache_owner(input);
    const auto original = before->read_projection({});
    input.settings.name = "Changed";
    const auto after = cache_owner(std::move(input));
    const auto updated = after->read_projection({});
    REQUIRE(original->value);
    REQUIRE(updated->value);
    CHECK(original != updated);
    CHECK(original->value->song().charts.front().metadata.name == "Initial");
    CHECK(updated->value->song().charts.front().metadata.name == "Changed");
}
namespace {
// 1/4 fits any grid; 6/7 needs a factor of 7 that the 2000-division limit cannot add to 960.
auto snapped_projection() {
    const auto input = prepared("#BPM 120\n#WAV01 x.wav\n#00011:00010000\n#00012:00000000000001\n");
    return bms_program_projection_t::from(input, {}, {.maximum_resolution = 2000, .snapped_resolution_floor = 2000});
}
}
TEST_CASE("Positions that cannot share an exact grid snap to the nearest row", "[bms-program-projection]") {
    const auto result = snapped_projection();
    REQUIRE(result.value);
    const auto& chart = result.value->song().charts.front();
    CHECK(chart.divisions_per_standard_measure == 1920);
    std::vector<std::uint64_t> rows;
    for (const auto& note : chart.measures.front().notes) rows.push_back(note.position.row);
    std::ranges::sort(rows);
    CHECK(rows == std::vector<std::uint64_t>{480, 1646});
}
TEST_CASE("Snapped positions produce one warning with their count and timing change", "[bms-program-projection]") {
    const auto result = snapped_projection();
    CHECK(result.ok());
    REQUIRE(result.diagnostics.size() == 1);
    const auto& warning = result.diagnostics.front();
    CHECK((warning.severity == diagnostic_severity_t::warning && warning.code == failure_code_t::capacity_exceeded));
    CHECK(warning.message.starts_with("1 objects"));
    CHECK(warning.message.find(" ms)") != std::string::npos);
}
TEST_CASE("A BMS whose subdivisions exceed one exact grid opens and saves untouched lines exactly", "[bms-program-projection]") {
    // 11733 and 8555 slots per measure: each is fine alone, but with 960 their
    // least common multiple passes the one-billion-division limit.
    const auto line = [](std::string_view header, std::size_t slots) {
        std::string text{header};
        for (std::size_t slot = 1; slot < slots; ++slot) text += "00";
        return text + "01\n";
    };
    const auto wide = line("#00112:", 8555);
    const auto source = "#BPM 185\n#WAV01 x.wav\n#00011:01010101\n" + line("#00111:", 11733) + wide;
    const auto parsed = parse_bms_bytes(bytes(source), {.lane_profile_id = "bme-7k-outside-scratch"});
    REQUIRE(parsed.value.song);
    CHECK(parsed.ok());
    CHECK(std::ranges::any_of(parsed.diagnostics, [](const auto& diagnostic) {
        return diagnostic.severity == diagnostic_severity_t::warning && diagnostic.message.find("snap") != std::string::npos;
    }));
    const auto written = write_bms(*parsed.value.song);
    REQUIRE(written.value);
    CHECK(written.value->find(wide.substr(0, wide.size() - 1)) != std::string::npos);
}

namespace {
auto first_note_item(const shared_blocks_t<bms_content_item_t>& items) {
    const auto item = std::ranges::find_if(items, [](const auto& value) {
        return std::holds_alternative<bms_note_content_t>(value.value);
    });
    REQUIRE(item != items.end());
    return item;
}

auto move_first_note(document_history_t& history, std::size_t measure, rational_t fraction)
    -> document_command_result_t {
    const auto& owner = *history.document.prepared_bms_programs.front();
    const auto target = bms_program_edit_target_t::from(history.document, owner.difficulty());
    REQUIRE(target);
    const auto& items = std::get<bms_chart_content_t>(owner.prepared().program.find(target->chart)->value).items;
    const auto item = first_note_item(items);
    auto moved = std::get<bms_note_content_t>(item->value);
    moved.position = {.measure = owner.prepared().measures.at(measure), .fraction = fraction};
    document_command_transaction_t transaction(history);
    const auto staged = transaction.stage(bms_program_content_edit_batch_t{.target = *target,
        .edits = {bms_program_content_update_t{.owner = {.scope = target->scope, .chart = target->chart,
            .item = item->id}, .value = moved}}, .label = "Move note"});
    return transaction.finish_execution(staged);
}

void check_playback_and_authoring(const bms_program_document_t& owner) {
    const auto& input = owner.prepared();
    const auto target = input.program.target_chart(input.program.root());
    REQUIRE(target);
    const auto playback = owner.read_current_projection();
    const auto authoring = owner.read_current_projection(*target);
    const auto cold = bms_program_projection_t::from(input);
    const auto cold_authoring = bms_program_projection_t::for_authoring(input, *target);
    check_cached_projection(*playback, cold);
    check_cached_projection(*authoring, cold_authoring);
    REQUIRE(playback->value);
    REQUIRE(authoring->value);
    CHECK(playback->value->song().charts == cold.value->song().charts);
    CHECK(authoring->value->song().charts == cold_authoring.value->song().charts);
}

auto move_history(std::string_view text) -> document_history_t {
    auto input = prepared(text);
    input.source.unchanged_since_import = true;
    return document_history_t::from(song_document_t{.id = song_id_t{9001},
        .prepared_bms_programs = {cache_owner(std::move(input))}});
}
void check_move_buffers(const bms_program_document_t& original, const bms_program_document_t& updated) {
    CHECK(updated.shares_note_move_base(original));
    const auto& before = original.read_chart()->measures;
    const auto& after = updated.read_chart()->measures;
    CHECK(before[0].notes.front().position.row == 0);
    CHECK_FALSE(before[0].notes.shares_buffer(after[0].notes));
    CHECK(before[2].notes.shares_buffer(after[2].notes));
    CHECK(before[2].bgm_events.shares_buffer(after[2].bgm_events));
}

auto hold_input(bool paired) -> bms_prepared_program_t {
    auto input = prepared("#BPM 120\n#WAV01 a.wav\n#00051:0101\n");
    if (!paired) {
        // The importer converts a lone endpoint to a tap. Remove the tail after import.
        auto nodes = std::vector(input.program.nodes().begin(), input.program.nodes().end());
        auto& items = std::get<bms_chart_content_t>(nodes.back().value).items;
        REQUIRE(std::holds_alternative<bms_hold_endpoint_t>(items.back().value));
        items.erase(items.back().id);
        input.program = *bms_program_t::from(std::move(nodes));
    }
    return input;
}

constexpr auto move_source = "#BPM 120\n#WAV01 a.wav\n#00011:01\n#00111:01\n#00212:01\n#00201:01\n";

auto owner_with_unknown_note_layer() -> std::shared_ptr<const bms_program_document_t> {
    auto input = prepared(move_source);
    auto nodes = std::vector(input.program.nodes().begin(), input.program.nodes().end());
    auto& items = std::get<bms_chart_content_t>(nodes.back().value).items;
    items.update(first_note_item(items), [](auto& item) {
        std::get<bms_note_content_t>(item.value).attributes.semantic_layers.push_back(layer_id_t{42});
    });
    input.program = *bms_program_t::from(std::move(nodes));
    return cache_owner(std::move(input));
}
}

TEST_CASE("A flat BMS move shares untouched measures and keeps program order through Undo",
          "[bms-program-projection][cache]") {
    auto history = move_history(move_source);
    const auto original = history.document.prepared_bms_programs.front();
    const auto destination = GENERATE(0U, 1U);
    REQUIRE(move_first_note(history, destination, {1, 2}).applied);
    const auto updated = history.document.prepared_bms_programs.front();
    check_playback_and_authoring(*updated);
    check_move_buffers(*original, *updated);
    CHECK_FALSE(updated->prepared().source.unchanged_since_import);
    REQUIRE(undo_document_command(history));
    CHECK(history.document.prepared_bms_programs.front() == original);
    REQUIRE(redo_document_command(history));
    CHECK(history.document.prepared_bms_programs.front() == updated);
}

TEST_CASE("Flat BMS moves rebuild a grid that grows and shrinks", "[bms-program-projection][cache]") {
    auto history = move_history(move_source);
    const auto owner = history.document.prepared_bms_programs.front();
    const auto base = owner->read_chart()->divisions_per_standard_measure;
    REQUIRE(move_first_note(history, 0, {1, 7}).applied);
    const auto promoted = history.document.prepared_bms_programs.front();
    CHECK_FALSE(promoted->shares_note_move_base(*owner));
    CHECK(promoted->read_chart()->divisions_per_standard_measure > base);
    check_playback_and_authoring(*promoted);
    REQUIRE(move_first_note(history, 0, {1, 2}).applied);
    const auto restored = history.document.prepared_bms_programs.front();
    CHECK(restored->read_chart()->divisions_per_standard_measure == base);
    check_playback_and_authoring(*restored);
}

namespace {
auto tap_run(bool blocked) -> document_history_t {
    std::string taps;
    for (int row = 0; row < 120; ++row) taps += "01";
    const auto last = blocked ? "#00311:" + std::string(238, '0') + "01\n" : "";
    return move_history("#BPM 120\n#WAV01 a.wav\n#00152:0101\n#00011:" + taps +
        "\n#00111:" + taps + "\n#00211:" + taps + "\n#00312:01\n#00412:01\n" + last);
}

auto drag_tap_run(document_history_t& history) -> editor_interaction_result_t {
    const auto& chart = *history.document.prepared_bms_programs.front()->read_chart();
    const auto& first = chart.measures.front().notes.front();
    std::vector<object_id_t> ids;
    for (const auto& measure : chart.measures)
        for (const auto& note : measure.notes)
            if (note.lane == first.lane && ids.size() < 360) ids.push_back(note.id);
    REQUIRE(ids.size() == 360);
    std::ranges::reverse(ids);
    auto state = editor_interaction_state_t{.chart = chart.id, .active_lane = first.lane, .cursor = first.position,
        .supported_snap_denominators = {4}, .active_snap_denominator = 4};
    state.set_selected_notes(ids);
    REQUIRE(dispatch_editor_action(history, state, begin_note_move_gesture_action_t{first.id}).accepted);
    return dispatch_editor_action(history, state, update_note_move_gesture_action_t{
        .reference_position = {chart.measures[1].id, 0}, .reference_lane = first.lane,
        .operation = proposal_operation_t::apply});
}

void check_tap_run(const bms_program_document_t& original, const bms_program_document_t& updated) {
    CHECK(updated.shares_note_move_base(original));
    check_playback_and_authoring(updated);
    const auto& measures = updated.read_chart()->measures;
    CHECK(measures[0].notes.empty());
    CHECK(measures[1].notes.size() == 121);
    CHECK(measures[2].notes.size() == 120);
    CHECK(measures[3].notes.size() == 121);
    CHECK(measures[4].notes.shares_buffer(original.read_chart()->measures[4].notes));
}
} // namespace

TEST_CASE("A multi-measure BMS drag shares playback and preserves tap and hold order",
          "[bms-program-projection][cache][note-move]") {
    auto history = tap_run(false);
    const auto original = history.document.prepared_bms_programs.front();
    REQUIRE(drag_tap_run(history).accepted);
    const auto updated = history.document.prepared_bms_programs.front();
    check_tap_run(*original, *updated);
    REQUIRE(undo_document_command(history));
    CHECK(history.document.prepared_bms_programs.front() == original);
    REQUIRE(redo_document_command(history));
    CHECK(history.document.prepared_bms_programs.front() == updated);
}

TEST_CASE("A collision at the end of a large tap drag rejects the whole move",
          "[bms-program-projection][cache][note-move]") {
    auto history = tap_run(true);
    const auto original = history.document.prepared_bms_programs.front();
    CHECK_FALSE(drag_tap_run(history).accepted);
    CHECK(history.document.prepared_bms_programs.front() == original);
    CHECK(history.undo.empty());
}

TEST_CASE("BMS projection reuse depends on the final value of a repeatedly edited tap",
          "[bms-program-projection][cache]") {
    auto history = move_history(move_source);
    const auto original = history.document.prepared_bms_programs.front();
    const auto& input = original->prepared();
    const auto target = bms_program_edit_target_t::from(history.document, original->difficulty());
    REQUIRE(target);
    const auto item = first_note_item(std::get<bms_chart_content_t>(input.program.find(target->chart)->value).items);
    const bms_program_owner_t owner{target->scope, target->chart, item->id};
    auto tap = std::get<bms_note_content_t>(item->value);
    bms_program_content_edit_batch_t batch{.target = *target, .label = "Move tap twice"};
    tap.position = {input.measures[1], {0, 1}}; // This intermediate position is occupied.
    batch.edits.push_back(bms_program_content_update_t{.owner = owner, .value = tap});
    tap.position = {input.measures[2], {1, 2}};
    const auto change_sound = GENERATE(false, true);
    if (change_sound) tap.wav.reset();
    batch.edits.push_back(bms_program_content_update_t{.owner = owner, .value = tap});
    document_command_transaction_t transaction(history);
    REQUIRE(transaction.finish_execution(transaction.stage(batch)).applied);
    const auto updated = history.document.prepared_bms_programs.front();
    CHECK(updated->shares_note_move_base(*original) == !change_sound);
    check_playback_and_authoring(*updated);
}

TEST_CASE("A flat BMS move recomputes existing errors at the moved note's new location",
          "[bms-program-projection][cache]") {
    const auto owner = owner_with_unknown_note_layer();
    auto history = document_history_t::from(song_document_t{.id = song_id_t{9001}, .prepared_bms_programs = {owner}});
    const auto& previous = owner->read_song_diagnostics();
    REQUIRE(previous.size() == 1);
    const auto rejected = move_first_note(history, 1, {1, 2});
    CHECK_FALSE(rejected.applied);
    REQUIRE_FALSE(rejected.diagnostics.empty());
    CHECK(rejected.diagnostics.front().code == diagnostic_code_t::invalid_id);
    CHECK(rejected.diagnostics.front().object == previous.front().object);
    CHECK(rejected.diagnostics.front().message != previous.front().message);
}

TEST_CASE("Flat BMS moves cannot collide with a tap or a hold from an untouched measure",
          "[bms-program-projection][cache]") {
    const auto hold = GENERATE(false, true);
    auto history = move_history(hold ? "#BPM 120\n#WAV01 a.wav\n#00111:01\n#00051:0001\n#00251:01\n" : move_source);
    const auto original = history.document.prepared_bms_programs.front();
    check_playback_and_authoring(*original);
    const auto rejected = move_first_note(history, hold ? 2 : 1, {0, 1});
    CHECK_FALSE(rejected.applied);
    REQUIRE_FALSE(rejected.diagnostics.empty());
    CHECK(rejected.diagnostics.front().code == diagnostic_code_t::collision);
    CHECK(history.document.prepared_bms_programs.front() == original);
    CHECK(history.undo.empty());
}

TEST_CASE("Flat authoring shares playback unless a hold needs a read-only marker",
          "[bms-program-projection][cache]") {
    const auto paired = GENERATE(false, true);
    const auto input = hold_input(paired);
    const auto owner = cache_owner(input);
    const auto target = input.program.target_chart(input.program.root());
    REQUIRE(target);
    check_playback_and_authoring(*owner);
    const auto& playback = owner->read_chart()->measures.front().notes;
    const auto* view = owner->read_authoring_chart(*target);
    REQUIRE(view);
    const auto& visible = view->measures.front().notes;
    REQUIRE(visible.size() == 1);
    CHECK(playback.shares_buffer(visible) == paired);
    CHECK(view->is_bms_authoring_read_only(visible.front().id) == !paired);
}
