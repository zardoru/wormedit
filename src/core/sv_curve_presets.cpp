#include <wormedit/core/sv_curve_presets.h>

#include <algorithm>
#include <array>

namespace wormedit {
namespace {

constexpr sv_curve_preset_parameter_t amount{
    "amount", "Swing", "How far the speed swings from 1: 1/4 means between 0.75 and 1.25", {1, 4}};
constexpr auto every_hint = "How many beats one repeat lasts";

constexpr std::array wave_parameters{
    amount, sv_curve_preset_parameter_t{"every", "Every (beats)", every_hint, {4, 1}}};
constexpr std::string_view wave_source = R"lua(-- Wave: swings smoothly around normal speed.
return function(p, ctx)
  local measure, set = ctx.measures[1], ctx.parameters
  local period = set.every * measure.row_count / measure.length / 4
  local x = (ctx.absolute_row - ctx.interval.start_row) % period / period
  return 1 + set.amount * math.sin(x * 2 * math.pi)
end
)lua";

constexpr std::array bounce_parameters{
    sv_curve_preset_parameter_t{"low", "Low", "The speed on each beat", {1, 2}},
    sv_curve_preset_parameter_t{"high", "High", "The speed at the top of each bounce", {5, 4}},
    sv_curve_preset_parameter_t{"every", "Every (beats)", every_hint, {1, 1}}};
constexpr std::string_view bounce_source = R"lua(-- Bounce: slow on the beat, fast between beats, like a ball.
return function(p, ctx)
  local measure, set = ctx.measures[1], ctx.parameters
  local period = set.every * measure.row_count / measure.length / 4
  local x = (ctx.absolute_row - ctx.interval.start_row) % period / period
  return set.low + (set.high - set.low) * math.sin(x * math.pi)
end
)lua";

constexpr std::array stutter_parameters{
    sv_curve_preset_parameter_t{"jump", "Jump", "The speed of the jump", {5, 2}},
    sv_curve_preset_parameter_t{"share", "Lasts", "How much of each repeat the jump takes, from 0 to 1", {1, 4}},
    sv_curve_preset_parameter_t{"every", "Every (beats)", every_hint, {1, 1}}};
constexpr std::string_view stutter_source = R"lua(-- Stutter: a jump, then the speed that brings the average back to 1, so notes keep their spacing.
return function(p, ctx)
  local measure, set = ctx.measures[1], ctx.parameters
  local period = set.every * measure.row_count / measure.length / 4
  local x = (ctx.absolute_row - ctx.interval.start_row) % period / period
  if x < set.share then return set.jump end
  return (1 - set.jump * set.share) / (1 - set.share)
end
)lua";

constexpr std::array ramp_parameters{
    sv_curve_preset_parameter_t{"from", "From", "The speed at the start of each repeat", {1, 2}},
    sv_curve_preset_parameter_t{"to", "To", "The speed at the end of each repeat", {3, 2}},
    sv_curve_preset_parameter_t{"bend", "Bend", "1 is a straight line; above 1 starts slow and ends fast", {1, 1}},
    sv_curve_preset_parameter_t{"every", "Every (beats)", every_hint, {4, 1}}};
constexpr std::string_view ramp_source = R"lua(-- Repeating ramp: speeds up (or slows down) again and again.
return function(p, ctx)
  local measure, set = ctx.measures[1], ctx.parameters
  local period = set.every * measure.row_count / measure.length / 4
  local x = (ctx.absolute_row - ctx.interval.start_row) % period / period
  return set.from + (set.to - set.from) * x ^ set.bend
end
)lua";

constexpr std::array random_parameters{
    amount, sv_curve_preset_parameter_t{"seed", "Variation", "Another number gives another pattern", {1, 1}}};
constexpr std::string_view random_source = R"lua(-- Random: a different speed at every point. The same variation always gives the same pattern.
return function(p, ctx)
  local set = ctx.parameters
  local step = ctx.absolute_row - ctx.interval.start_row
  local noise = math.sin(step * 12.9898 + set.seed * 78.233) * 43758.5453
  return 1 + set.amount * (2 * (noise - math.floor(noise)) - 1)
end
)lua";

constexpr std::array steady_parameters{
    sv_curve_preset_parameter_t{"bpm", "Match BPM",
        "The BPM whose scroll speed is kept; 0 keeps the speed at the start of the recipe", {0, 1}}};
constexpr std::string_view steady_source = R"lua(-- Steady speed: undoes what BPM changes do to the scroll speed.
return {
  steady = function(ctx)
    local changes = {}
    for index, event in ipairs(ctx.timing.bpms) do
      changes[index] = {row = event.row, bpm = event.value, index = index}
    end
    table.sort(changes, function(a, b)
      if a.row ~= b.row then return a.row < b.row end
      return a.index < b.index
    end)
    -- The last change at or before the row.
    local function bpm_at(row)
      local low, high = 1, #changes
      while low < high do
        local middle = (low + high + 1) // 2
        if changes[middle].row <= row then low = middle else high = middle - 1 end
      end
      return changes[low].bpm
    end
    local keep = ctx.parameters.bpm
    if keep == 0 then keep = bpm_at(ctx.interval.start_row) end
    return function(p, ctx)
      return keep / bpm_at(ctx.absolute_row)
    end
  end
}
)lua";

constexpr std::array presets{
    sv_curve_preset_definition_t{sv_curve_preset_t::wave, "Wave", wave_parameters, wave_source},
    sv_curve_preset_definition_t{sv_curve_preset_t::bounce, "Bounce", bounce_parameters, bounce_source},
    sv_curve_preset_definition_t{sv_curve_preset_t::stutter, "Stutter", stutter_parameters, stutter_source},
    sv_curve_preset_definition_t{sv_curve_preset_t::ramp, "Repeating ramp", ramp_parameters, ramp_source},
    sv_curve_preset_definition_t{sv_curve_preset_t::random, "Random", random_parameters, random_source},
    sv_curve_preset_definition_t{sv_curve_preset_t::steady, "Steady speed", steady_parameters, steady_source,
                                 "steady"}};

} // namespace

auto sv_curve_preset_definition_t::all() -> std::span<const sv_curve_preset_definition_t> { return presets; }

auto sv_curve_preset_definition_t::find(sv_curve_preset_t id) -> const sv_curve_preset_definition_t* {
    const auto found = std::ranges::find(presets, id, &sv_curve_preset_definition_t::id);
    return found == presets.end() ? nullptr : &*found;
}

auto sv_curve_preset_definition_t::find(std::string_view source) -> const sv_curve_preset_definition_t* {
    const auto found = std::ranges::find(presets, source, &sv_curve_preset_definition_t::source);
    return found == presets.end() ? nullptr : &*found;
}

} // namespace wormedit
