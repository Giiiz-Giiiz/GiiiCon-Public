-- External USB controllers (#21): Settings > USB > "Connect a USB device", plug a gamepad or a
-- keyboard in through an OTG adapter, and this app shows what arrives. It needs no USB code:
-- the OS turns the device into the same input events as the built-in controls (#13).
local gfx = giii.gfx
local w, h = gfx.size()
local names = {"UP", "DOWN", "LEFT", "RIGHT", "A", "B", "X", "Y", "L", "R", "L2", "R2",
               "START", "SELECT"}
local pressed, axes, last = {}, {}, "press something"

local function draw()
  gfx.clear(gfx.rgb(10, 10, 10))
  gfx.text(4, 4, "USB: " .. giii.usb.mode(), 0xFFFF)
  for i, n in ipairs(names) do
    local x, y = 4 + ((i - 1) % 4) * 78, 26 + ((i - 1) // 4) * 26
    gfx.fill(x, y, 74, 22, pressed[i] and gfx.rgb(255, 160, 0) or gfx.rgb(50, 50, 50))
    gfx.text(x + 4, y + 5, n, 0xFFFF)
  end
  local y = 140
  for a = 1, 6 do
    local v = axes[a] or 0
    gfx.fill(160, y, 1, 10, 0xFFFF)
    gfx.fill(v < 0 and 160 + v * 150 // 32767 or 160, y, math.abs(v) * 150 // 32767 + 1, 10,
             gfx.rgb(0, 180, 255))
    y = y + 14
  end
  gfx.text(4, h - 16, last, 0xFFE0, w - 8)
  gfx.present()
end

giii.on("input", function(e)
  if e.kind == "button" then
    pressed[e.code] = e.value == 1
    last = (names[e.code] or tostring(e.code)) .. (e.value == 1 and " down" or " up")
  elseif e.kind == "axis" then
    axes[e.code] = e.value
  elseif e.kind == "text" or e.kind == "device" then
    last = e.kind
  end
  draw()
end)

giii.on("foreground", draw)
draw()
