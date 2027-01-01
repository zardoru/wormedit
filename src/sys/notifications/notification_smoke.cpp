#include "sys/notifications/notification_smoke.h"

#include <wormedit/core/document.h>
#include <wormedit/core/notifications.h>

#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <string>
#include <string_view>

namespace wormedit::sys {
namespace {

auto is_enabled(const char* variable) -> bool {
    const auto* value = std::getenv(variable);
    return value && std::string_view{value} == "1";
}

void post_examples(notification_center_t& center) {
    if (!is_enabled("WORMEDIT_NOTIFICATION_SMOKE")) return;
    center.post(notification_severity_t::warning,
                notification_source_t::system, "Example notification warning");
    const char* error_message = is_enabled("WORMEDIT_NOTIFICATION_SMOKE_LONG")
        ? "Example notification error: This bounded 200-byte message checks wrapping near the bottom-right edge. Every word stays visible in the hover detail while typing and editor Escape keep their same owner."
        : "Example notification error";
    center.post(notification_severity_t::error,
                notification_source_t::system, error_message);
}

auto long_unicode_detail() -> std::string {
    std::string detail{"Detalles de notificación: café · música 🎵\n"};
    constexpr std::string_view line{"Línea visible de detalle para comprobar el desplazamiento y el portapapeles.\n"};
    constexpr std::string_view ending{"\nÚltima línea: fin del detalle.\n"};
    while (detail.size() + line.size() + ending.size() <= notification_detail_max_bytes)
        detail += line;
    detail.append(notification_detail_max_bytes - ending.size() - detail.size(), ' ');
    detail += ending;
    return detail;
}

void post_history_examples(notification_center_t& center, const song_document_t& document) {
    if (!is_enabled("WORMEDIT_NOTIFICATION_HISTORY_SMOKE")) return;
    const auto detail = long_unicode_detail();
    for (int repeat = 0; repeat < 3; ++repeat)
        center.post({notification_severity_t::info, notification_source_t::system,
                     "Unicode detail example", detail, {}});
    center.post(notification_severity_t::hint, notification_source_t::input, "History hint");
    center.post(notification_severity_t::success, notification_source_t::edit, "History success");
    const auto charts = document.read_charts();
    for (std::size_t index = 0; index < std::min<std::size_t>(charts.size(), 2); ++index) {
        const auto& chart = *charts[index];
        if (chart.measures.empty()) continue;
        const auto& measure = chart.measures.front();
        const notification_target_t target = measure.notes.empty()
            ? notification_target_t{notification_chart_position_t{chart.id, {measure.id, 0}}}
            : notification_target_t{measure.notes.front().id};
        center.post({notification_severity_t::info, notification_source_t::document,
            index == 0 ? "First chart target" : "Second chart target", "Exact chart destination", target});
    }
}

} // namespace

void seed_notification_smoke(notification_center_t& center, const song_document_t& document) {
    post_examples(center);
    post_history_examples(center, document);
}

} // namespace wormedit::sys
