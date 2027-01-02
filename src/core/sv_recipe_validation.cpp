#include <wormedit/core/rational.h>
#include <wormedit/core/resource_file_copy.h>
#include <wormedit/core/sv_recipe.h>
#include "sv_recipe_curve.h"
#include "sv_recipe_sampling.h"
#include "text_util.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <set>
#include <string>
#include <string_view>

namespace wormedit {

using sv_recipe_detail::fixed_emission_count;
using sv_recipe_detail::is_valid_curve_result;
using sv_recipe_detail::offset_for_fraction;
using sv_recipe_detail::offset_for_fraction_sum;
using sv_recipe_detail::recipe_range;
using sv_recipe_detail::reject;

namespace {

constexpr long double maximum_parameter_magnitude = 1'000'000.0L;
constexpr std::uint64_t maximum_parameter_denominator = 1'000'000'000ULL;

auto is_valid_bounded_rational(signed_rational_t value, long double maximum) -> bool {
    if (value.denominator == 0 || value.denominator > maximum_parameter_denominator) {
        return false;
    }
    const auto number = to_long_double(value);
    return std::isfinite(number) && std::abs(number) <= maximum;
}

auto is_valid_recipe_enum_domains(const sv_recipe_t& recipe, diagnostic_list_t& diagnostics) -> bool {
    const auto valid =
        is_known_sv_recipe_output(recipe.output) &&
        static_cast<unsigned int>(recipe.curve) <=
            static_cast<unsigned int>(sv_recipe_curve_t::lua_expression) &&
        static_cast<unsigned int>(recipe.sampling.mode) <=
            static_cast<unsigned int>(sv_recipe_sampling_mode_t::adaptive) &&
        static_cast<unsigned int>(recipe.repeat.kind) <=
            static_cast<unsigned int>(sv_recipe_repeat_kind_t::each_note) &&
        static_cast<unsigned int>(recipe.after_end) <=
            static_cast<unsigned int>(sv_recipe_after_end_t::keep_last);
    if (!valid) {
        reject(diagnostics, diagnostic_code_t::invalid_id,
               "SV recipe contains an unknown output, curve, sampling mode, repeat, or after-end choice");
    }
    return valid;
}

auto is_valid_recipe_parameters(const sv_recipe_parameters_t& params) -> bool {
    return is_valid_bounded_rational(params.value_from, maximum_parameter_magnitude) &&
           is_valid_bounded_rational(params.value_to, maximum_parameter_magnitude) &&
           is_valid_bounded_rational(params.shape, maximum_parameter_magnitude) &&
           is_valid_bounded_rational(params.bump_start, maximum_parameter_magnitude) &&
           is_valid_bounded_rational(params.bump_length, maximum_parameter_magnitude) &&
           is_valid_bounded_rational(params.bump_x, maximum_parameter_magnitude) &&
           is_valid_bounded_rational(params.bump_y, maximum_parameter_magnitude);
}

void validate_bump_region(const sv_recipe_t& recipe, std::uint64_t span,
                          diagnostic_list_t& diagnostics) {
    if (recipe.curve != sv_recipe_curve_t::bump) {
        return;
    }
    const auto begin = to_long_double(recipe.parameters.bump_start);
    const auto length = to_long_double(recipe.parameters.bump_length);
    if (begin < 0.0L || length <= 0.0L || begin + length > 1.0L) {
        reject(diagnostics, diagnostic_code_t::invalid_rational,
               "bump region must be a positive subrange of normalized [0, 1]");
        return;
    }
    // Repeats differ in length, so each one rounds its bump to its own rows.
    if (recipe.repeat.is_active()) return;
    const auto begin_offset = offset_for_fraction(span, recipe.parameters.bump_start);
    if (!begin_offset || recipe.parameters.bump_start.numerator < 0 ||
        recipe.parameters.bump_length.numerator < 0) {
        reject(diagnostics, diagnostic_code_t::invalid_rational,
               "bump boundaries cannot be represented exactly on the chart grid");
        return;
    }
    if (!offset_for_fraction_sum(span, recipe.parameters.bump_start,
                                 recipe.parameters.bump_length)) {
        reject(diagnostics, diagnostic_code_t::invalid_rational,
               "bump boundaries cannot be represented exactly on the chart grid");
    }
}

void validate_transition(const sv_recipe_t& recipe, diagnostic_list_t& diagnostics) {
    const auto& duration = recipe.transition_duration;
    if (recipe.output == sv_recipe_output_t::speeds) {
        if (!duration.has_value() || !recipe.transition_is_seconds.has_value() ||
            duration->denominator == 0 ||
            duration->numerator > maximum_parameter_denominator ||
            duration->denominator > maximum_parameter_denominator ||
            to_long_double(*duration) >
                maximum_parameter_magnitude) {
            reject(diagnostics, diagnostic_code_t::invalid_rational,
                   "SPEEDS recipe requires a bounded transition duration and beat/time mode");
        }
        return;
    }
    if (duration.has_value() || recipe.transition_is_seconds.has_value()) {
        reject(diagnostics, diagnostic_code_t::invalid_rational,
               "transition settings are only valid for SPEEDS recipes");
    }
}

// Count places points at equal steps, so count - 1 must divide the range's rows. Name the
// nearest counts that fit, so the charter knows what to type instead.
auto uneven_point_count_message(std::uint32_t count, std::uint64_t span) -> std::string {
    if (count < 2 || count > maximum_sv_recipe_sample_points)
        return "Count must be between 2 and " + std::to_string(maximum_sv_recipe_sample_points) + " points.";
    const auto fits = [&](std::uint64_t candidate) { return candidate >= 2 && span % (candidate - 1) == 0; };
    std::optional<std::uint64_t> below, above;
    for (auto candidate = std::uint64_t{count} - 1; candidate >= 2 && !below; --candidate)
        if (fits(candidate)) below = candidate;
    for (auto candidate = std::uint64_t{count} + 1; candidate <= maximum_sv_recipe_sample_points && !above; ++candidate)
        if (fits(candidate)) above = candidate;
    std::string message = std::to_string(count) + " points cannot be spaced evenly across this range. Try ";
    if (below && above) message += std::to_string(*below) + " or " + std::to_string(*above) + " points";
    else message += std::to_string(below.value_or(above.value_or(2))) + " points";
    return message + ", or set Points to Grid.";
}

void validate_sampling(const sv_recipe_t& recipe, std::uint64_t span,
                       diagnostic_list_t& diagnostics) {
    const auto& sampling = recipe.sampling;
    if (sampling.mode == sv_recipe_sampling_mode_t::fixed) {
        if (sampling.fixed_point_count.has_value() == sampling.fixed_step_rows.has_value()) {
            reject(diagnostics, diagnostic_code_t::invalid_resolution,
                   "fixed SV sampling requires exactly one point count or row step");
        } else if (sampling.fixed_point_count.has_value()) {
            const auto count = *sampling.fixed_point_count;
            if (count < 2 || count > maximum_sv_recipe_sample_points ||
                (!recipe.repeat.is_active() && span % static_cast<std::uint64_t>(count - 1) != 0)) {
                reject(diagnostics, diagnostic_code_t::invalid_resolution,
                       uneven_point_count_message(count, span));
            }
        } else if (*sampling.fixed_step_rows == 0 ||
                   *sampling.fixed_step_rows > maximum_parameter_denominator ||
                   (!recipe.repeat.is_active() &&
                    span / *sampling.fixed_step_rows +
                            static_cast<std::uint64_t>(span % *sampling.fixed_step_rows != 0) + 1 >
                        maximum_sv_recipe_sample_points)) {
            reject(diagnostics, diagnostic_code_t::invalid_resolution,
                   "fixed SV row step must be positive and bounded");
        }
    } else if (sampling.fixed_point_count.has_value() || sampling.fixed_step_rows.has_value() ||
               sampling.max_points < 2 ||
               sampling.max_points > maximum_sv_recipe_sample_points ||
               !is_valid_bounded_rational(sampling.tolerance, 1'000.0L) ||
               to_long_double(sampling.tolerance) <= 0.0L) {
        reject(diagnostics, diagnostic_code_t::invalid_resolution,
               "adaptive SV sampling requires tolerance > 0 and a point cap in 2..4096");
    }
    if (sampling.max_points < 2 || sampling.max_points > maximum_sv_recipe_sample_points) {
        reject(diagnostics, diagnostic_code_t::invalid_resolution,
               "SV recipe point cap must be in 2..4096");
    }
}

void validate_repeat(const sv_recipe_t& recipe, diagnostic_list_t& diagnostics) {
    if (!recipe.repeat.is_active()) return;
    const auto& beats = recipe.repeat.beats;
    if (recipe.repeat.has_length() &&
        (beats.numerator == 0 || beats.denominator == 0 ||
         beats.numerator > maximum_parameter_denominator || beats.denominator > maximum_parameter_denominator))
        reject(diagnostics, diagnostic_code_t::invalid_rational, "A repeat needs a length above 0 beats");
    if (!recipe.impulses.empty())
        reject(diagnostics, diagnostic_code_t::unsupported_feature, "Impulses cannot be used with Repeat");
    if (recipe.lua && recipe.lua->mode == sv_recipe_lua_mode_t::ordered)
        reject(diagnostics, diagnostic_code_t::unsupported_feature, "Ordered Lua curves cannot be used with Repeat");
}

constexpr std::size_t maximum_expression_source_bytes = 16 * 1024;

// The expression source belongs to the lua_expression curve alone, bounded and free of NUL bytes.
void validate_expression_source(const sv_recipe_t& recipe, diagnostic_list_t& diagnostics) {
    const bool is_expression = recipe.curve == sv_recipe_curve_t::lua_expression;
    if (!is_expression && !recipe.expression_source.empty()) {
        reject(diagnostics, diagnostic_code_t::invalid_id,
               "only a Lua expression SV recipe may carry expression source");
    }
    if (is_expression && (recipe.expression_source.empty() ||
                          !text_util::is_valid_bounded_text(recipe.expression_source, maximum_expression_source_bytes))) {
        reject(diagnostics, diagnostic_code_t::invalid_id,
               "a Lua expression SV recipe needs 1 to 16384 non-NUL bytes of source");
    }
}

auto is_lua_identifier(std::string_view name) -> bool {
    const auto initial = [](char byte) {
        return (byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z') || byte == '_';
    };
    return !name.empty() && name.size() <= 128 && initial(name.front()) &&
        std::ranges::all_of(name, [&](char byte) {
            return initial(byte) || (byte >= '0' && byte <= '9');
        });
}

auto is_lua_content_hash(std::string_view hash) -> bool {
    return hash.empty() || text_util::is_sha256_digest(hash);
}

auto is_lua_source_reference(const std::filesystem::path& path) -> bool {
    const auto text = text_util::path_utf8(path);
    return !text.empty() && text_util::is_valid_bounded_text(text, 4096) &&
        text.find('\\') == std::string::npos && text.find(':') == std::string::npos &&
        export_asset_directory(path).has_value();
}

void validate_lua_parameters(const sv_recipe_lua_t& lua, diagnostic_list_t& diagnostics) {
    std::set<std::string_view> names;
    if (lua.parameters.size() > 256 || lua.inputs.size() > 256) {
        reject(diagnostics, diagnostic_code_t::invalid_id, "Lua recipes allow at most 256 parameters and inputs");
        return;
    }
    for (const auto& parameter : lua.parameters) {
        if (!is_lua_identifier(parameter.name) || !names.insert(parameter.name).second ||
            !is_valid_bounded_rational(parameter.value, maximum_parameter_magnitude)) {
            reject(diagnostics, diagnostic_code_t::invalid_rational,
                "Lua parameters need unique identifiers and bounded rational values");
        }
    }
    std::set<std::uint64_t> assets;
    for (const auto& input : lua.inputs) {
        if (!input.asset || !assets.insert(input.asset.value).second ||
            input.content_hash.empty() || !is_lua_content_hash(input.content_hash)) {
            reject(diagnostics, diagnostic_code_t::invalid_id,
                "Lua inputs need unique nonzero asset IDs and 64 hexadecimal hash characters");
        }
    }
}

void validate_lua_cycles(const sv_recipe_t& recipe, std::uint64_t span,
    diagnostic_list_t& diagnostics) {
    const auto& lua = *recipe.lua;
    if (lua.mode == sv_recipe_lua_mode_t::pure) {
        if (!lua.cycles.empty()) reject(diagnostics, diagnostic_code_t::invalid_resolution,
            "pure Lua recipes cannot declare ordered cycles");
        return;
    }
    if (recipe.sampling.mode != sv_recipe_sampling_mode_t::fixed || lua.cycles.empty() ||
        lua.cycles.size() > maximum_sv_recipe_sample_points) {
        reject(diagnostics, diagnostic_code_t::invalid_resolution,
            "ordered Lua recipes need fixed sampling and a bounded nonempty cycle plan");
        return;
    }
    std::uint64_t count{};
    for (const auto& cycle : lua.cycles) {
        if (cycle.emission_count == 0 || cycle.emission_count > maximum_sv_recipe_sample_points) {
            reject(diagnostics, diagnostic_code_t::invalid_resolution, "Lua cycles need 1 to 4096 emissions");
            return;
        }
        count += cycle.emission_count;
    }
    if (count != fixed_emission_count(recipe, span)) reject(diagnostics,
        diagnostic_code_t::invalid_resolution, "Lua cycle emissions must exactly partition the fixed schedule");
}

void validate_lua_descriptor(const sv_recipe_t& recipe, std::uint64_t span,
    diagnostic_list_t& diagnostics) {
    if (!recipe.lua) return;
    const auto& lua = *recipe.lua;
    if (recipe.curve != sv_recipe_curve_t::lua_expression || lua.api_version != 1 ||
        static_cast<unsigned int>(lua.mode) > static_cast<unsigned int>(sv_recipe_lua_mode_t::ordered)) {
        reject(diagnostics, diagnostic_code_t::invalid_id, "Lua descriptor needs a Lua recipe, API version 1 and a valid execution mode");
        return;
    }
    if ((!lua.entry_point.empty() && !is_lua_identifier(lua.entry_point)) ||
        !is_lua_content_hash(lua.source_hash) ||
        (lua.source_reference && !is_lua_source_reference(*lua.source_reference))) {
        reject(diagnostics, diagnostic_code_t::invalid_id, "Lua entry point, source reference or source hash is invalid");
    }
    validate_lua_parameters(lua, diagnostics);
    if (diagnostics.empty()) validate_lua_cycles(recipe, span, diagnostics);
}

void validate_impulses(const sv_recipe_t& recipe, std::uint64_t span, diagnostic_list_t& diagnostics) {
    if (recipe.impulses.size() > maximum_sv_recipe_impulses) {
        reject(diagnostics, diagnostic_code_t::invalid_resolution, "SV recipes allow at most 256 structural impulses");
        return;
    }
    if (!recipe.impulses.empty() && recipe.output == sv_recipe_output_t::speeds &&
        recipe.transition_duration && recipe.transition_duration->numerator != 0)
        reject(diagnostics, diagnostic_code_t::invalid_rational,
            "SV impulse boxes require instantaneous SPEEDS transitions");
    const auto width = recipe.finite_box_width_milliseconds;
    if (width.numerator == 0 || width.numerator > maximum_parameter_denominator ||
        width.denominator == 0 || width.denominator > maximum_parameter_denominator) {
        reject(diagnostics, diagnostic_code_t::invalid_rational, "SV impulse box width must be a bounded positive exact millisecond rational");
    }
    for (const auto& impulse : recipe.impulses) {
        const auto offset = offset_for_fraction(span, impulse.at);
        if (!offset || *offset >= span || !is_valid_bounded_rational(impulse.area, maximum_parameter_magnitude))
            reject(diagnostics, diagnostic_code_t::invalid_rational,
                "SV impulse needs an exact grid position in [0,1) and a bounded signed normalized-p area");
    }
}

void validate_curve_outputs(const sv_recipe_t& recipe, diagnostic_list_t& diagnostics) {
    const auto& params = recipe.parameters;
    if (recipe.curve == sv_recipe_curve_t::constant &&
        !is_valid_curve_result(to_long_double(params.value_from), recipe.output)) {
        reject(diagnostics, diagnostic_code_t::invalid_rational,
               "constant SV recipe value is invalid for its output family");
    }
    if ((recipe.curve == sv_recipe_curve_t::linear ||
         recipe.curve == sv_recipe_curve_t::exponential) &&
        (!is_valid_curve_result(to_long_double(params.value_from), recipe.output) ||
         !is_valid_curve_result(to_long_double(params.value_to), recipe.output))) {
        reject(diagnostics, diagnostic_code_t::invalid_rational,
               "SV recipe endpoints are invalid for its output family");
    }
    if (recipe.curve == sv_recipe_curve_t::bump &&
        (!is_valid_curve_result(to_long_double(params.bump_x), recipe.output) ||
         !is_valid_curve_result(to_long_double(params.bump_y), recipe.output))) {
        reject(diagnostics, diagnostic_code_t::invalid_rational,
               "bump values are invalid for its output family");
    }
}

auto validate_postprocess(const sv_recipe_t& recipe) -> diagnostic_list_t {
    if (recipe.postprocess.size() > maximum_sv_recipe_postprocess_stages)
        return {error(diagnostic_code_t::invalid_resolution, "SV postprocess stage cap exceeded")};
    for (const auto& stage : recipe.postprocess) {
        if (static_cast<unsigned>(stage.kind) > static_cast<unsigned>(sv_recipe_postprocess_kind_t::balance_bump) ||
            static_cast<unsigned>(stage.mode) > static_cast<unsigned>(sv_recipe_normalization_t::preserve_average) ||
            static_cast<unsigned>(stage.solve) > static_cast<unsigned>(sv_recipe_bump_solve_t::x) ||
            !is_valid_bounded_rational(stage.value, maximum_parameter_magnitude))
            return {error(diagnostic_code_t::invalid_rational, "Invalid SV postprocess stage")};
        if (stage.kind == sv_recipe_postprocess_kind_t::balance_bump &&
            (recipe.curve != sv_recipe_curve_t::bump || to_long_double(recipe.parameters.bump_length) >= 1))
            return {error(diagnostic_code_t::invalid_rational, "Balancing requires a finite bump and a nonempty remainder")};
        if (stage.kind == sv_recipe_postprocess_kind_t::normalize &&
            stage.mode == sv_recipe_normalization_t::preserve_distance && stage.value.numerator < 0)
            return {error(diagnostic_code_t::invalid_rational, "Distance normalization needs a nonnegative target")};
    }
    return {};
}

} // namespace

auto sv_recipe_postprocess_t::label() const -> std::string_view {
    switch (kind) {
    case sv_recipe_postprocess_kind_t::multiply: return "Multiply";
    case sv_recipe_postprocess_kind_t::normalize:
        switch (mode) {
        case sv_recipe_normalization_t::preserve_displacement: return "Normalize displacement";
        case sv_recipe_normalization_t::preserve_distance: return "Normalize distance";
        case sv_recipe_normalization_t::preserve_average: return "Normalize average";
        }
        break;
    case sv_recipe_postprocess_kind_t::balance_bump:
        return solve == sv_recipe_bump_solve_t::x ? "Balance bump: solve X" : "Balance bump: solve Y";
    }
    return {};
}

auto validate_sv_recipe(const chart_document_t& chart, const sv_recipe_t& recipe)
    -> diagnostic_list_t {
    diagnostic_list_t diagnostics;
    if (!recipe.id) {
        reject(diagnostics, diagnostic_code_t::invalid_id,
               "SV recipe must have a non-zero stable ID");
    }
    if (recipe.name.empty() || !text_util::is_valid_bounded_text(recipe.name, 256)) {
        reject(diagnostics, diagnostic_code_t::invalid_id,
               "SV recipe name must contain 1 to 256 non-NUL bytes");
    }
    if (!is_valid_recipe_enum_domains(recipe, diagnostics)) {
        return diagnostics;
    }

    const auto index_result = measure_index_t::from(chart);
    if (!index_result) {
        return index_result.error();
    }
    const auto& index = *index_result;
    const auto range = recipe_range(recipe, index);
    if (!range) {
        reject(diagnostics, diagnostic_code_t::invalid_hold,
               "SV recipe range must be an increasing interval inside the chart grid");
        return diagnostics;
    }
    const auto span = range->end - range->begin;
    if (!is_valid_recipe_parameters(recipe.parameters)) {
        reject(diagnostics, diagnostic_code_t::invalid_rational,
               "SV recipe parameters require bounded finite rational values");
        return diagnostics;
    }
    if (recipe.curve == sv_recipe_curve_t::exponential &&
        std::abs(to_long_double(recipe.parameters.shape)) > 32.0L) {
        reject(diagnostics, diagnostic_code_t::invalid_rational,
               "exponential SV recipe shape must be between -32 and 32");
    }
    validate_bump_region(recipe, span, diagnostics);
    validate_expression_source(recipe, diagnostics);
    validate_transition(recipe, diagnostics);
    validate_sampling(recipe, span, diagnostics);
    validate_repeat(recipe, diagnostics);
    validate_curve_outputs(recipe, diagnostics);
    validate_lua_descriptor(recipe, span, diagnostics);
    validate_impulses(recipe, span, diagnostics);
    const auto stages = validate_postprocess(recipe);
    diagnostics.insert(diagnostics.end(), stages.begin(), stages.end());
    return diagnostics;
}

} // namespace wormedit
