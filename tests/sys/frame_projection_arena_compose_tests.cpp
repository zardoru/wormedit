#include "frame_projection_arena_fixture.h"
#include "sys/app/frame_timing.h"
#include "sys/project/workspace_view.h"
#include "sys/resources/catalog_view.h"
#include "ui/frontend/audio_slices_view.h"
#include "ui/frontend/compose_sounds_view.h"
#include <wormedit/persistence/recovery_controller.h>
#include <catch2/catch_test_macros.hpp>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <variant>

using namespace wormedit::sys;
using namespace wormedit::test::frame_arena;

namespace {
auto compose_output_group_document() -> wormedit::song_document_t {
    wormedit::song_document_t document;
    document.output_groups.push_back({.name = "Excluded chart output",
        .charts = {wormedit::chart_id_t{2}}, .relative_output_path = "ignored/chart.bms"});
    document.output_groups.push_back({.name = "Independently owned Compose output group",
        .charts = {wormedit::chart_id_t{1}}, .relative_output_path = "exports/chart.bms"});
    return document;
}

auto project_compose_output_groups(const wormedit::song_document_t& document) -> frontend_workspace_view_t {
    wormedit::workspace_view_t model;
    model.active_tab = wormedit::workspace_tab_t::compose;
    model.tab_view = wormedit::workspace_compose_view_t{.chart = wormedit::chart_id_t{1}};
    return frontend_workspace_view_t::from(model, document, "ready", {}, false);
}

void check_compose_output_group(const wormedit::ui::compose_output_group_view_t& group) {
    check_frame_storage(group.document_index == 1);
    check_frame_storage(std::strcmp(group.name.c_str(), "Independently owned Compose output group") == 0);
    check_frame_storage(std::strcmp(group.relative_output_path.c_str(), "exports/chart.bms") == 0);
    check_frame_storage(std::strcmp(group.relative_asset_directory.c_str(),
                                    "exports/chart.bms/assets") == 0);
}
} // namespace

TEST_CASE("Compose output group retains source-independent moves and chart filtering",
          "[sys][frame-arena][compose-output-group]") {
    auto document = compose_output_group_document();
    auto frame = project_compose_output_groups(document);
    document.output_groups.clear();
    auto moved = std::move(frame);

    REQUIRE(moved.view.compose.output_groups.size() == 1);

    check_compose_output_group(moved.view.compose.output_groups[0]);
    check_frame_storage(moved.view.compose.output_groups.front().name == "Independently owned Compose output group");
}

TEST_CASE("Compose output group retains count limits and existing path display semantics",
          "[sys][frame-arena][compose-output-group]") {
    auto document = compose_output_group_document();
    const auto selected = document.output_groups[1];
    document.output_groups.resize(32 + 1, selected);
    document.output_groups.insert(document.output_groups.begin() + 2, document.output_groups.front());
    auto exact = project_compose_output_groups(document);
    check_frame_storage(exact.view.compose.output_groups.size() == 32);

    check_frame_storage(exact.view.compose.output_groups[32 - 1].document_index == 32 + 1);
    document.output_groups.push_back(selected);
    auto truncated = project_compose_output_groups(document);
    check_frame_storage(truncated.view.compose.output_groups.size() == 33);

    document.output_groups.resize(2);
    document.output_groups[1].relative_output_path = "/absolute/chart.bms";
    auto absolute = project_compose_output_groups(document);
    REQUIRE(absolute.view.compose.output_groups.size() == 1);
    check_frame_storage(std::strcmp(absolute.view.compose.output_groups[0].relative_output_path.c_str(),
                                   "/absolute/chart.bms") == 0);
    check_frame_storage(absolute.view.compose.output_groups[0].relative_asset_directory[0] == '\0');
    document.output_groups[1].charts = {wormedit::chart_id_t{2}};
    auto unmatched = project_compose_output_groups(document);
    check_frame_storage(unmatched.view.compose.output_groups.size() == 0);

    document.output_groups.clear();
    auto empty = project_compose_output_groups(document);
    check_frame_storage(empty.view.compose.output_groups.size() == 0);

}

TEST_CASE("Compose output groups retain long names",
          "[sys][frame-arena][compose-output-group]") {
    auto document = compose_output_group_document();
    auto second = document.output_groups[1];
    second.name.assign(4096, 'x');
    document.output_groups.push_back(std::move(second));
    const auto frame = project_compose_output_groups(document);
    REQUIRE(frame.view.compose.output_groups.size() == 2);
    check_compose_output_group(frame.view.compose.output_groups[0]);
    check_frame_storage(frame.view.compose.output_groups[1].name == std::string(4096, 'x'));
}

