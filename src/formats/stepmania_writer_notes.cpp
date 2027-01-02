#include "stepmania_writer_notes.h"

#include "../core/checked_math.h"
#include "stepmania_position.h"
#include <wormedit/core/document.h>
#include <wormedit/core/numeric_text.h>

#include <algorithm>
#include <numeric>
#include <set>
#include <tuple>
#include <utility>

namespace wormedit::stepmania_detail {

auto keysound_table_t::spelled_digits(std::string_view spelling) -> std::optional<std::string> {
    const auto open = spelling.find('[');
    const auto close = spelling.find(']', open == std::string_view::npos ? 0 : open);
    if (open == std::string_view::npos || close == std::string_view::npos) return std::nullopt;
    return std::string(spelling.substr(open + 1, close - open - 1));
}

auto keysound_table_t::digits_value(const std::string& digits) -> std::optional<std::uint64_t> {
    std::uint64_t value{};
    if (!parse_integer(digits, value)) return std::nullopt;
    return value;
}

auto keysound_table_t::suffix(const std::optional<resource_id_t>& sound, std::string_view spelling) const
    -> std::string {
    const auto digits = spelled_digits(spelling);
    if (sound) {
        const auto found = indices.find(*sound);
        if (found == indices.end()) return {};
        if (digits && digits_value(*digits) == found->second) return "[" + *digits + "]";
        return "[" + std::to_string(found->second) + "]";
    }
    if (!digits) return {};
    const auto index = digits_value(*digits);
    if (index && *index < names.size() && bound[*index]) return {};
    return "[" + *digits + "]";
}

namespace {

auto checked_lcm(std::uint64_t left, std::uint64_t right) -> std::optional<std::uint64_t> {
    // Preserve StepMania's existing zero-input result; other domains reject zero.
    if (left == 0 || right == 0)
        return std::uint64_t{0};
    return checked_math::checked_lcm(left, right);
}

struct note_map_builder_t {
    struct cell_event_t {
        std::uint64_t row{}; std::uint32_t lane{}; char symbol{}; std::string suffix{};
    };
    const chart_document_t& chart;
    const lane_layout_t& layout;
    std::vector<stepmania_write_diagnostic_t>& diagnostics;
    std::size_t max_rows;
    std::size_t max_bytes;
    std::uint64_t divisions;
    std::vector<std::vector<cell_event_t>> by_measure;
    const keysound_table_t& keysounds;
    std::set<std::tuple<std::size_t, std::uint64_t, std::uint32_t>> occupied;
    std::size_t dropped_autokeysounds{};
    bool reported_note_metadata{};

