#pragma once

#include "ui/field/field_renderer.h"
#include "ui/frontend/waveform_row_view.h"

#include <span>
#include <vector>

namespace wormedit::ui::nuklear {

// Every waveform view's rows (Compose field, stems, Audio Slices, Metadata) as the field renderer
// draws them, placed at `offset + y_pixels * scale` along the time axis.
inline void collect_envelope_rows(std::span<const waveform_row_view_t> rows, double offset, double scale,
                                  std::vector<field::envelope_row_t>& output) {
    output.clear();
    output.reserve(rows.size());
    for (const auto& row : rows)
        output.push_back({offset + row.y_pixels * scale, row.rms, row.absolute_peak});
}

inline void collect_sample_rows(std::span<const waveform_row_view_t> rows, double offset, double scale,
                                std::vector<field::sample_row_t>& output) {
    output.clear();
    output.reserve(rows.size());
    for (const auto& row : rows)
        if (row.sample_point) output.push_back({offset + row.y_pixels * scale, row.samples});
}

} // namespace wormedit::ui::nuklear
