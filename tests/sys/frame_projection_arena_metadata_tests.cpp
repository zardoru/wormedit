#include "frame_projection_arena_fixture.h"
#include "sys/app/frame_timing.h"
#include "sys/metadata/metadata_view.h"
#include "sys/project/workspace_view.h"
#include "ui/frontend/compose_requests.h"
#include "ui/frontend/metadata_edit.h"
#include "ui/frontend/metadata_view.h"
#include "ui/frontend/request_stamp.h"
#include <wormedit/core/lane_profiles.h>
#include <wormedit/persistence/recovery_controller.h>
#include <catch2/catch_test_macros.hpp>
#include <cstring>
#include <filesystem>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

using namespace wormedit::sys;
using namespace wormedit::test::frame_arena;

namespace {
auto metadata_arena_model(std::size_t tags = 2) -> wormedit::workspace_view_t {
    wormedit::workspace_view_t model;
    model.active_tab = wormedit::workspace_tab_t::metadata;
    wormedit::workspace_metadata_view_t tab;
    tab.title = "Title";
    tab.artist = "Artist";
    tab.search_tags.assign(tags, "tag");
    tab.selected_difficulty = wormedit::workspace_chart_option_t{
        .id = wormedit::chart_id_t{1}, .difficulty_name = "Hard"};
    tab.format_fields.push_back({.chart_scoped = true,
        .family = wormedit::format_family_t::bms, .first_group_for_family = true,
        .group_index = 2, .field_index = 3, .group_field_count = 4,
        .name = "field-name", .value = "field-value", .source_order = 17});
    model.tab_view = std::move(tab);
    return model;
}

auto project_metadata_arena(const wormedit::workspace_view_t& model,
                            const wormedit::song_document_t& document) -> frontend_workspace_view_t {
    return frontend_workspace_view_t::from(model, document, "ready", {}, false);
}

void check_metadata_fields(const wormedit::ui::metadata_format_field_view_t& field) {
    check_frame_storage(field.chart_scoped);
    check_frame_storage(field.family == wormedit::format_family_t::bms);
    check_frame_storage(field.first_group_for_family);
    check_frame_storage(field.group_index == 2);
    check_frame_storage(field.field_index == 3);
    check_frame_storage(field.group_field_count == 4);
    check_frame_storage(std::strcmp(field.name.c_str(), "field-name") == 0);
    check_frame_storage(std::strcmp(field.value.c_str(), "field-value") == 0);
    check_frame_storage(field.name.size() == 10);
    check_frame_storage(field.value.size() == 11);
    check_frame_storage(field.has_source_order && field.source_order == 17);
}
} // namespace

TEST_CASE("Metadata own source text and preserve field and target identities",
          "[sys][frame-arena][metadata]") {
    auto model = metadata_arena_model();
    const auto document = metadata_arena_document();
    auto frame = project_metadata_arena(model, document);
    auto& tab = std::get<wormedit::workspace_metadata_view_t>(model.tab_view);
    tab.search_tags[0].assign(100, 'x');
    tab.format_fields[0].name.assign(100, 'n');
    tab.format_fields[0].value.assign(100, 'v');
    auto moved = std::move(frame);

    const auto& view = *moved.view.metadata;
    REQUIRE(view.search_tags_editable);
    REQUIRE(view.search_tags.size() == 2);
    check_frame_storage(std::strcmp(view.search_tags[0].c_str(), "tag") == 0);
    check_frame_storage(view.search_tags[0].size() == 3);
    REQUIRE(view.format_fields.size() == 1);
    check_metadata_fields(view.format_fields[0]);
    REQUIRE(view.format_targets.size() == 14);
    check_frame_storage(view.format_targets[1].family == wormedit::format_family_t::bms);
    check_frame_storage(view.format_targets[1].group_exists);
    check_frame_storage(!view.format_targets[1].chart_scoped);
    check_frame_storage(view.format_targets[11].group_exists);
    check_frame_storage(view.format_targets[11].chart_scoped);
}

