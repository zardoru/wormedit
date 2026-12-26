-- Bar lines rise up the playfield, frame by frame, while the song plays on.
local function number(name, default) return tonumber(generator.parameters[name]) or default end
local from = number('from', 2000)     -- milliseconds into the song
local frames = number('frames', 40)
local lines = {}

for i = 1, frames do
  for _ = 1, 7 do lines[#lines + 1] = {ms = 1, bpm = 0.1} end   -- seven bar lines, almost stopped
  lines[#lines + 1] = {ms = 1, bpm = 40 * i}                    -- how far apart this frame draws them
  lines[#lines + 1] = {ms = 2, bpm = 60000}                     -- jump past them to the next frame
end

return {timing = {{from_ms = from, lines = lines}}}
