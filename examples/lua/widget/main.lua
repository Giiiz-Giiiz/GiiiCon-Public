-- Clock widget (#10): a small home widget. Until the shell hosts widgets (#22 / #23) it
-- runs as a full-screen app; it only draws when the minute changes.
local gfx = giii.gfx
local last

local function draw()
  local t = giii.time.ms() // 1000
  local minute = t // 60
  if minute == last then return end
  last = minute
  gfx.clear(gfx.rgb(14, 18, 30))
  gfx.text(120, 110, ("%02d:%02d"):format((minute // 60) % 24, minute % 60), 0xFFFF)
  gfx.text(96, 130, "since start", gfx.rgb(150, 160, 180))
  gfx.present()
end

giii.timer.every(1000, draw)
giii.on("foreground", function() last = nil; draw() end)
draw()
