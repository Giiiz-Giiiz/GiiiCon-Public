-- Hello UI (#10): a button, a counter and a module of this package.
local ui = require("giii.ui")
local text = require("strings")
local gfx = giii.gfx

local count = 0
local pressed = false
local button = ui.button(60, 140, 200, 48, text.tap)

local function draw()
  gfx.clear(ui.bg)
  ui.label(16, 16, text.title)
  ui.label(16, 60, text.count:format(count))
  button:draw(pressed)
  gfx.present()
end

giii.on("input", function(ev)
  if ev.kind ~= "pointer" then
    if ev.kind == "button" and ev.code == giii.input.A and ev.value == 1 then
      count = count + 1
      draw()
    end
    return
  end
  if ev.phase == "down" then
    pressed = button:hit(ev)
  elseif ev.phase == "up" then
    if pressed and button:hit(ev) then
      count = count + 1
    end
    pressed = false
  end
  draw()
end)

giii.on("foreground", draw)
print("hello from lua")
draw()