TEST_CASE("Metadata tags retain exact count and byte rejection boundaries",
          "[sys][frame-arena][metadata]") {
    const auto document = metadata_arena_document();
    auto model = metadata_arena_model(wormedit::default_metadata_edit_limits.maximum_search_tags);
    auto accepted = project_metadata_arena(model, document);
    check_frame_storage(accepted.view.metadata->search_tags_editable);
    check_frame_storage(accepted.view.metadata->search_tags.size() == wormedit::default_metadata_edit_limits.maximum_search_tags);
    auto& tab = std::get<wormedit::workspace_metadata_view_t>(model.tab_view);
    tab.search_tags.push_back("overflow");
    auto rejected_count = project_metadata_arena(model, document);
    check_frame_storage(!rejected_count.view.metadata->search_tags_editable);
    check_frame_storage(!rejected_count.view.metadata->song_fields_editable);
    check_frame_storage(rejected_count.view.metadata->search_tags.size() == wormedit::default_metadata_edit_limits.maximum_search_tags + 1);
    tab.search_tags = {std::string(wormedit::default_metadata_edit_limits.maximum_search_tag_bytes, 'a')};
    auto accepted_bytes = project_metadata_arena(model, document);
    check_frame_storage(accepted_bytes.view.metadata->search_tags_editable);
    check_frame_storage(accepted_bytes.view.metadata->search_tags[0].size() == wormedit::default_metadata_edit_limits.maximum_search_tag_bytes);
    tab.search_tags.front().push_back('a');
    auto rejected_bytes = project_metadata_arena(model, document);
    check_frame_storage(!rejected_bytes.view.metadata->search_tags_editable);

}

TEST_CASE("Metadata keeps fields with long values in order",
          "[sys][frame-arena][metadata]") {
    auto model = metadata_arena_model();
    const auto document = metadata_arena_document();
    auto rejected = project_metadata_arena(model, document);
    check_frame_storage(rejected.view.metadata->search_tags_editable);

    check_frame_storage(rejected.view.metadata->format_fields.size() == 1);
    check_frame_storage(rejected.view.metadata->selected_chart_source_family ==
        wormedit::format_family_t::bms);
    auto& tab = std::get<wormedit::workspace_metadata_view_t>(model.tab_view);
    tab.search_tags.clear();
    auto second = tab.format_fields.front();
    second.value.assign(1024, 'v');
    tab.format_fields.push_back(std::move(second));
    auto prefix = project_metadata_arena(model, document);
    REQUIRE(prefix.view.metadata->format_fields.size() == 2);
    check_frame_storage(prefix.view.metadata->format_field_total_count == 2);

    check_metadata_fields(prefix.view.metadata->format_fields[0]);
}

TEST_CASE("Metadata fields include rows beyond the former storage cap",
          "[sys][frame-arena][metadata]") {
    auto model = metadata_arena_model();
    const auto document = metadata_arena_document();
    auto& tab = std::get<wormedit::workspace_metadata_view_t>(model.tab_view);
    tab.format_fields.resize(128U, tab.format_fields.front());
    auto accepted = project_metadata_arena(model, document);

    check_frame_storage(accepted.view.metadata->format_fields.size() == 128U);
    tab.format_fields.push_back(tab.format_fields.front());
    auto capped = project_metadata_arena(model, document);

    check_frame_storage(capped.view.metadata->format_fields.size() == 129U);
    check_frame_storage(capped.view.metadata->format_field_total_count == 128U + 1);
    check_metadata_fields(capped.view.metadata->format_fields[128U - 1]);
}