TEST_CASE("Compose output group keeps stable storage across repeated projections",
          "[sys][frame-arena][compose-output-group]") {
    const auto document = compose_output_group_document();
    (void)project_compose_output_groups(document);
    const auto before = frame_heap_allocation_snapshot();
    (void)project_compose_output_groups(document);
    const auto allocations = frame_heap_allocation_snapshot().count - before.count;
    bool stable = true;
    bool consistent = true;
    for (int iteration = 0; iteration < 3; ++iteration) {
        const auto start = frame_heap_allocation_snapshot();
        const auto frame = project_compose_output_groups(document);
        const auto finish = frame_heap_allocation_snapshot();
        stable = stable && frame.view.compose.output_groups.size() == 1;
        consistent = consistent && finish.count - start.count == allocations;
    }
    INFO("Output group allocations per projection: " << allocations);
    check_frame_storage(stable);
    check_frame_storage(consistent);
}

TEST_CASE("Compose output group projection refreshes changed document text",
          "[sys][frame-arena][compose-output-group]") {
    auto document = compose_output_group_document();
    {
        auto frame = project_compose_output_groups(document);
        auto moved = std::move(frame);

        REQUIRE(moved.view.compose.output_groups.size() == 1);
        check_compose_output_group(moved.view.compose.output_groups[0]);
    }
    document.output_groups[1].name = "Updated second frame group";
    auto current = project_compose_output_groups(document);
    REQUIRE(current.view.compose.output_groups.size() == 1);
    check_frame_storage(std::strcmp(current.view.compose.output_groups[0].name.c_str(),
                                   "Updated second frame group") == 0);

}

namespace {
auto compose_resource_document(std::size_t count) -> wormedit::song_document_t {
    wormedit::song_document_t document;
    for (std::size_t index = 0; index < count; ++index) {
        const auto id = index + 1;
        document.audio_assets.push_back({.id = wormedit::asset_id_t{id},
            .source_path = std::string(80, 'p') + "/" + std::string(80, 'f') + ".wav"});
        document.resources.push_back({.id = wormedit::resource_id_t{id},
            .name = std::string(80, 'n') + std::to_string(id),
            .asset = wormedit::asset_id_t{id},
            .roles = {wormedit::resource_role_t::sample, wormedit::resource_role_t::bgm},
            .target_identities = {{.family = wormedit::format_family_t::bms,
                .identifier = "01", .namespace_name = "WAV"}}});
    }
    return document;
}

auto project_resource_rows(const wormedit::song_document_t& document,
                           wormedit::ui::keysound_dock_request_t request = {}) -> frontend_workspace_view_t {
    wormedit::workspace_view_t model;
    model.active_tab = wormedit::workspace_tab_t::compose;
    model.tab_view = wormedit::workspace_compose_view_t{.chart = wormedit::chart_id_t{1}};
    model.transport.audio_asset = wormedit::asset_id_t{1};
    model.selected_visual_asset = wormedit::asset_id_t{7};
    return frontend_workspace_view_t::from(model, document, "ready", {}, false,
                             dock_sort_t::natural_name, request);
}
} // namespace

TEST_CASE("Compose resource owns complete rows after source mutation and move",
          "[sys][frame-arena][compose-resource]") {
    auto document = compose_resource_document(2);
    document.resources.push_back({.id = wormedit::resource_id_t{9},
        .roles = {wormedit::resource_role_t::preview}});
    auto frame = project_resource_rows(document);
    REQUIRE(frame.view.compose.resources.size() == 2);
    check_frame_storage(frame.view.compose.resource_total_count == 2);
    document.resources.clear();
    document.audio_assets.clear();
    auto moved = std::move(frame);

    const auto& row = moved.view.compose.resources[0];
    check_frame_storage(row.resource_id.value == 1 && row.asset_id.value == 1);
    check_frame_storage(row.audio_asset && row.selected_audio_asset && !row.missing);
    check_frame_storage(row.roles == (WORM_UI_COMPOSE_RESOURCE_ROLE_SAMPLE | WORM_UI_COMPOSE_RESOURCE_ROLE_BGM));
    check_frame_storage(std::strcmp(row.target_index.c_str(), "#WAV01") == 0);
    check_frame_storage(std::strlen(row.name.c_str()) == 81);
    check_frame_storage(std::strlen(row.source_name.c_str()) == 84);
}

TEST_CASE("Compose resource preserves fallback labels visual flags and missing assets",
          "[sys][frame-arena][compose-resource]") {
    wormedit::song_document_t document;
    document.visual_assets.push_back({.id = wormedit::asset_id_t{7},
        .kind = wormedit::asset_kind_t::image, .source_path = "images/banner.png"});
    document.resources.push_back({.id = wormedit::resource_id_t{17},
        .asset = wormedit::asset_id_t{7}, .roles = {wormedit::resource_role_t::bga}});
    document.resources.push_back({.id = wormedit::resource_id_t{18},
        .asset = wormedit::asset_id_t{8}, .roles = {wormedit::resource_role_t::sample}});
    auto frame = project_resource_rows(document);
    REQUIRE(frame.view.compose.resources.size() == 2);
    const auto& visual = frame.view.compose.resources[0];
    check_frame_storage(visual.image_asset && visual.selected_visual_asset && !visual.audio_asset && !visual.missing);
    check_frame_storage(std::strcmp(visual.target_index.c_str(), "#17") == 0);
    check_frame_storage(std::strcmp(visual.name.c_str(), "Resource 17") == 0);
    check_frame_storage(std::strcmp(visual.source_name.c_str(), "banner.png") == 0);
    const auto& missing = frame.view.compose.resources[1];
    check_frame_storage(missing.missing && !missing.image_asset && !missing.audio_asset);
    check_frame_storage(std::strcmp(missing.source_name.c_str(), "") == 0);
}

