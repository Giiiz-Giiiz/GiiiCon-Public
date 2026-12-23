-- Music widget (#25): play / pause and next on Home, 192x64. Plays a short tune with
-- giii.audio.tone so the sample needs no audio files.
local gfx = giii.gfx
local w, h = gfx.size()
local tracks = {"Morning", "Rain", "Arcade"}
local track, playing, beat = 1, false, 0
local notes = {523, 659, 784, 659}

local function draw()
  gfx.clear(gfx.rgb(20, 20, 32))
  gfx.text(8, 6, tracks[track], 0xFFFF)
  gfx.text(8, 22, playing and "playing" or "paused", gfx.rgb(150, 160, 180))
  gfx.fill(w - 88, h - 30, 36, 24, gfx.rgb(60, 140, 255))            -- play / pause
  gfx.text(w - 82, h - 24, playing and "||" or ">", 0xFFFF)
  gfx.fill(w - 44, h - 30, 36, 24, gfx.rgb(80, 80, 110))             -- next
  gfx.text(w - 38, h - 24, ">>", 0xFFFF)
  gfx.present()
end

giii.on("tick", function()
  if playing then
    beat = beat % #notes + 1
    giii.audio.tone(notes[beat], 120)
  end
  draw()
end)

giii.on("input", function(e)
  if e.kind ~= "touch" or e.phase ~= "up" then return end
  if e.x >= w - 88 and e.x < w - 52 then playing = not playing end
  if e.x >= w - 44 then track = track % #tracks + 1 end
  draw()
end)

giii.on("suspend", function() playing = false end)   -- off screen: no sound
draw()
