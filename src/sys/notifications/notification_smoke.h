#pragma once

namespace wormedit {
class notification_center_t;
struct song_document_t;
} // namespace wormedit

namespace wormedit::sys {

// Posts example notifications for screenshots when an environment variable is set to 1:
// WORMEDIT_NOTIFICATION_SMOKE (toasts; WORMEDIT_NOTIFICATION_SMOKE_LONG lengthens the error)
// and WORMEDIT_NOTIFICATION_HISTORY_SMOKE (the history panel, with targets in `document`).
void seed_notification_smoke(notification_center_t& center, const song_document_t& document);

} // namespace wormedit::sys
