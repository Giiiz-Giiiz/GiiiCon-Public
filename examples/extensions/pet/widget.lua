-- Pet widget (#25): lives on Home, blinks, gets hungry, and is happy when you tap it.
-- It draws into its own 96x64 surface; off screen it gets "suspend" and no ticks.
local gfx = giii.gfx
local w, h = gfx.size()
local frame, food, happy = 0, 5, 0

local function draw()
  gfx.clear(gfx.rgb(30, 40, 60))
  local cx, cy = w // 2, h // 2 - 4
  gfx.fill(cx - 18, cy - 14, 36, 28, gfx.rgb(250, 200, 120))      -- body
  local eye = (frame % 6 == 0) and 1 or 4                           -- blink now and then
  gfx.fill(cx - 10, cy - 6, 4, eye, 0x0000)
  gfx.fill(cx + 6, cy - 6, 4, eye, 0x0000)
  if happy > 0 then gfx.fill(cx - 6, cy + 4, 12, 3, gfx.rgb(200, 60, 60)) end
  gfx.text(4, h - 14, ("food %d"):format(food), 0xFFFF)
  gfx.present()
end

giii.on("tick", function()
  frame = frame + 1
  if frame % 20 == 0 and food > 0 then food = food - 1 end
  if happy > 0 then happy = happy - 1 end
  draw()
end)

giii.on("input", function(e)
  if e.kind == "touch" and e.phase == "up" then
    food = math.min(food + 1, 9)
    happy = 4
    giii.storage.save("pet", tostring(food))
    draw()
  end
end)

giii.on("suspend", function() giii.storage.save("pet", tostring(food)) end)

local saved = giii.storage.load("pet")      -- nil the first time
food = saved and tonumber(saved) or food
draw()
