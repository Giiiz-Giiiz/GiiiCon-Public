-- A Home widget (#25): 96x64 pixels, ticked at its fps only while Home is on screen.
local gfx = giii.gfx
local w, h = gfx.size()
local taps = 0

local function draw()
  gfx.clear(gfx.rgb(20, 20, 40))
  gfx.text(6, 6, "taps", 0xFFFF)
  gfx.text(6, 26, tostring(taps), 0xFFE0)
  gfx.present()
end

giii.on("tick", draw)
giii.on("input", function(e)
  if e.kind == "touch" and e.phase == "up" then taps = taps + 1 draw() end
end)
draw()
