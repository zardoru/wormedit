// Stable rate IDs and minimap rows. Both the core and frame-timing test programs run these.

#include "application_commands_area_fixture.h"
#include "session_window_overloads.h"
#include "sys/audio/transport_player_actions.h"
#include "sys/compose/input/compose_minimap_navigation.h"
#include "ui/frontend/session_requests.h"

#include <wormedit/core/interaction_dispatch.h>
#include <wormedit/core/notifications.h>

#include <catch2/catch_test_macros.hpp>

#include <optional>

using namespace wormedit::sys;
using namespace wormedit::application_commands_test;

namespace {
void check_measure_minimap_target(const std::optional<compose_minimap_target_t>& target,
                                 unsigned row) {
    REQUIRE(target);
    CHECK(target->snapped_row == (row < 560 ? 320 : 560));
}

} // namespace

TEST_CASE("Minimap floor snap restarts at shortened measure heads", "[unit][sys][commands]") {
    AreaFixture fixture;
    auto& chart = fixture.history.document.charts.front();
    chart.measures.front().definition.length = {1, 3};
    chart.measures.front().definition.meter.reset();
    chart.measures.front().notes.clear();
    chart.bpms.resize(1);
    chart.bpms.front().beats_per_minute = {120, 1};
    const auto timing = wormedit::timing_index_t::from(chart);
    const auto built = wormedit::measure_index_t::from(chart);
    REQUIRE(timing.value);
    REQUIRE(built.has_value());
    const auto& measures = built.value();
    for (const auto row : {320U, 350U, 559U, 560U, 600U}) {
        const auto target = compose_minimap_target(1, row * 100 + 1, 48000, 48000,
                                                  *timing.value, measures, {4});
        check_measure_minimap_target(target, row);
    }
    auto stale = measures;
    ++stale.total_rows;
    CHECK_FALSE(compose_minimap_target(1, 35001, 48000, 48000, *timing.value, stale, {4}));
}

namespace {
wormedit::rational_t catalog_requested_rate;

auto accept_catalog_rate(wormedit::rational_t rate) -> bool {
    catalog_requested_rate = rate;
    return true;
}

void check_catalog_rate_dispatch(const wormedit::audio::playback_rate_descriptor_t& entry) {
    application_command_state_t state;
    test_transport_t transport{state};
    transport.change_rate = accept_catalog_rate;
    catalog_requested_rate = {};
    wormedit::ui::transport_request_t request{};
    request.rate_index = 255; // A contradictory legacy position must not control dispatch.
    request.rate_id = entry.id;
    const auto status =
        dispatch_transport_player_action(WORM_UI_WORKSPACE_ACTION_TRANSPORT_SET_RATE, request, {},
                                         state, wormedit::notification_sink_t::muted());
    CHECK((status && *status == "Playback rate changed."));
    CHECK(catalog_requested_rate == entry.rate);
    CHECK(state.preferences.transport_rate_index == static_cast<std::size_t>(entry.id));
}

} // namespace

TEST_CASE("Transport UI dispatch uses stable playback catalog ids", "[sys][catalog-wiring]") {
    for (const auto& entry : wormedit::audio::playback_rate_catalog)
        check_catalog_rate_dispatch(entry);
}

TEST_CASE("Transport UI dispatch rejects unknown playback catalog ids", "[sys][catalog-wiring]") {
    application_command_state_t state;
    test_transport_t transport{state};
    transport.change_rate = accept_catalog_rate;
    catalog_requested_rate = {};
    wormedit::ui::transport_request_t request{};
    request.rate_id = static_cast<wormedit::audio::playback_rate_id_t>(255);
    const auto status =
        dispatch_transport_player_action(WORM_UI_WORKSPACE_ACTION_TRANSPORT_SET_RATE, request, {},
                                         state, wormedit::notification_sink_t::muted());
    CHECK((status && *status == "Playback rate unchanged."));
    CHECK(catalog_requested_rate == wormedit::rational_t{});
}