TEST_CASE("Compose resource empty catalogs do not report truncation",
          "[sys][frame-arena][compose-resource]") {
    wormedit::song_document_t document;
    auto empty = project_resource_rows(document);
    check_frame_storage(empty.view.compose.resources.size() == 0);
    check_frame_storage(empty.view.compose.resource_total_count == 0);
    document.resources.push_back({.id = wormedit::resource_id_t{9},
        .roles = {wormedit::resource_role_t::preview}});
    auto hidden = project_resource_rows(document);
    check_frame_storage(hidden.view.compose.resources.size() == 0);
    check_frame_storage(hidden.view.compose.resource_total_count == 0);
}

TEST_CASE("Compose resource projection refreshes changed resource and asset names",
          "[sys][frame-arena][compose-resource]") {
    auto document = compose_resource_document(1);
    {
        auto first = project_resource_rows(document);
        auto moved = std::move(first);

        REQUIRE(moved.view.compose.resources.size() == 1);
        check_frame_storage(std::strlen(moved.view.compose.resources[0].name.c_str()) == 81);
    }
    document.resources[0].name = "Updated second frame resource label";
    document.audio_assets[0].source_path = "new/path/updated.wav";
    auto second = project_resource_rows(document);
    REQUIRE(second.view.compose.resources.size() == 1);
    check_frame_storage(std::strcmp(second.view.compose.resources[0].name.c_str(),
        "Updated second frame resource label") == 0);
    check_frame_storage(std::strcmp(second.view.compose.resources[0].source_name.c_str(),
        "updated.wav") == 0);
}

namespace {
auto branch_arena_model(std::size_t count = 3) -> wormedit::workspace_view_t {
    wormedit::workspace_view_t model;
    model.active_tab = wormedit::workspace_tab_t::compose;
    wormedit::workspace_compose_view_t tab{.chart = wormedit::chart_id_t{1}};
    auto shared = std::make_shared<wormedit::workspace_bms_branch_outline_view_t>();
    tab.shared_bms_branch_outline = shared;
    auto& outline = *shared;
    outline.available = true;
    for (std::size_t index = 0; index < count; ++index) {
        outline.rows.push_back({.depth = index, .source_order = index == 0
            ? std::optional<std::size_t>{} : std::optional<std::size_t>{index + 7},
            .active = index % 2 == 0, .selected = index == 1,
            .display_text = std::string(128, char('a' + index % 26)),
            .display_text_truncated = index == 2});
        outline.choices.push_back({.id = wormedit::branch_id_t{index + 11},
            .kind = index % 2 == 0 ? wormedit::bms_control_kind_t::random
                                  : wormedit::bms_control_kind_t::switch_block,
            .source_order = index == 0 ? std::optional<std::size_t>{}
                                      : std::optional<std::size_t>{index + 30},
            .active = index % 2 == 0, .editable = index != 2,
            .selected_value = index == 0 ? std::optional<std::int64_t>{}
                                        : std::optional<std::int64_t>{-7},
            .previous_value = -9, .next_value = index == 2
                ? std::optional<std::int64_t>{} : std::optional<std::int64_t>{-3},
            .can_clear = index == 1});
    }
    outline.diagnostics.push_back({.message = std::string(128, 'd')});
    outline.diagnostics.push_back({.message = std::string(128, 'e')});
    model.tab_view = std::move(tab);
    return model;
}

auto project_branch_arena(const wormedit::workspace_view_t& model)
    -> frontend_workspace_view_t {
    return frontend_workspace_view_t::from(model, {}, "ready", {}, false);
}

auto branch_outline(wormedit::workspace_view_t& model)
    -> wormedit::workspace_bms_branch_outline_view_t& {
    // branch_arena_model creates the outline non-const, so tests may edit it in place.
    return const_cast<wormedit::workspace_bms_branch_outline_view_t&>(
        std::get<wormedit::workspace_compose_view_t>(model.tab_view).bms_branch_outline());
}

void check_branch_choice(const wormedit::ui::compose_branch_choice_view_t& view,
                         const wormedit::workspace_bms_branch_choice_t& source) {
    check_frame_storage(view.branch_id.value == source.id.value);
    check_frame_storage(view.kind == (source.kind == wormedit::bms_control_kind_t::switch_block
        ? WORM_UI_COMPOSE_BRANCH_SWITCH : WORM_UI_COMPOSE_BRANCH_RANDOM));
    check_frame_storage(view.has_source_order == source.source_order.has_value());
    check_frame_storage(view.source_order == source.source_order.value_or(0));
    check_frame_storage(view.active == source.active && view.editable == source.editable);
    check_frame_storage(view.has_selected_value == source.selected_value.has_value());
    check_frame_storage(view.selected_value == source.selected_value.value_or(0));
    check_frame_storage(view.has_previous_value == source.previous_value.has_value());
    check_frame_storage(view.previous_value == source.previous_value.value_or(0));
    check_frame_storage(view.has_next_value == source.next_value.has_value());
    check_frame_storage(view.next_value == source.next_value.value_or(0));
    check_frame_storage(view.can_clear == source.can_clear);
}

void check_branch_row(const wormedit::ui::compose_branch_row_view_t& view,
                      const wormedit::workspace_bms_branch_row_t& source) {
    REQUIRE(!view.display_text.empty());
    check_frame_storage(std::strcmp(view.display_text.c_str(), source.display_text.c_str()) == 0);
    check_frame_storage(view.depth == source.depth && view.active == source.active && view.selected == source.selected);
    check_frame_storage(view.has_source_order == source.source_order.has_value());
    check_frame_storage(view.source_order == source.source_order.value_or(0));
    check_frame_storage(view.display_text_truncated == source.display_text_truncated);
}

void check_branch_prefix(const wormedit::ui::compose_view_t& view,
                         const wormedit::workspace_bms_branch_outline_view_t& source) {
    for (std::size_t index = 0; index < view.branch_rows.size(); ++index)
        check_branch_row(view.branch_rows[index], source.rows[index]);
    for (std::size_t index = 0; index < view.branch_choices.size(); ++index)
        check_branch_choice(view.branch_choices[index], source.choices[index]);
    for (std::size_t index = 0; index < view.branch_diagnostics.size(); ++index) {
        REQUIRE(!view.branch_diagnostics[index].empty());
        check_frame_storage(std::strcmp(view.branch_diagnostics[index].c_str(), source.diagnostics[index].message.c_str()) == 0);
    }
}
} // namespace

