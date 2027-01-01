#pragma once

#include "interaction_test_fixture.h"
#include <wormedit/formats/native_project.h>

namespace wormedit::interaction_test {

inline auto feedback_document_bytes(const song_document_t& document) -> std::string {
    const auto encoded = write_native_project(document);
    feedback_require(encoded.value);
    return *encoded.value;
}

} // namespace wormedit::interaction_test