TEST_CASE("Metadata owned strings retain capacity across warmed refills",
          "[sys][metadata][steady-state]") {
    auto model = metadata_arena_model();
    auto& tab = std::get<wormedit::workspace_metadata_view_t>(model.tab_view);
    tab.title.assign(80, 't');
    tab.search_tags[0].assign(300, 's');
    tab.format_fields[0].name.assign(80, 'n');
    tab.format_fields[0].value.assign(300, 'v');
    const auto document = metadata_arena_document();
    const std::string status = "ready";
    frontend_workspace_view_t frame{};
    frame.refill(model, document, status, {}, false);
    const auto* tag = frame.view.metadata->search_tags[0].data();
    const auto* value = frame.view.metadata->format_fields[0].value.data();
    const auto before = frame_heap_allocation_snapshot();
    frame.refill(model, document, status, {}, false);
    const auto after = frame_heap_allocation_snapshot();
    check_frame_storage(after.count == before.count);
    check_frame_storage(frame.view.metadata->search_tags[0] == tab.search_tags[0]);
    check_frame_storage(frame.view.metadata->search_tags[0].data() == tag);
    check_frame_storage(frame.view.metadata->format_fields[0].value.data() == value);
}

TEST_CASE("Dense Metadata projection preserves tags and allocation count",
          "[sys][frame-arena][metadata]") {
    const auto document = metadata_arena_document();
    const auto smaller = metadata_arena_model(1000);
    const auto dense = metadata_arena_model(wormedit::default_metadata_edit_limits.maximum_search_tags);
    auto project = [&](const auto& model) { return project_metadata_arena(model, document); };
    (void)project(dense);
    const auto before_small = frame_heap_allocation_snapshot();
    (void)project(smaller);
    const auto small_count = frame_heap_allocation_snapshot().count - before_small.count;
    (void)project(dense);
    bool exact = true;
    bool allocation_count_independent = true;
    for (int iteration = 0; iteration < 3; ++iteration) {
        const auto before = frame_heap_allocation_snapshot();
        const auto frame = project(dense);
        const auto after = frame_heap_allocation_snapshot();
        exact = exact && frame.view.metadata->search_tags_editable &&
            frame.view.metadata->search_tags.size() == wormedit::default_metadata_edit_limits.maximum_search_tags;
        allocation_count_independent = allocation_count_independent && after.count - before.count == small_count;
    }
    check_frame_storage(exact);
    check_frame_storage(allocation_count_independent);
    INFO("Metadata allocation count per projection: " << small_count);
}

namespace {
struct metadata_text_fixture_t {
    wormedit::document_history_t history;
    wormedit::workspace_controller_t workspace;
    metadata_drop_state_t drop;
    runtime::metadata_asset_t runtime;
    std::filesystem::path base = "/tmp/metadata-arena-project-directory";
    metadata_text_fixture_t() {
        history.document.id = wormedit::song_id_t{1};
        history.document.charts.push_back({.id = wormedit::chart_id_t{1}});
        history.document.audio_assets.push_back({.id = wormedit::asset_id_t{7},
            .source_path = "audio/a-long-selected-music-source.wav"});
        history.document.output_groups.push_back({.name = "Long retained output group name",
            .charts = {wormedit::chart_id_t{1}}, .relative_output_path = "exports/chart.bms"});
        workspace.active_tab = wormedit::workspace_tab_t::metadata;
        workspace.selected_chart = wormedit::chart_id_t{1};
        workspace.transport.audio_asset = wormedit::asset_id_t{7};
        drop.project_id = history.document.id.value;
        drop.chart_id = 1;
        drop.music_revision = history.document.revision;
        drop.music_path = "/tmp/a-long-dropped-audio-source.wav";
        drop.output_path = "exports/a-long-dropped-output.bms";
    }
    auto project() -> frontend_workspace_view_t {
        frontend_workspace_view_t frame{};
        frame.view.metadata->visible = true;
        frame.view.metadata->chart_id = wormedit::chart_id_t{1};
        populate_metadata_view_projection(frame, history, workspace, base, drop, runtime);
        return frame;
    }
    void start_preview() {
        const wormedit::ui::request_stamp_t stamp{
            .chart_id = wormedit::chart_id_t{1}, .document_revision = history.document.revision};
        const wormedit::ui::compose_resource_request_t resource{
            .asset_id = wormedit::asset_id_t{8}, .import_path = "/tmp/arena-copy-preview-source.wav"};
        const auto status = runtime.start_copy_preview({.inspect_import = true}, resource, stamp,
                                                       history, workspace, base);
        INFO(status);
        REQUIRE(runtime.copy_preview_key());
    }
};

void check_metadata_text(const wormedit::ui::metadata_view_t& view) {
    check_frame_storage(std::strcmp(view.project_directory.c_str(), "/tmp/metadata-arena-project-directory") == 0);
    check_frame_storage(std::strcmp(view.selected_music_source.c_str(), "audio/a-long-selected-music-source.wav") == 0);
    check_frame_storage(std::strcmp(view.dropped_music_path.c_str(), "/tmp/a-long-dropped-audio-source.wav") == 0);
    check_frame_storage(std::strcmp(view.dropped_output_relative_path.c_str(), "exports/a-long-dropped-output.bms") == 0);
    check_frame_storage(view.selected_music_asset_id == wormedit::asset_id_t{7});
    REQUIRE(!view.output_groups.empty());
    check_frame_storage(std::strcmp(view.output_groups[0].name.c_str(), "Long retained output group name") == 0);
    check_frame_storage(std::strcmp(view.output_groups[0].relative_output_path.c_str(), "exports/chart.bms") == 0);
    check_frame_storage(std::strcmp(view.output_groups[0].relative_asset_directory.c_str(),
                                    "exports/chart.bms/assets") == 0);
    check_frame_storage(view.output_groups[0].document_index == 0);
}
} // namespace