TEST_CASE("Compose branch preserves source values independently through move", "[sys][frame-arena][compose-branch]") {
    auto model = branch_arena_model();
    const auto expected = branch_outline(model);
    auto frame = project_branch_arena(model);
    REQUIRE(frame.view.compose.branch_rows.size() == 3);
    REQUIRE(frame.view.compose.branch_choices.size() == 3);
    REQUIRE(frame.view.compose.branch_diagnostics.size() == 2);
    check_frame_storage(frame.view.compose.branch_outline_available);
    branch_outline(model).rows[0].display_text.assign(256, 'x');
    branch_outline(model).diagnostics[0].message.assign(256, 'y');
    auto moved = std::move(frame);

    check_branch_prefix(moved.view.compose, expected);
    check_frame_storage(!moved.view.compose.branch_rows_truncated && !moved.view.compose.branch_choices_truncated);
    check_frame_storage(!moved.view.compose.branch_diagnostics_truncated && !moved.view.compose.branch_display_text_truncated);
}

TEST_CASE("Compose branch projection refreshes changed rows and diagnostics", "[sys][frame-arena][compose-branch]") {
    auto model = branch_arena_model();
    auto& outline = branch_outline(model);
    outline.rows[0].display_text = "updated row";
    outline.diagnostics[0].message = "updated diagnostic";
    const auto next = project_branch_arena(model);
    check_branch_prefix(next.view.compose, outline);
}

TEST_CASE("Compose branch caps retain document order and existing truncation flags", "[sys][frame-arena][compose-branch]") {
    auto model = branch_arena_model(97);
    auto& outline = branch_outline(model);
    outline.display_text_truncated = true;
    outline.diagnostics.resize(5, {.message = "extra diagnostic"});
    const auto frame = project_branch_arena(model);
    REQUIRE(frame.view.compose.branch_rows.size() == 97);
    REQUIRE(frame.view.compose.branch_choices.size() == 97);
    REQUIRE(frame.view.compose.branch_diagnostics.size() == 5);
    check_branch_prefix(frame.view.compose, outline);
    check_frame_storage(!frame.view.compose.branch_rows_truncated && !frame.view.compose.branch_choices_truncated);
    check_frame_storage(frame.view.compose.branch_display_text_truncated && !frame.view.compose.branch_diagnostics_truncated);
    check_frame_storage(outline.rows.size() == 97 && outline.choices.size() == 97 && outline.diagnostics.size() == 5);
}

