// Reviewed sound import and WAV slot batches through the sound dispatcher.

#include "../source_root.h"
#include "../support/workspace_result_assertions.h"
#include "application_dispatch_fixture.h"
#include "sys/app/application_command_state.h"
#include "sys/compose/actions/compose_sound_actions.h"
#include "ui/frontend/compose_window.h"

#include <wormedit/core/notifications.h>
#include <wormedit/formats/bmson.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <span>
#include <string>
#include <string_view>

using namespace wormedit::sys;

namespace {
auto sound_fixture_path(std::string_view filename) -> std::string {
    return (test_source_root() / "tests" / "fixtures" / "audio" / filename).string();
}

auto sound_import_song() -> wormedit::song_document_t {
    const auto path = test_source_root() / "tests" / "fixtures" / "bmson" /
                      "published-vox-slicing.bmson";
    std::ifstream stream(path, std::ios::binary);
    const std::string bytes{std::istreambuf_iterator<char>(stream),
                            std::istreambuf_iterator<char>()};
    const auto parsed = wormedit::parse_bmson_bytes(std::as_bytes(std::span{bytes.data(), bytes.size()}));
    REQUIRE(parsed.value);
    return *parsed.value;
}

// The requests a sound dispatcher reads, owned here and lent to it as its Compose window.
struct sound_dispatch_request_t {
    wormedit::ui::compose_request_t compose;
    wormedit::ui::request_stamp_t stamp;
    wormedit::ui::sound_import_request_t sound_import;
    wormedit::ui::sound_properties_request_t sound_properties;

    auto window() const -> wormedit::ui::compose_window_t {
        return {compose, stamp, sound_import, sound_properties};
    }
};

struct SoundImportDispatchFixture {
    wormedit::notification_center_t center;
    wormedit::notification_sink_t sink{center};
    wormedit::document_history_t history{wormedit::document_history_t::from(sound_import_song())};
    wormedit::workspace_controller_t workspace;
    wormedit::sys::application_command_state_t application_state;
    wormedit::chart_id_t chart{history.document.charts.front().id};

    SoundImportDispatchFixture() {
        const auto created = wormedit::workspace_controller_t::from(history);
        wormedit::test::require_workspace_result(created);
        workspace = *created.value;
    }

    auto dispatch(const wormedit::ui::sound_import_item_t* items, std::size_t item_count,
                  const wormedit::ui::sound_import_group_t* groups, std::size_t group_count)
        -> std::optional<std::string> {
        sound_dispatch_request_t action{};
        action.compose.kind = WORM_UI_COMPOSE_ACTION_CONFIRM_SOUND_IMPORT;
        action.stamp.project_id = history.document.id;
        action.stamp.chart_id.value = chart.value;
        action.stamp.document_revision = history.document.revision;
        if (items) action.sound_import.items.assign(items, items + item_count);

        if (groups) action.sound_import.groups.assign(groups, groups + group_count);

        return confirm_reviewed_sound_import(action.window(), history, workspace, sink, false, false);
    }
};

void make_sound_import_chart_bms(wormedit::chart_document_t& chart) {
    chart.source_family = wormedit::format_family_t::bms;
    for (auto& lane : chart.bgm_source_lanes) lane.stem_channel.reset();
}

struct SoundSlotBatchDispatchFixture {
    wormedit::document_history_t history{wormedit::document_history_t::from(sound_import_song())};
    wormedit::workspace_controller_t workspace;
    wormedit::sys::application_command_state_t application_state;
    wormedit::chart_id_t chart{history.document.charts.front().id};

    SoundSlotBatchDispatchFixture() {
        using namespace wormedit;
        make_sound_import_chart_bms(history.document.charts.front());
        history.document.resources.front().target_identities.push_back(
            {format_family_t::bms, "05", "WAV"});
        const auto created = workspace_controller_t::from(history);
        wormedit::test::require_workspace_result(created);
        workspace = *created.value;
        workspace.active_tab = workspace_tab_t::compose;
    }

