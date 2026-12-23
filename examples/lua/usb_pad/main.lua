-- The device as a PC gamepad (#21). Settings > USB > "Be a PC controller" first; this app then
-- sends the on-screen D-pad and buttons as a USB HID gamepad while it is on screen. The OS shows
-- "PC" in the status bar for as long as input goes out.
local gfx = giii.gfx
local w, h = gfx.size()

-- {label, x, y, w, h, kind, value}: kind "hat" sets a direction, "btn" a button bit
local keys = {
  {"^", 50, 70, 40, 40, "hat", 0}, {">", 90, 110, 40, 40, "hat", 2},
  {"v", 50, 150, 40, 40, "hat", 4}, {"<", 10, 110, 40, 40, "hat", 6},
  {"A", 250, 100, 50, 50, "btn", 1}, {"B", 190, 140, 50, 50, "btn", 2},
  {"X", 190, 60, 50, 50, "btn", 4}, {"Y", 250, 20, 50, 50, "btn", 8},
  {"START", 130, 200, 60, 30, "btn", 0x200},
}
local held = {} -- contact id -> key index
local status = "..."

local function open()
  local ok, err = giii.usb.open("hid")
  status = ok and "sending to the PC" or ("USB: " .. tostring(err) .. " (mode " .. giii.usb.mode() .. ")")
end

local function state()
  local s = {buttons = 0, hat = -1}
  for _, i in pairs(held) do
    local k = keys[i]
    if k[6] == "btn" then s.buttons = s.buttons | k[7] else s.hat = k[7] end
  end
  return s
end

local function draw()
  gfx.clear(gfx.rgb(20, 20, 30))
  local down = {}
  for _, i in pairs(held) do down[i] = true end
  for i, k in ipairs(keys) do
    gfx.fill(k[2], k[3], k[4], k[5], down[i] and gfx.rgb(255, 160, 0) or gfx.rgb(70, 70, 110))
    gfx.text(k[2] + 6, k[3] + k[5] // 2 - 6, k[1], 0xFFFF)
  end
  gfx.text(4, h - 16, status, 0xFFE0, w - 8)
  gfx.present()
end

local function hit(x, y)
  for i, k in ipairs(keys) do
    if x >= k[2] and x < k[2] + k[4] and y >= k[3] and y < k[3] + k[5] then return i end
  end
end

giii.on("input", function(e)
  if e.kind ~= "touch" and e.kind ~= "pointer" then return end
  if e.phase == "down" or e.phase == "move" then
    held[e.code or 0] = hit(e.x or 0, e.y or 0)
  elseif e.phase == "up" or e.phase == "cancel" then
    held[e.code or 0] = nil
  end
  local ok, err = giii.usb.pad(state())
  if not ok and err ~= "GIII_ERR_AGAIN" then status = "USB: " .. tostring(err) end
  draw()
end)

giii.on("foreground", function() open() draw() end)
giii.on("background", function() held = {} giii.usb.close() end)
open()
draw()