TEST_CASE("Compose empty branch outlines preserve availability and source flags", "[sys][frame-arena][compose-branch]") {
    auto model = branch_arena_model(0);
    auto& outline = branch_outline(model);
    outline.diagnostics.clear();
    for (const bool marked : {false, true}) {
        outline.available = marked;
        outline.rows_truncated = marked; outline.choices_truncated = marked;
        outline.display_text_truncated = marked; outline.diagnostics_truncated = marked;
        const auto frame = project_branch_arena(model);
        const auto& view = frame.view.compose;
        check_frame_storage(view.branch_rows.size() == 0 && view.branch_choices.size() == 0 && view.branch_diagnostics.size() == 0);
        check_frame_storage(view.branch_rows.empty() && view.branch_choices.empty());
        check_frame_storage(view.branch_outline_available == marked && view.branch_rows_truncated == marked);
        check_frame_storage(view.branch_choices_truncated == marked && view.branch_display_text_truncated == marked && view.branch_diagnostics_truncated == marked);
    }
}

TEST_CASE("Warmed Compose branch refill preserves rows without allocating", "[sys][frame-arena][compose-branch]") {
    const auto model = branch_arena_model();
    const wormedit::song_document_t document;
    const std::string status = "ready";
    frontend_workspace_view_t frame{};
    auto refill = [&] { frame.refill(model, document, status, {}, false); };
    refill();
    const auto before = frame_heap_allocation_snapshot();
    refill();
    const auto remaining = frame_heap_allocation_snapshot().count - before.count;
    bool stable = true;
    for (int iteration = 0; iteration < 3; ++iteration) {
        const auto start = frame_heap_allocation_snapshot();
        refill();
        stable = stable && frame_heap_allocation_snapshot().count - start.count == remaining &&
            frame.view.compose.branch_rows.size() == 3 && frame.view.compose.branch_choices.size() == 3 &&
            frame.view.compose.branch_diagnostics.size() == 2 && !frame.view.compose.branch_rows_truncated;
    }
    INFO("Remaining actual flatten allocations=" << remaining);
    check_frame_storage(stable);
    check_frame_storage(remaining == 0);
}

TEST_CASE("Compose sound group choices retain names and stable resource membership",
          "[sys][frame-arena][sound-group]") {
    auto document = compose_resource_document(2);
    document.charts.push_back({.id = wormedit::chart_id_t{1}});
    document.sound_groups.push_back({.id = wormedit::sound_group_id_t{9}, .name = "Piano"});
    document.resources.front().sound_group = wormedit::sound_group_id_t{9};
    auto frame = project_resource_rows(document);
    REQUIRE(frame.view.compose.sounds->compose_sound_groups.size() == 1);
    REQUIRE(frame.view.compose.sounds->keysounds.size() == 2);
    document.sound_groups.front().name = "Changed";
    document.resources.front().sound_group.reset();
    auto moved = std::move(frame);
    check_frame_storage(moved.view.compose.sounds->compose_sound_groups[0].group_id.value == 9);
    check_frame_storage(std::strcmp(moved.view.compose.sounds->compose_sound_groups[0].name.c_str(), "Piano") == 0);
    const auto& rows = moved.view.compose.sounds->keysounds;
    const auto grouped = rows[0].resource_id.value == 1 ? 0 : 1;
    check_frame_storage(rows[grouped].sound_group_id.value == 9);
    check_frame_storage(rows[1 - grouped].sound_group_id.value == 0);
    const auto current = project_resource_rows(document);
    check_frame_storage(current.view.compose.sounds->keysounds[grouped].sound_group_id.value == 0 &&
        current.view.compose.sounds->compose_sound_groups[0].name == "Changed");
}

