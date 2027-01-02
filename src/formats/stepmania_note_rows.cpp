#include "stepmania_note_rows.h"

#include "../core/checked_math.h"
#include "../core/text_util.h"
#include "stepmania_source.h"
#include "stepmania_text.h"
#include <wormedit/formats/stepmania.h>

#include <algorithm>
#include <utility>

namespace wormedit::stepmania_detail {

namespace {

auto note_rows_in_measure(std::string_view source, std::uint32_t lanes)
    -> std::vector<std::string_view> {
    std::vector<std::string_view> rows;
    std::size_t begin{};
    while (begin <= source.size()) {
        const auto end = source.find_first_of("\r\n", begin);
        const auto row = trim(source.substr(begin,
            end == std::string_view::npos ? source.size() - begin : end - begin));
        if (!row.empty()) rows.push_back(row);
        if (end == std::string_view::npos) break;
        begin = end + 1;
    }
    if (rows.empty()) rows.push_back(std::string_view{"0000000000"}.substr(0, lanes));
    return rows;
}

struct note_cell_text_t {
    char symbol{};
    std::string_view index_digits;
};

struct normalized_row_t {
    std::string symbols;
    // Digit text of each cell's `[n]` suffix; empty when no cell in the row has one.
    std::vector<std::string> suffixes;
};

auto read_cell_index(std::string_view source, std::size_t& at, std::size_t source_order)
    -> std::string_view {
    const auto close = source.find(']', at);
    if (close == std::string_view::npos)
        fail(stepmania_parse_diagnostic_code_t::invalid_notes,
             "Note row has an unterminated keysound index", source_order);
    const auto digits = source.substr(at + 1, close - at - 1);
    if (digits.empty() || !std::ranges::all_of(digits, [](char digit) {
            return digit >= '0' && digit <= '9';
        }))
        fail(stepmania_parse_diagnostic_code_t::invalid_notes,
             "Note row keysound index must be decimal digits", source_order);
    at = close + 1;
    return digits;
}

auto split_note_cells(std::string_view source, std::size_t source_order)
    -> std::vector<note_cell_text_t> {
    std::vector<note_cell_text_t> cells;
    cells.reserve(source.size());
    std::size_t at{};
    while (at < source.size()) {
        note_cell_text_t cell{.symbol = source[at++]};
        if (at < source.size() && source[at] == '[')
            cell.index_digits = read_cell_index(source, at, source_order);
        cells.push_back(cell);
    }
    return cells;
}

auto normalize_note_row(std::string_view source, std::uint32_t lanes, std::size_t source_order)
    -> normalized_row_t {
    const auto cells = split_note_cells(source, source_order);
    if (cells.size() != lanes)
        fail(stepmania_parse_diagnostic_code_t::invalid_notes,
             "Note row column count does not match the declared step type", source_order);
    normalized_row_t result;
    result.symbols.reserve(lanes);
    for (const auto& cell : cells) {
        const auto symbol = text_util::ascii_upper(cell.symbol);
        if (symbol != '0' && symbol != '1' && symbol != '2' && symbol != '3' && symbol != '4' &&
            symbol != 'M' && symbol != 'L' && symbol != 'F' && symbol != 'K')
            fail(stepmania_parse_diagnostic_code_t::invalid_notes,
                 "Note map contains an unsupported StepMania note symbol", source_order);
        result.symbols.push_back(symbol);
    }
    if (std::ranges::any_of(cells, [](const auto& cell) { return !cell.index_digits.empty(); }))
        for (const auto& cell : cells)
            result.suffixes.emplace_back(cell.index_digits);
    return result;
}

auto note_row_position(std::size_t row_index, std::size_t row_count, std::uint64_t divisions,
                       std::size_t source_order) -> std::uint64_t {
    const auto local = checked_math::multiply_divide_exact(static_cast<std::uint64_t>(row_index), divisions,
                                              static_cast<std::uint64_t>(row_count));
    if (!local || *local >= divisions)
        fail(stepmania_parse_diagnostic_code_t::position_not_representable,
             "Note row spacing cannot be represented on the selected editor grid", source_order);
    return *local;
}

auto parse_measure_rows(std::string_view raw_measure, std::uint32_t lanes,
                        std::uint64_t divisions, std::size_t max_events,
                        std::size_t& event_count, std::size_t source_order)
    -> std::vector<note_row_t> {
    const auto rows = note_rows_in_measure(raw_measure, lanes);
    std::vector<note_row_t> result;
    result.reserve(rows.size());
    for (std::size_t index = 0; index < rows.size(); ++index) {
        auto row = normalize_note_row(rows[index], lanes, source_order);
        const auto position = note_row_position(index, rows.size(), divisions, source_order);
        result.push_back({position, index + 1, std::move(row.symbols), std::move(row.suffixes)});
        event_count += static_cast<std::size_t>(std::ranges::count_if(
            result.back().symbols, [](char symbol) { return symbol != '0'; }));
        if (event_count > max_events)
            fail(stepmania_parse_diagnostic_code_t::event_limit,
                 "StepMania note map exceeds the configured event limit", source_order);
    }
    return result;
}

} // namespace

auto parse_row_map(std::string_view source, std::uint32_t lanes, std::uint64_t divisions,
                   std::size_t max_measures, std::size_t max_events, std::size_t source_order)
    -> std::vector<std::vector<note_row_t>> {
    const auto measures = split(source, ',');
    if (measures.size() > max_measures)
        fail(stepmania_parse_diagnostic_code_t::measure_limit,
             "StepMania note map exceeds the configured measure limit", source_order);
    std::vector<std::vector<note_row_t>> output;
    output.reserve(measures.size());
    std::size_t event_count{};
    for (const auto raw : measures)
        output.push_back(parse_measure_rows(raw, lanes, divisions, max_events, event_count,
                                            source_order));
    return output;
}

} // namespace wormedit::stepmania_detail