TEST_CASE("Metadata frame text and output groups survive source mutation and projection moves",
          "[sys][frame-arena][metadata-text]") {
    frontend_workspace_view_t retained;
    {
        metadata_text_fixture_t fixture;
        fixture.start_preview();
        retained = fixture.project();
        fixture.drop.clear_paths();
        fixture.history.document.audio_assets.clear();
        fixture.history.document.output_groups.clear();
        fixture.runtime.clear_copy_preview_key();
    }
    auto moved = std::move(retained);

    check_metadata_text(*moved.view.metadata);
    check_frame_storage(std::strcmp(moved.view.metadata->copy_preview_text.c_str(),
        "Inspecting destination bytes in the background...") == 0);
    check_frame_storage(std::strcmp(moved.view.metadata->copy_preview_source.c_str(),
        "/tmp/arena-copy-preview-source.wav") == 0);
}

TEST_CASE("Metadata owns preview text and preserves output group paths",
          "[sys][frame-arena][metadata-text]") {
    metadata_text_fixture_t fixture;
    fixture.start_preview();
    auto failed = fixture.project();
    check_frame_storage(!failed.view.metadata->project_directory.empty());
    check_frame_storage(!failed.view.metadata->selected_music_source.empty());
    check_frame_storage(!failed.view.metadata->copy_preview_source.empty());
    check_frame_storage(failed.view.metadata->output_groups.size() == 1);
    const auto diagnostic = failed.view.metadata->copy_preview_text;
    REQUIRE(!diagnostic.empty());
    check_frame_storage(std::strcmp(diagnostic.c_str(),
        "Inspecting destination bytes in the background...") == 0);
    fixture.runtime.clear_copy_preview_key();
    auto second = fixture.history.document.output_groups.front();
    second.name.assign(4096, 'x');
    fixture.history.document.output_groups.push_back(std::move(second));
    auto prefix = fixture.project();
    check_metadata_text(*prefix.view.metadata);
}