TEST_CASE("Windowed sound sections retain labels and complete selection orders",
          "[sys][frame-arena][sound-group][sound-filter]") {
    auto document = compose_resource_document(5);
    document.charts.push_back({.id = wormedit::chart_id_t{1}});
    document.sound_groups = {{.id = wormedit::sound_group_id_t{9}, .name = "Piano"},
                             {.id = wormedit::sound_group_id_t{10}, .name = "Percussion"}};
    for (std::size_t index = 0; index < document.resources.size(); ++index) {
        auto& resource = document.resources[index];
        resource.name = "Sample " + std::to_string(index + 1);
        resource.target_identities.front().identifier = "0" + std::to_string(index + 1);
        if (index < 4)
            resource.sound_group = wormedit::sound_group_id_t{index < 2 ? 9U : 10U};
    }
    std::array<std::uint64_t, 1> collapsed{9}, selected{1};
    wormedit::ui::keysound_dock_request_t request{};
    for (const auto id : collapsed) request.collapsed_group_ids.push_back(wormedit::sound_group_id_t{id});
    for (const auto id : selected) request.selected_resource_ids.push_back(wormedit::resource_id_t{id});
    request.primary_resource_id = wormedit::resource_id_t{4};
    request.automatic_first_row = 2;
    request.automatic_row_limit = 3;
    auto frame = project_resource_rows(document, request);
    REQUIRE(frame.view.compose.sounds->keysound_display_rows.size() == 3);
    REQUIRE(frame.view.compose.sounds->keysounds.size() == 1);
    REQUIRE(frame.view.compose.sounds->keysound_selection_rows.size() == 1);
    document.sound_groups.clear();
    document.resources.clear();
    collapsed[0] = 0;
    selected[0] = 0;
    const auto retained = std::move(frame);
    const auto& sounds = *retained.view.compose.sounds;
    check_frame_storage(sounds.keysound_section_projection_available);
    check_frame_storage(sounds.keysound_display_total_count == 6);
    check_frame_storage(sounds.keysound_display_first_row == 2);
    check_frame_storage(sounds.keysound_primary_display_index_valid);
    check_frame_storage(sounds.keysound_primary_display_index == 2);
    check_frame_storage(sounds.keysound_display_rows[0].kind == WORM_UI_COMPOSE_KEYSOUND_SOUND_ROW);
    check_frame_storage(sounds.keysound_display_rows[0].resource_id.value == 4);
    check_frame_storage(sounds.keysound_display_rows[1].group_id.value == 9);
    check_frame_storage(std::strcmp(sounds.keysound_display_rows[1].group_name.c_str(), "Piano") == 0);
    check_frame_storage(!sounds.keysound_display_rows[1].expanded);
    check_frame_storage(sounds.keysound_display_rows[1].group_sound_count == 2);
    check_frame_storage(std::strcmp(sounds.keysound_display_rows[2].group_name.c_str(), "Ungrouped") == 0);
    check_frame_storage(std::strcmp(sounds.keysounds[0].name.c_str(), "Sample 4") == 0);
    check_frame_storage(sounds.keysound_selected_rows.size() == 0);
    const auto& selection = sounds.keysound_selection_rows.front();
    check_frame_storage(selection.resource_id.value == 1 && selection.group_id.value == 9 && selection.slot == "01");
    check_frame_storage(sounds.keysound_all_resource_ids.size() == 5);
    check_frame_storage(sounds.keysound_advance_rows.size() == 5);
    check_frame_storage(sounds.keysound_advance_rows[0].resource_id.value == 3);
    check_frame_storage(sounds.keysound_advance_rows[2].resource_id.value == 1);
    check_frame_storage(sounds.keysound_listed_resource_ids.size() == 3);
    check_frame_storage(sounds.keysound_listed_resource_ids[0] == 3);
    check_frame_storage(sounds.keysound_listed_resource_ids[2] == 5);
}

TEST_CASE("Audio sound rows reuse query and text storage until the document changes",
          "[sys][audio][steady-state]") {
    auto document = compose_resource_document(1);
    document.resources[0].name.assign(80, 'n');
    document.resources[0].tags = {std::string(80, 't')};
    wormedit::workspace_view_t model;
    model.active_tab = wormedit::workspace_tab_t::audio_slices;
    model.tab_view = wormedit::workspace_audio_slices_view_t{};
    const std::string status = "ready";
    frontend_workspace_view_t frame{};
    frame.refill(model, document, status, {}, false);
    check_frame_storage(!frame.view.audio_slices->sound_rows.empty());
    const auto before = frame_heap_allocation_snapshot();
    frame.refill(model, document, status, {}, false);
    const auto after = frame_heap_allocation_snapshot();
    check_frame_storage(after.count == before.count);
    check_frame_storage(frame.view.audio_slices->sound_rows[0].name == document.resources[0].name);
    document.resources[0].name = "Changed";
    ++document.revision;
    frame.refill(model, document, status, {}, false);
    check_frame_storage(frame.view.audio_slices->sound_rows[0].name == "Changed");
    document.resources[0].name = "Reopened";
    ++frame.query_session_generation;
    frame.refill(model, document, status, {}, false);
    check_frame_storage(frame.view.audio_slices->sound_rows[0].name == "Reopened");
}

TEST_CASE("Sound usage rows and labels remain owned after source changes and move",
          "[sys][frame-arena][sound-usage]") {
    auto document = compose_resource_document(1);
    document.id = wormedit::song_id_t{8};
    document.revision = 11;
    wormedit::chart_document_t chart;
    chart.id = wormedit::chart_id_t{12};
    chart.metadata.name = "Difficulty";
    chart.measures.push_back({.id = wormedit::measure_id_t{50}});
    chart.measures.front().notes.push_back({.id = wormedit::object_id_t{60},
        .position = {wormedit::measure_id_t{50}, 120}, .sound = wormedit::resource_id_t{1}});
    document.charts.push_back(chart);
    wormedit::workspace_view_t model;
    model.active_tab = wormedit::workspace_tab_t::audio_slices;
    model.tab_view = wormedit::workspace_audio_slices_view_t{};
    auto frame = frontend_workspace_view_t::from(model, document, "ready", {}, false, dock_sort_t::natural_name, {}, {.selected_project_id = wormedit::song_id_t{8}, .selected_resource_id = wormedit::resource_id_t{1}, .find_uses_open = true});
    REQUIRE(frame.view.audio_slices->usage_rows.size() == 1);
    document.charts.front().metadata.name = "Changed";
    document.charts.front().measures.clear();
    auto moved = std::move(frame);

    const auto& view = *moved.view.audio_slices;
    check_frame_storage(view.usage_valid);
    check_frame_storage(view.usage_song_id == wormedit::song_id_t{8} && view.usage_document_revision == 11);
    check_frame_storage(view.usage_total_count == 1 && !view.usage_rows_truncated);
    check_frame_storage(view.usage_rows[0].object_id == wormedit::object_id_t{60});
    check_frame_storage(std::strcmp(view.usage_rows[0].chart_label.c_str(), "Difficulty") == 0);
    check_frame_storage(std::strcmp(view.usage_rows[0].position_label.c_str(), "Measure 1, row 120") == 0);
}