    auto dispatch(const wormedit::ui::sound_import_item_t* items, std::size_t count,
                  std::uint16_t slot, bool confirmed = false,
                  std::uint64_t revision = 0) -> std::optional<std::string> {
        sound_dispatch_request_t action{};
        action.compose.kind = WORM_UI_COMPOSE_ACTION_CONFIRM_SOUND_SLOT_BATCH;
        action.stamp.project_id = history.document.id;
        action.stamp.chart_id.value = chart.value;
        action.stamp.document_revision = revision == 0 ? history.document.revision : revision;
        action.compose.resource.sound_slot = slot;
        action.compose.resource.sound_slot_confirmed = confirmed;
        if (items) action.sound_import.items.assign(items, items + count);

        return confirm_reviewed_sound_import(action.window(), history, workspace,
                                             wormedit::notification_sink_t::muted(), true, false);
    }
};

auto reviewed_sound_import_dispatch_commits_once() -> bool {
    using namespace wormedit;
    SoundImportDispatchFixture fixture;
    const auto existing_group = sound_group_id_t{55};
    fixture.history.document.sound_groups.push_back({.id = existing_group, .name = "Loops"});
    fixture.history.document.resources.front().sound_group = existing_group;
    const auto before_resources = fixture.history.document.resources.size();
    const auto kick_main = sound_fixture_path("keysound-c4.ogg");
    const auto loop_main = sound_fixture_path("keysound-e4.ogg");
    const auto kick_layer = sound_fixture_path("keysound-g4.ogg");
    const std::array items{
        wormedit::ui::sound_import_item_t{kick_main.c_str(), "Kick Main", static_cast<wormedit::sound_kind_t>(2), false},
        wormedit::ui::sound_import_item_t{loop_main.c_str(), "Loop Main", static_cast<wormedit::sound_kind_t>(2), false},
        wormedit::ui::sound_import_item_t{kick_layer.c_str(), "Kick Layer", static_cast<wormedit::sound_kind_t>(2), false}};
    const std::array kick_members{std::size_t{0}, std::size_t{2}};
    const std::array loop_members{std::size_t{1}};
    const std::array groups{
        wormedit::ui::sound_import_group_t{"Renamed Kicks", wormedit::sound_group_id_t{0}, {kick_members.begin(), kick_members.end()}},
        wormedit::ui::sound_import_group_t{"Renamed Loops", wormedit::sound_group_id_t{existing_group.value}, {loop_members.begin(), loop_members.end()}}};

    const auto result = fixture.dispatch(items.data(), items.size(), groups.data(), groups.size());
    if (!result || result->find("Added 3") == std::string::npos ||
        fixture.history.document.resources.size() != before_resources + 3 ||
        fixture.history.document.sound_groups.size() != 2) return false;
    if (fixture.history.document.resources[before_resources].name != "Kick Main" ||
        fixture.history.document.resources[before_resources + 1].name != "Loop Main" ||
        fixture.history.document.resources[before_resources + 2].name != "Kick Layer") return false;
    const auto kicks = fixture.history.document.sound_groups.back();
    if (kicks.name != "Renamed Kicks" ||
        fixture.history.document.resources[before_resources].sound_group != kicks.id ||
        fixture.history.document.resources[before_resources + 2].sound_group != kicks.id ||
        fixture.history.document.sound_groups.front().name != "Renamed Loops" ||
        fixture.history.document.resources[before_resources + 1].sound_group != existing_group ||
        fixture.history.document.resources.front().sound_group != existing_group ||
        fixture.history.undo.size() != 1 || !undo_document_command(fixture.history)) return false;
    return fixture.history.document.resources.size() == before_resources &&
           fixture.history.document.sound_groups.size() == 1 &&
           fixture.history.document.sound_groups.front().name == "Loops" &&
           fixture.history.document.resources.front().sound_group == existing_group;
}

auto rejected_sound_imports_leave_history_unchanged() -> bool {
    using namespace wormedit;
    SoundImportDispatchFixture fixture;
    const auto before_resources = fixture.history.document.resources;
    const auto before_groups = fixture.history.document.sound_groups;
    const auto before_assets = fixture.history.document.audio_assets.size();
    const auto before_revision = fixture.history.document.revision;
    const auto one_path = sound_fixture_path("keysound-c4.ogg");
    const auto two_path = sound_fixture_path("keysound-e4.ogg");
    const std::array items{
        wormedit::ui::sound_import_item_t{one_path.c_str(), "One", static_cast<wormedit::sound_kind_t>(2), false},
        wormedit::ui::sound_import_item_t{two_path.c_str(), "Two", static_cast<wormedit::sound_kind_t>(2), false}};
    const std::array first{std::size_t{0}};
    const std::array second{std::size_t{1}};
    const std::array duplicate_names{
        wormedit::ui::sound_import_group_t{"Same", wormedit::sound_group_id_t{0}, {first.begin(), first.end()}},
        wormedit::ui::sound_import_group_t{"same", wormedit::sound_group_id_t{0}, {second.begin(), second.end()}}};

    const auto rejected = fixture.dispatch(items.data(), items.size(), duplicate_names.data(),
                                           duplicate_names.size());
    if (!rejected || rejected->find("already in use") == std::string::npos ||
        fixture.history.document.revision != before_revision ||
        fixture.history.document.resources.size() != before_resources.size() ||
        fixture.history.document.resources.front().name != before_resources.front().name ||
        fixture.history.document.resources.front().asset != before_resources.front().asset ||
        fixture.history.document.sound_groups != before_groups ||
        fixture.history.document.audio_assets.size() != before_assets ||
        !fixture.history.undo.empty()) return false;

    auto missing_items = items;
    missing_items[1].path = "/tmp/wormedit-missing-reviewed-sound.wav";
    const auto missing = fixture.dispatch(missing_items.data(), missing_items.size(), nullptr, 0);
    return missing && missing->find("no longer readable") != std::string::npos &&
           fixture.history.document.revision == before_revision &&
           fixture.history.document.resources.size() == before_resources.size() &&
           fixture.history.document.sound_groups == before_groups &&
           fixture.history.document.audio_assets.size() == before_assets &&
           fixture.history.undo.empty();
}

auto sound_slot_batch_dispatch_commits_natural_order_once() -> bool {
    using namespace wormedit;
    SoundSlotBatchDispatchFixture fixture;
    const auto first = sound_fixture_path("keysound-e4.ogg");
    const auto second = sound_fixture_path("keysound-c4.ogg");
    const std::array items{wormedit::ui::sound_import_item_t{first.c_str(), "Ten", static_cast<wormedit::sound_kind_t>(2), false},
                           wormedit::ui::sound_import_item_t{second.c_str(), "Two", static_cast<wormedit::sound_kind_t>(2), false}};
    const auto result = fixture.dispatch(items.data(), items.size(), 10, true);
    if (!result || result->find("Assigned 2 sounds") == std::string::npos ||
        fixture.history.undo.size() != 1) return false;
    const auto& resources = fixture.history.document.resources;
    const auto ten = std::ranges::find(resources, std::string{"Ten"}, &resource_entry_t::name);
    const auto two = std::ranges::find(resources, std::string{"Two"}, &resource_entry_t::name);
    return ten != resources.end() && two != resources.end() &&
        std::ranges::any_of(ten->target_identities, [](const auto& identity) {
            return identity.family == format_family_t::bms && identity.namespace_name == "WAV" &&
                   identity.identifier == "0B";
        }) &&
        std::ranges::any_of(two->target_identities, [](const auto& identity) {
            return identity.family == format_family_t::bms && identity.namespace_name == "WAV" &&
                   identity.identifier == "0A";
        });
}

auto rejected_sound_slot_batches_leave_history_unchanged() -> bool {
    using namespace wormedit;
    SoundSlotBatchDispatchFixture fixture;
    const auto before_revision = fixture.history.document.revision;
    const auto before_assets = fixture.history.document.audio_assets.size();
    const auto before_resources = fixture.history.document.resources.size();
    const auto one = sound_fixture_path("keysound-c4.ogg");
    const std::array occupied{wormedit::ui::sound_import_item_t{one.c_str(), "Replace", static_cast<wormedit::sound_kind_t>(2), false}};
    const auto needs_confirmation = fixture.dispatch(occupied.data(), occupied.size(), 5, false);
    if (!needs_confirmation || needs_confirmation->find("confirmation") == std::string::npos ||
        fixture.history.document.revision != before_revision || !fixture.history.undo.empty())
        return false;
    const auto missing_path = std::string{"/tmp/wormedit-absent-slot-import.wav"};
    const std::array missing{wormedit::ui::sound_import_item_t{missing_path.c_str(), "Missing", static_cast<wormedit::sound_kind_t>(2), false}};
    const auto rejected = fixture.dispatch(missing.data(), missing.size(), 6, true);
    return rejected && rejected->find("no longer readable") != std::string::npos &&
        fixture.history.document.revision == before_revision &&
        fixture.history.document.audio_assets.size() == before_assets &&
        fixture.history.document.resources.size() == before_resources && fixture.history.undo.empty();
}

auto prepared_sound_slot_batch_maps_natural_destinations() -> bool {
    using namespace wormedit;
    SoundSlotBatchDispatchFixture fixture;
    const std::array paths{sound_fixture_path("keysound-e4.ogg"),
                           sound_fixture_path("keysound-c4.ogg")};
    const auto prepared = prepare_sound_slot_batch(fixture.history.document, fixture.chart,
                                                    4, paths);
    return prepared.reason.empty() && prepared.items.size() == 2 &&
        std::filesystem::path{prepared.items[0].path}.filename() == "keysound-c4.ogg" &&
        std::filesystem::path{prepared.items[1].path}.filename() == "keysound-e4.ogg" &&
        prepared.items[0].occupied_resource_id == 0 &&
        prepared.items[1].occupied_resource_id == fixture.history.document.resources.front().id.value &&
        prepared.items[1].occupied_name == fixture.history.document.resources.front().name;
}

auto prepared_sound_slot_batch_rejects_all_invalid_inputs() -> bool {
    using namespace wormedit;
    SoundSlotBatchDispatchFixture fixture;
    const auto missing = std::string{"/tmp/wormedit-absent-prepared-slot.wav"};
    const std::array duplicate{missing, missing};
    const auto bad_files = prepare_sound_slot_batch(fixture.history.document, fixture.chart,
                                                     1, duplicate);
    const std::array valid{sound_fixture_path("keysound-c4.ogg"),
                           sound_fixture_path("keysound-e4.ogg")};
    const auto overflow = prepare_sound_slot_batch(fixture.history.document, fixture.chart,
                                                    1295, valid);
    return !bad_files.reason.empty() && bad_files.items.size() == duplicate.size() &&
        bad_files.items[0].path == bad_files.items[1].path &&
        overflow.reason.find("Remaining WAV slots through ZZ: 1.") != std::string::npos &&
        overflow.items.empty();
}

void section_dispatch_check(bool value) { CHECK(value); }

void section_dispatch_require(bool value) { REQUIRE(value); }

void section_dispatch_preserves_model(wormedit::ui::sound_import_kind_t kind, bool reviewed) {
    using namespace wormedit;
    SoundImportDispatchFixture fixture;
    const auto before = fixture.history.document.charts.front();
    const auto resources = fixture.history.document.resources.size();
    const auto path = sound_fixture_path("keysound-c4.ogg");
    const std::array paths{path};
    const auto prepared = prepare_keysound_import(fixture.history.document, fixture.chart, paths, kind);
    section_dispatch_require(prepared.entries.size() == 1);
    section_dispatch_check(prepared.entries.front().kind == static_cast<sound_kind_t>(kind));
    std::optional<std::string> message;
    if (reviewed) {
        const wormedit::ui::sound_import_item_t item{path.c_str(), "Section sound", static_cast<sound_kind_t>(kind), true};
        message = fixture.dispatch(&item, 1, nullptr, 0);
    } else {
        const auto* raw_path = path.c_str();
        sound_dispatch_request_t action{};
        action.compose.kind = WORM_UI_COMPOSE_ACTION_IMPORT_SOUND_FILES;
        action.sound_import.kind = kind;
        action.compose.resource.import_paths = {raw_path};

        message = dispatch_compose_sound_action(action.window(), fixture.history, fixture.workspace,
            fixture.chart, fixture.application_state, fixture.sink);
    }
    section_dispatch_require(message.has_value());
    section_dispatch_require(fixture.history.document.resources.size() == resources + 1);
    section_dispatch_check(fixture.history.document.resources.back().sound_kind == static_cast<sound_kind_t>(kind));
    const auto& after = fixture.history.document.charts.front();
    const auto extra = kind == wormedit::ui::sound_import_kind_t::stem ? 1U : 0U;
    section_dispatch_require(after.sound_channels.size() == before.sound_channels.size() + extra);
    section_dispatch_require(after.bgm_source_lanes.size() == before.bgm_source_lanes.size() + extra);
    if (extra) {
        section_dispatch_check(after.sound_channels.back().events.empty());
        section_dispatch_check(after.bgm_source_lanes.back().stem_channel == after.sound_channels.back().id);
    }
    for (std::size_t i = 0; i < before.measures.size(); ++i)
        section_dispatch_check(after.measures[i].bgm_events.size() == before.measures[i].bgm_events.size());
    section_dispatch_check(fixture.history.undo.size() == 1);
    section_dispatch_require(static_cast<bool>(undo_document_command(fixture.history)));
    section_dispatch_check(fixture.history.document.resources.size() == resources);
    section_dispatch_check(fixture.history.document.charts.front().sound_channels.size() == before.sound_channels.size());
}

} // namespace