    void report(stepmania_write_diagnostic_code_t code, std::string message) {
        diagnostics.push_back({diagnostic_severity_t::error, code, std::move(message), "NOTES"});
    }
    auto lane_index(lane_id_t lane) const -> std::optional<std::uint32_t> {
        const auto found = layout.find(lane);
        if (found == nullptr) return std::nullopt;
        return static_cast<std::uint32_t>(found - layout.lanes.data());
    }
    auto put_cell(local_position_t position, std::uint32_t column, char symbol,
                  std::string suffix) -> bool {
        const auto absolute = absolute_row_for(chart, position);
        if (!absolute) return false;
        const auto measure = static_cast<std::size_t>(*absolute / divisions);
        if (measure >= 65'536 || measure >= max_bytes) return false;
        if (by_measure.size() <= measure) by_measure.resize(measure + 1);
        by_measure[measure].push_back({*absolute % divisions, column, symbol, std::move(suffix)});
        occupied.emplace(measure, *absolute % divisions, column);
        return true;
    }
    auto put(local_position_t position, lane_id_t lane, char symbol, std::string suffix = {})
        -> bool {
        const auto column = lane_index(lane);
        return column && put_cell(position, *column, symbol, std::move(suffix));
    }
    auto symbol_for(note_kind_t kind) -> std::optional<char> {
        switch (kind) {
        case note_kind_t::tap: return '1';
        case note_kind_t::hold: return '2';
        case note_kind_t::roll: return '4';
        case note_kind_t::mine: return 'M';
        case note_kind_t::lift: return 'L';
        case note_kind_t::fake: return 'F';
        case note_kind_t::invisible:
            report(stepmania_write_diagnostic_code_t::invalid_note_layout,
                   "Invisible notes have no faithful StepMania note-map encoding");
            return std::nullopt;
        default:
            report(stepmania_write_diagnostic_code_t::invalid_note_layout,
                   "Unknown note kind has no StepMania note-map encoding");
            return std::nullopt;
        }
    }
    auto append_note(const note_t& note) -> bool {
        const auto head = symbol_for(note.kind);
        if (!head) return false;
        const auto is_hold = note.kind == note_kind_t::hold || note.kind == note_kind_t::roll;
        if (is_hold != note.end.has_value()) {
            report(stepmania_write_diagnostic_code_t::invalid_note_layout,
                   "Only hold and roll notes may carry a StepMania tail position");
            return false;
        }
        if (!put(note.position, note.lane, *head,
                 keysounds.suffix(note.sound, note.provenance.source_spelling))) {
            report(stepmania_write_diagnostic_code_t::invalid_note_layout,
                   "Note does not reference a StepMania chart measure or lane");
            return false;
        }
        if (note.end && !put(*note.end, note.lane, '3')) {
            report(stepmania_write_diagnostic_code_t::invalid_note_layout,
                   "Hold tail does not reference a StepMania chart measure or lane");
            return false;
        }
        if ((!note.semantic_layers.empty() || note.label) && !reported_note_metadata) {
            reported_note_metadata = true;
            diagnostics.push_back({diagnostic_severity_t::warning,
                stepmania_write_diagnostic_code_t::unsupported_feature,
                "Note labels and semantic layers are editor metadata and are not emitted to StepMania",
                "NOTES"});
        }
        return true;
    }
    auto required_rows(const std::vector<cell_event_t>& events) -> std::optional<std::uint64_t> {
        std::uint64_t rows{4};
        if (rows > max_rows) {
            report(stepmania_write_diagnostic_code_t::output_limit,
                   "Configured row cap is smaller than the minimum StepMania measure");
            return std::nullopt;
        }
        for (const auto& event : events) {
            const auto denominator = divisions / std::gcd(divisions, event.row);
            const auto combined = checked_lcm(rows, denominator);
            if (!combined || *combined > max_rows) {
                report(stepmania_write_diagnostic_code_t::output_limit,
                       "Note rows require more than the StepMania writer row limit");
                return std::nullopt;
            }
            rows = *combined;
        }
        return rows;
    }
    static auto with_suffixes(const std::string& symbols, std::size_t line,
                              const std::map<std::pair<std::size_t, std::uint32_t>,
                                             std::string>& suffixes) -> std::string {
        if (suffixes.empty()) return symbols;
        std::string text;
        for (std::uint32_t lane = 0; lane < symbols.size(); ++lane) {
            text += symbols[lane];
            if (const auto found = suffixes.find({line, lane}); found != suffixes.end())
                text += found->second;
        }
        return text;
    }
    // StepMania's column for an autokeysound: the one it was imported from when
    // that cell is free, else the first free column of the row.
    auto autokeysound_column(std::size_t measure, std::uint64_t row, std::string_view spelling)
        -> std::optional<std::uint32_t> {
        const auto lanes = static_cast<std::uint32_t>(layout.lanes.size());
        const auto free_at = [&](std::uint32_t column) {
            return !occupied.contains({measure, row, column});
        };
        const auto marker = spelling.find("column ");
        if (marker != std::string_view::npos) {
            const auto digits = std::string(spelling.substr(marker + 7));
            if (const auto value = keysound_table_t::digits_value(digits);
                value && *value < lanes && free_at(static_cast<std::uint32_t>(*value)))
                return static_cast<std::uint32_t>(*value);
        }
        for (std::uint32_t column = 0; column < lanes; ++column)
            if (free_at(column)) return column;
        return std::nullopt;
    }
    void place_autokeysound(const bgm_event_t& event) {
        const auto suffix = keysounds.suffix(event.sound, event.provenance.source_spelling);
        if (!event.sound || suffix.empty()) return;
        const auto absolute = absolute_row_for(chart, event.position);
        const auto measure = absolute ? static_cast<std::size_t>(*absolute / divisions) : 0;
        const auto column = absolute ? autokeysound_column(measure, *absolute % divisions,
                                                          event.provenance.source_spelling)
                                     : std::nullopt;
        if (!column || !put_cell(event.position, *column, 'K', suffix)) ++dropped_autokeysounds;
    }
    void place_autokeysounds() {
        for (const auto& measure : chart.measures)
            for (const auto& event : measure.bgm_events) place_autokeysound(event);
        if (dropped_autokeysounds != 0)
            diagnostics.push_back({diagnostic_severity_t::warning,
                stepmania_write_diagnostic_code_t::unsupported_feature,
                std::to_string(dropped_autokeysounds) +
                    " BGM event(s) were not written because no StepMania column was free at "
                    "their row", "NOTES"});
    }
    auto render_measure(std::size_t measure, std::string& output) -> bool {
        const auto rows = required_rows(by_measure[measure]);
        if (!rows) return false;
        std::vector<std::string> cells(static_cast<std::size_t>(*rows),
                                       std::string(layout.lanes.size(), '0'));
        std::map<std::pair<std::size_t, std::uint32_t>, std::string> suffixes;
        for (const auto& event : by_measure[measure]) {
            const auto row = checked_math::multiply_divide_exact(event.row, *rows, divisions);
            if (!row || *row >= *rows) {
                report(stepmania_write_diagnostic_code_t::invalid_note_layout,
                       "Note row cannot be represented on the emitted StepMania measure grid");
                return false;
            }
            auto& cell = cells[*row][event.lane];
            if (cell != '0') {
                report(stepmania_write_diagnostic_code_t::invalid_note_layout,
                       "Two note events collide in one StepMania lane cell");
                return false;
            }
            cell = event.symbol;
            if (!event.suffix.empty())
                suffixes.emplace(std::pair{static_cast<std::size_t>(*row), event.lane},
                                 event.suffix);
        }
        for (std::size_t line = 0; line < cells.size(); ++line) {
            const auto row = with_suffixes(cells[line], line, suffixes);
            if (output.size() > max_bytes || row.size() + 1 > max_bytes - output.size()) {
                report(stepmania_write_diagnostic_code_t::output_limit,
                       "StepMania note map exceeds the configured output byte limit");
                return false;
            }
            output += row + "\n";
        }
        return true;
    }
    auto build() -> std::optional<std::string> {
        for (const auto& measure : chart.measures)
            for (const auto& note : measure.notes)
                if (!append_note(note)) return std::nullopt;
        place_autokeysounds();
        std::string output;
        for (std::size_t measure = 0; measure < by_measure.size(); ++measure) {
            if (measure != 0) output += ",\n";
            if (!render_measure(measure, output)) return std::nullopt;
        }
        return output;
    }
};

} // namespace

auto note_map_text(const chart_document_t& chart,
                   std::vector<stepmania_write_diagnostic_t>& diagnostics,
                   std::size_t max_rows_per_measure, std::size_t max_output_bytes,
                   const keysound_table_t& keysounds)
    -> std::optional<std::string> {
    if (chart.lane_layouts.empty()) {
        diagnostics.push_back({diagnostic_severity_t::error,
            stepmania_write_diagnostic_code_t::invalid_note_layout,
            "Chart has no StepMania lane layout", "NOTES"});
        return std::nullopt;
    }
    const auto& layout = chart.lane_layouts.front().layout;
    if (layout.lanes.empty() || layout.lanes.size() > 10) {
        diagnostics.push_back({diagnostic_severity_t::error,
            stepmania_write_diagnostic_code_t::invalid_note_layout,
            "StepMania note maps require between one and ten lanes", "NOTES"});
        return std::nullopt;
    }
    const auto changing_layout = std::ranges::any_of(chart.lane_layouts, [&](const auto& segment) {
        return segment.layout.lanes.size() != layout.lanes.size() ||
            std::ranges::any_of(segment.layout.lanes, [&](const auto& lane) {
                return layout.find(lane.id) ==
                       nullptr;
            });
    });
    if (changing_layout) {
        diagnostics.push_back({diagnostic_severity_t::error,
            stepmania_write_diagnostic_code_t::invalid_note_layout,
            "Changing lane layouts are not representable by one StepMania chart", "NOTES"});
        return std::nullopt;
    }
    if (std::ranges::any_of(chart.measures, [](const auto& measure) {
            return measure.definition.length != rational_t{1, 1};
        })) {
        diagnostics.push_back({diagnostic_severity_t::error,
            stepmania_write_diagnostic_code_t::unsupported_feature,
            "Nonstandard measure lengths are not representable in StepMania note maps", "NOTES"});
        return std::nullopt;
    }
    const auto divisions = chart.divisions_per_standard_measure;
    if (divisions == 0 || chart.measures.size() > 65'536 ||
        chart.measures.size() > max_output_bytes) {
        diagnostics.push_back({diagnostic_severity_t::error,
            divisions == 0 ? stepmania_write_diagnostic_code_t::invalid_note_layout
                            : stepmania_write_diagnostic_code_t::output_limit,
            divisions == 0 ? "Chart has zero editor divisions per measure"
                           : "Chart measure count exceeds the StepMania writer cap", "NOTES"});
        return std::nullopt;
    }
    note_map_builder_t builder{.chart = chart, .layout = layout, .diagnostics = diagnostics,
        .max_rows = max_rows_per_measure, .max_bytes = max_output_bytes, .divisions = divisions,
        .by_measure = std::vector<std::vector<note_map_builder_t::cell_event_t>>(
            std::max<std::size_t>(1, chart.measures.size())),
        .keysounds = keysounds};
    return builder.build();
}

} // namespace wormedit::stepmania_detail