TEST_CASE("Metadata output groups retain selected chart filtering beyond the former capacity",
          "[sys][frame-arena][metadata-text]") {
    metadata_text_fixture_t fixture;
    auto& groups = fixture.history.document.output_groups;
    groups.resize(32, groups.front());
    groups.front().charts = {wormedit::chart_id_t{2}};
    auto accepted = fixture.project();
    check_frame_storage(accepted.view.metadata->output_groups.size() == 32 - 1);
    check_frame_storage(accepted.view.metadata->output_groups[0].document_index == 1);
    groups.push_back(groups.back());
    auto exact = fixture.project();
    check_frame_storage(exact.view.metadata->output_groups.size() == 32);
    groups.push_back(groups.back());
    auto truncated = fixture.project();
    check_frame_storage(truncated.view.metadata->output_groups.size() == 32 + 1);
}

TEST_CASE("Metadata frame text keeps stable warmed storage across repeated projections",
          "[sys][frame-arena][metadata-text]") {
    metadata_text_fixture_t fixture;
    (void)fixture.project();
    const auto before = frame_heap_allocation_snapshot();
    (void)fixture.project();
    const auto allocations = frame_heap_allocation_snapshot().count - before.count;
    bool stable = true;
    bool consistent = true;
    for (int iteration = 0; iteration < 3; ++iteration) {
        const auto start = frame_heap_allocation_snapshot();
        const auto frame = fixture.project();
        const auto finish = frame_heap_allocation_snapshot();
        stable = stable && frame.view.metadata->output_groups.size() == 1;
        consistent = consistent && finish.count - start.count == allocations;
    }
    check_frame_storage(stable);
    check_frame_storage(consistent);
    INFO("Filesystem generic formatting still allocates " << allocations << " per projection");
}

namespace {
struct metadata_supplemental_fixture_t : metadata_text_fixture_t {
    frontend_workspace_view_t frame{};
    metadata_supplemental_fixture_t() {
        base = std::filesystem::path{"/tmp"} / std::string(180, 'p');
        history.document.audio_assets.front().source_path = std::string(180, 'm') + ".wav";
        history.document.output_groups.front().relative_output_path = std::string(180, 'o') + ".bms";
        auto& chart = history.document.charts.front();
        const auto profile = wormedit::make_bms_7k_profile();
        chart.source_family = wormedit::format_family_t::bms;
        chart.lane_layouts.push_back({.id = wormedit::object_id_t{10}, .layout = profile.layout});
        chart.input_profile = profile.input;
        std::vector<wormedit::channel_map_replacement_t> replacements;
        for (const auto& lane : profile.layout.lanes)
            replacements.push_back({lane.id, lane.bms_channels});
        drop.channel_map_preview = wormedit::channel_map_proposal_t::propose(history.document,
            history.document.revision, chart.id, chart.lane_layouts.front().id, replacements);
        drop.lane_profile_preview = wormedit::lane_migration_proposal_t::propose(history.document,
            history.document.revision, chart.id, profile);
        REQUIRE(drop.channel_map_preview->value);
        REQUIRE(drop.lane_profile_preview->value);
        start_preview();
    }
    void refill() {
        frame.reset();
        frame.view.metadata->visible = true;
        frame.view.metadata->has_chart = true;
        frame.view.metadata->chart_id = wormedit::chart_id_t{1};
        populate_metadata_view_projection(frame, history, workspace, base, drop, runtime);
    }
    void check_warmed_refill() {
        const auto before = frame_heap_allocation_snapshot();
        refill();
        const auto after = frame_heap_allocation_snapshot();
        check_frame_storage(after.count == before.count);
        check_frame_storage(after.bytes == before.bytes);
    }
    void check_populated() const {
        const auto& metadata = *frame.view.metadata;
        check_frame_storage(metadata.project_directory == base.generic_string());
        check_frame_storage(metadata.selected_music_source ==
                            history.document.audio_assets.front().source_path.generic_string());
        check_frame_storage(metadata.output_groups.size() == 1);
        check_frame_storage(!metadata.copy_preview_source.empty());
        check_frame_storage(metadata.channel_map_preview_present);
        check_frame_storage(metadata.lane_profile_preview_present);
        check_frame_storage(metadata.lane_profile_choices.size() > 1);
        check_frame_storage(!metadata.channel_map_preview_message.empty());
        check_frame_storage(!metadata.lane_profile_preview_message.empty());
    }
};
} // namespace