TEST_CASE("sound_import section producer and dispatch preserve stem and keysound intent",
          "[unit][sys][sounds][import][sound_import]") {
    section_dispatch_preserves_model(wormedit::ui::sound_import_kind_t::stem, false);
    section_dispatch_preserves_model(wormedit::ui::sound_import_kind_t::keysound, false);
    section_dispatch_preserves_model(wormedit::ui::sound_import_kind_t::stem, true);
    section_dispatch_preserves_model(wormedit::ui::sound_import_kind_t::keysound, true);
}

TEST_CASE("confirmed sound import dispatches reviewed names and memberships in one undo step",
          "[unit][sys][sounds][import]") {
    CHECK(reviewed_sound_import_dispatch_commits_once());
}

TEST_CASE("confirmed sound import dispatch rejects invalid proposals without mutation",
          "[unit][sys][sounds][import]") {
    CHECK(rejected_sound_imports_leave_history_unchanged());
}

namespace {
auto sound_import_notifications_preserve_outcomes() -> bool {
    using namespace wormedit;
    SoundImportDispatchFixture fixture;
    const auto path = sound_fixture_path("keysound-c4.ogg");
    const wormedit::ui::sound_import_item_t item{path.c_str(), "Imported", sound_kind_t::keysound, false};
    const auto accepted = fixture.dispatch(&item, 1, nullptr, 0);
    if (!accepted || fixture.history.undo.size() != 1) return false;
    fixture.center.drain_inbox(notification_time_t{0});
    const auto success = fixture.center.snapshot(notification_capacity);
    if (success.size() != 1 || success[0].severity != notification_severity_t::success ||
        success[0].source != notification_source_t::import_ || success[0].message != *accepted) return false;
    const auto revision = fixture.history.document.revision;
    const auto rejected = fixture.dispatch(nullptr, 1, nullptr, 0);
    if (!rejected || fixture.history.document.revision != revision || fixture.history.undo.size() != 1) return false;
    fixture.center.drain_inbox(notification_time_t{0});
    const auto failure = fixture.center.snapshot(notification_capacity);
    return failure.size() == 2 && failure[0].severity == notification_severity_t::warning &&
        failure[0].source == notification_source_t::import_ && failure[0].message == *rejected;
}

} // namespace

