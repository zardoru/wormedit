#pragma once
#include <stddef.h>

typedef enum WormUiMetadataDropDestination {
    WORM_UI_METADATA_DROP_NONE,
    WORM_UI_METADATA_DROP_PROJECT,
    WORM_UI_METADATA_DROP_EXPORT,
    WORM_UI_METADATA_DROP_OUTPUT_PATH,
} WormUiMetadataDropDestination;

namespace wormedit::ui {
struct metadata_drop_target_t {
    WormUiMetadataDropDestination destination;
    size_t output_group_index;
    auto operator==(const metadata_drop_target_t&) const -> bool = default;
};
} // namespace wormedit::ui