namespace {
auto bookmark_arena_document() -> wormedit::song_document_t {
    using namespace wormedit;
    chart_document_t chart{.id = chart_id_t{2}, .divisions_per_standard_measure = 960,
        .measures = {{.id = measure_id_t{10}, .definition = {{1, 1}, meter_t{4, 4}}}},
        .bpms = {{.id = object_id_t{50}, .position = {measure_id_t{10}, 0}, .beats_per_minute = {120, 1}}}};
    chart.bookmarks.push_back({.id = object_id_t{101}, .label = "Original name",
        .anchor = marker_anchor_t::beat, .position = local_position_t{measure_id_t{10}, 240}});
    return {.id = song_id_t{1}, .revision = 7, .charts = {std::move(chart)}};
}

auto project_bookmark_arena(const wormedit::song_document_t& document)
    -> frontend_workspace_view_t {
    wormedit::workspace_view_t model;
    model.active_tab = wormedit::workspace_tab_t::compose;
    model.tab_view = wormedit::workspace_compose_view_t{.chart = wormedit::chart_id_t{2}};
    return frontend_workspace_view_t::from(model, document, "ready", {}, false,
        dock_sort_t::natural_name, {}, {}, {.first_row = 0, .row_limit = 12, .open = true});
}
} // namespace

TEST_CASE("Bookmark chooser rows and text survive document mutation and projection move",
          "[sys][frame-arena][bookmark]") {
    auto document = bookmark_arena_document();
    auto frame = project_bookmark_arena(document);
    REQUIRE(frame.view.compose.bookmark_chooser.rows.size() == 1);
    document.charts.clear();
    auto moved = std::move(frame);

    const auto& view = moved.view.compose.bookmark_chooser;
    check_frame_storage(view.project_id.value == 1);
    check_frame_storage(view.chart_id.value == 2);
    check_frame_storage(view.document_revision == 7);
    check_frame_storage(view.total_count == 1);
    check_frame_storage(view.rows[0].bookmark_id.value == 101);
    check_frame_storage(std::strcmp(view.rows[0].name.c_str(), "Original name") == 0);
    check_frame_storage(std::strstr(view.rows[0].display_label.c_str(), "Original name") != nullptr);
}

TEST_CASE("Go to sound frame searches beyond dock filters and owns moved display labels",
          "[sys][frame-arena][sound-picker]") {
    auto document = compose_resource_document(300);
    document.charts.push_back({.id = wormedit::chart_id_t{1}});
    document.resources.back().name = "Super Snare Roll";
    wormedit::ui::keysound_dock_request_t request{};
    request.sound_picker_open = true;
    request.sound_picker_query = "SSR";
    request.automatic_search = "no dock matches";
    request.automatic_first_row = 100;
    request.automatic_row_limit = 1;
    auto frame = project_resource_rows(document, request);
    check_frame_storage(frame.view.compose.sounds->keysounds.size() == 0);
    check_frame_storage(frame.view.compose.sound_picker.ready);
    check_frame_storage(frame.view.compose.sound_picker.total_count == 1);
    REQUIRE(frame.view.compose.sound_picker.rows.size() == 1);
    check_frame_storage(frame.view.compose.sound_picker.rows[0].resource_id.value == 300);
    document.resources.clear();
    auto moved = std::move(frame);

    check_frame_storage(std::strstr(moved.view.compose.sound_picker.rows[0].label.c_str(), "Super Snare Roll") != nullptr);
    request.sound_picker_open = false;
    auto closed = project_resource_rows(document, request);
    check_frame_storage(!closed.view.compose.sound_picker.ready);
    check_frame_storage(closed.view.compose.sound_picker.rows.size() == 0);
    request.sound_picker_open = true;
    const std::string query(96, 'x');
    request.sound_picker_query = query;
    const auto bounded = project_resource_rows(document, request);
    check_frame_storage(bounded.view.compose.sound_picker.ready);
    check_frame_storage(bounded.view.compose.sound_picker.query.size() == 95);
}

TEST_CASE("Project export catalog includes groups outside the selected Compose difficulty", "[sys][frame-arena][output-groups]") {
    auto document = compose_output_group_document();
    wormedit::workspace_view_t model;
    model.active_tab = wormedit::workspace_tab_t::setup;
    auto frame = frontend_workspace_view_t::from(model, document, "ready", {}, false);
    REQUIRE(frame.view.compose.output_groups.size() == document.output_groups.size());
    check_frame_storage(frame.view.compose.output_groups[0].document_index == 0);
    check_frame_storage(frame.view.compose.output_groups[1].document_index == 1);

}

