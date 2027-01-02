#pragma once

// What an area dispatch reads of a frame: the Compose request and the stamp it was built against.
// Apart from the area fixture, so tests that only borrow its chart don't include the request headers.

#include "ui/frontend/compose_request.h"
#include "ui/frontend/request_stamp.h"

namespace wormedit::application_commands_test {

struct area_request_t {
    ui::compose_request_t compose;
    ui::request_stamp_t stamp;
};

} // namespace wormedit::application_commands_test
