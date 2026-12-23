-- An app with an optional feature (#26): with a light sensor (any provider of "sensor.light",
-- such as the BH1750 driver) it shows the light level; without one it still starts, and the
-- owner sets the level by hand on a slider instead.
local gfx = giii.gfx
local w, h = gfx.size()
local manual = 50

local function draw()
  gfx.clear(gfx.rgb(15, 15, 25))
  local s = giii.devices.find("sensor.light")
  local level, label
  if s and s.value then
    level = math.min(100, s.value[1] / 10)
    label = string.format("%s: %.0f %s (%d ms ago)", s.name, s.value[1], s.unit, s.age_ms or 0)
  else
    level = manual
    label = "No light sensor: drag to set the level"
  end
  gfx.text(8, 8, label, 0xFFFF, w - 16)
  gfx.fill(8, 60, (w - 16) * level // 100, 40, gfx.rgb(255, 200, 0))
  gfx.rect(8, 60, w - 16, 40, 0xFFFF)
  gfx.present()
end

giii.on("input", function(e)
  if (e.kind == "touch" or e.kind == "pointer") and e.x and not giii.devices.find("sensor.light") then
    manual = math.max(0, math.min(100, (e.x - 8) * 100 // (w - 16)))
    draw()
  end
end)
giii.timer.every(500, draw)
giii.on("foreground", draw)
draw()