TEST_CASE("Populated supplemental metadata reuses warmed paths previews and profile catalog",
          "[sys][frame-arena][metadata-text][allocation]") {
    metadata_supplemental_fixture_t fixture;
    fixture.refill();
    fixture.refill();
    fixture.check_warmed_refill();
    fixture.check_populated();
    check_frame_storage(fixture.frame.view.metadata->channel_map_preview_valid);
    check_frame_storage(fixture.frame.view.metadata->lane_profile_preview_valid);
    check_frame_storage(fixture.frame.view.metadata->channel_map_preview_affected_note_count == 0);
    check_frame_storage(fixture.frame.view.metadata->channel_map_preview_conflict_count == 0);
    check_frame_storage(fixture.frame.view.metadata->lane_profile_mapped_note_count == 0);
    check_frame_storage(fixture.frame.view.metadata->lane_profile_dropped_note_count == 0);
    check_frame_storage(fixture.frame.view.metadata->lane_profile_collision_count == 0);
    check_frame_storage(fixture.frame.metadata_projection_cache.lane_targets.build_count() == 1);
    check_frame_storage(fixture.frame.metadata_projection_cache.channel_summary.build_count() == 1);
}

TEST_CASE("Supplemental metadata caches invalidate changed paths previews and reopened charts",
          "[sys][frame-arena][metadata-text]") {
    metadata_supplemental_fixture_t fixture;
    fixture.refill();
    fixture.base /= "changed";
    fixture.history.document.audio_assets.front().source_path = std::string(190, 'n') + ".wav";
    auto& group = fixture.history.document.output_groups.front();
    group.relative_output_path = "different/changed.bms";
    const auto stamp = wormedit::chart_stamp_t{
        .document = wormedit::document_stamp_t::from(fixture.history.document),
        .chart = wormedit::chart_id_t{1}};
    fixture.drop.channel_map_preview = wormedit::channel_map_proposal_outcome_t{};
    fixture.drop.channel_map_preview->diagnostics.push_back(wormedit::channel_map_diagnostic_t::from(
        wormedit::channel_map_issue_t::duplicate_channel, std::string(160, 'd'), stamp, {}));
    fixture.refill();
    fixture.check_populated();
    check_frame_storage(fixture.frame.view.metadata->channel_map_preview_message == std::string(160, 'd'));
    check_frame_storage(std::string_view{fixture.frame.view.metadata->output_groups.front().relative_output_path}
                        == "different/changed.bms");
    fixture.drop.channel_map_preview->diagnostics.front().message = std::string(170, 'e');
    fixture.history.document.charts.front().lane_layouts.front().layout = wormedit::make_bms_5k_profile().layout;
    ++fixture.frame.query_session_generation;
    fixture.refill();
    check_frame_storage(fixture.frame.view.metadata->channel_map_preview_message == std::string(170, 'e'));
    check_frame_storage(fixture.frame.metadata_projection_cache.channel_summary.build_count() == 3);
    check_frame_storage(fixture.frame.metadata_projection_cache.lane_targets.build_count() == 2);
    check_frame_storage(fixture.frame.view.metadata->lane_profile_current + 1 <
                        fixture.frame.view.metadata->lane_profile_choices.size());
    fixture.check_warmed_refill();
    group.destination_kind = wormedit::output_destination_kind_t::file;
    fixture.refill();
    check_frame_storage(std::string_view{fixture.frame.view.metadata->output_groups.front().relative_asset_directory}
                        == "different/assets");
    ++fixture.history.document.revision;
    fixture.refill();
    check_frame_storage(fixture.frame.metadata_projection_cache.lane_targets.build_count() == 3);
    fixture.check_warmed_refill();
}