TEST_CASE("sound import producer publishes exact accepted and rejected outcomes once", "[unit][sys][sounds][import][notification]") {
    CHECK(sound_import_notifications_preserve_outcomes());
}

TEST_CASE("confirmed direct WAV slot batch dispatches natural order atomically",
          "[unit][sys][sounds][bms-identifiers]") {
    CHECK(sound_slot_batch_dispatch_commits_natural_order_once());
}

TEST_CASE("Direct sound slot actions reject stale chart stamps before payload preparation",
          "[unit][sys][sounds][slot-stamp]") {
    const auto kind = GENERATE(WORM_UI_COMPOSE_ACTION_ASSIGN_SOUND_SLOT,
                              WORM_UI_COMPOSE_ACTION_CONFIRM_SOUND_SLOT_BATCH);
    SoundSlotBatchDispatchFixture fixture;
    sound_dispatch_request_t action{};
    action.compose.kind = kind;
    action.stamp.chart_id.value = fixture.chart.value;
    action.stamp.document_revision = fixture.history.document.revision + 1;
    const auto response = kind == WORM_UI_COMPOSE_ACTION_CONFIRM_SOUND_SLOT_BATCH
        ? std::optional{confirm_reviewed_sound_import(action.window(), fixture.history, fixture.workspace,
              wormedit::notification_sink_t::muted(), true, false)}
        : dispatch_compose_sound_action(action.window(), fixture.history, fixture.workspace,
              fixture.chart, fixture.application_state);
    REQUIRE(response.has_value());
    CHECK(*response == (kind == WORM_UI_COMPOSE_ACTION_CONFIRM_SOUND_SLOT_BATCH
        ? "The WAV slots target changed. Choose the files again."
        : wormedit::stale_action_message("Sound slot assignment")));
    CHECK(fixture.history.undo.empty());
}

TEST_CASE("direct WAV slot batch rejection preserves history",
          "[unit][sys][sounds][bms-identifiers]") {
    CHECK(rejected_sound_slot_batches_leave_history_unchanged());
}

TEST_CASE("slot batch preparation keeps natural destination occupant mapping",
          "[unit][sys][sounds][bms-identifiers]") {
    CHECK(prepared_sound_slot_batch_maps_natural_destinations());
}

TEST_CASE("slot batch preparation rejects the complete invalid or overflowing batch",
          "[unit][sys][sounds][bms-identifiers]") {
    CHECK(prepared_sound_slot_batch_rejects_all_invalid_inputs());
}