TEST_CASE("Compose sound families retain populated row storage without warmed allocations",
          "[sys][compose-resource][sound-group][sound-picker][steady-state]") {
    auto document = compose_resource_document(129);
    document.id = wormedit::song_id_t{4};
    document.revision = 7;
    document.charts.push_back({.id = wormedit::chart_id_t{1},
        .source_family = wormedit::format_family_t::bms});
    document.sound_groups.push_back({.id = wormedit::sound_group_id_t{9},
                                    .name = std::string(80, 'g')});
    document.resources.front().sound_group = wormedit::sound_group_id_t{9};
    document.charts.front().semantic_layers.push_back({.id = wormedit::layer_id_t{3},
                                                      .name = std::string(80, 'l')});
    wormedit::workspace_view_t model;
    model.active_tab = wormedit::workspace_tab_t::compose;
    model.tab_view = wormedit::workspace_compose_view_t{.chart = wormedit::chart_id_t{1}};
    wormedit::ui::keysound_dock_request_t request{.sound_picker_open = true,
        .include_ungrouped = true, .automatic_row_limit = 64};
    compose_resource_catalog_cache_t resources;
    keysound_list_cache_t keysounds;
    frontend_workspace_view_t frame;
    const std::string status = "ready";
    auto refill = [&] {
        frame.refill(model, document, status, {}, false,
            dock_sort_t::natural_name, request, {}, {}, &keysounds, {}, &resources);
    };
    refill();
    REQUIRE(frame.view.compose.resources.size() == 129);
    check_frame_storage(frame.view.compose.resources.back().resource_id == wormedit::resource_id_t{129});
    REQUIRE_FALSE(frame.view.compose.sounds->keysounds.empty());
    REQUIRE_FALSE(frame.view.compose.sounds->keysound_display_rows.empty());
    REQUIRE(frame.view.compose.sound_picker.rows.size() == 20);
    const auto* rows = frame.view.compose.resources.data();
    const auto before = frame_heap_allocation_snapshot();
    refill();
    const auto after = frame_heap_allocation_snapshot();
    check_frame_storage(after.count == before.count);
    check_frame_storage(after.bytes == before.bytes);
    check_frame_storage(frame.view.compose.resources.data() == rows);
    document.resources.front().name = "Reopened resource";
    document.sound_groups.front().name = "Reopened group";
    ++frame.query_session_generation;
    refill();
    check_frame_storage(frame.view.compose.resources.front().name == "Reopened resource");
    check_frame_storage(frame.view.compose.sounds->compose_sound_groups.front().name == "Reopened group");
    request.slots_mode = true;
    request.row_limit = 64;
    refill();
    REQUIRE(frame.view.compose.sounds->sound_slots.size() == 64);
    const auto slots_before = frame_heap_allocation_snapshot();
    refill();
    const auto slots_after = frame_heap_allocation_snapshot();
    check_frame_storage(slots_after.count == slots_before.count);
    check_frame_storage(slots_after.bytes == slots_before.bytes);
}

TEST_CASE("Remaining workspace Compose rows retain allocations and refresh request identity",
          "[sys][compose-remaining][allocation]") {
    auto document = bookmark_arena_document();
    auto model = branch_arena_model();
    std::get<wormedit::workspace_compose_view_t>(model.tab_view).chart = wormedit::chart_id_t{2};
    document.output_groups.push_back({.name = std::string(100, 'g'),
        .charts = {wormedit::chart_id_t{2}}, .relative_output_path = "exports/a-long-output-directory/chart.bms"});
    wormedit::ui::bookmark_chooser_request_t request{.row_limit = 12, .open = true};
    frontend_workspace_view_t frame;
    keysound_list_cache_t keysounds;
    compose_resource_catalog_cache_t resources;
    const auto refill = [&] {
        frame.refill(model, document, "ready", {}, false, dock_sort_t::natural_name,
            {}, {}, request, &keysounds, {}, &resources);
    };
    refill();
    const auto before = frame_heap_allocation_snapshot();
    refill();
    const auto after = frame_heap_allocation_snapshot();
    check_frame_storage(after.count == before.count && after.bytes == before.bytes);
    check_frame_storage(frame.view.compose.branch_rows.size() == 3);
    check_frame_storage(frame.view.compose.output_groups.size() == 1);
    check_frame_storage(frame.view.compose.bookmark_chooser.rows.size() == 1);
    document.charts.front().bookmarks.front().label = "Updated bookmark";
    ++document.revision;
    refill();
    check_frame_storage(frame.view.compose.bookmark_chooser.rows.front().name == "Updated bookmark");
    std::snprintf(request.query, sizeof(request.query), "no matching bookmark");
    refill();
    check_frame_storage(frame.view.compose.bookmark_chooser.rows.empty());
}
