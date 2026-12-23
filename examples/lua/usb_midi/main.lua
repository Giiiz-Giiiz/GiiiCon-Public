-- The device as a USB MIDI controller (#21): eight pads play notes on channel 1. Settings > USB >
-- "Be a MIDI device" first. Notes still held are released when the app leaves the screen.
local gfx = giii.gfx
local w, h = gfx.size()
local notes = {60, 62, 64, 65, 67, 69, 71, 72}
local held = {} -- contact id -> pad
local status = "..."

local function pad_at(x, y)
  if y < 30 or y >= h - 20 then return nil end
  local col, row = x * 4 // w, (y - 30) * 2 // (h - 50)
  return row * 4 + col + 1
end

local function draw()
  gfx.clear(0)
  local on = {}
  for _, p in pairs(held) do on[p] = true end
  for i = 1, 8 do
    local col, row = (i - 1) % 4, (i - 1) // 4
    local pw, ph = w // 4, (h - 50) // 2
    gfx.fill(col * pw + 3, 30 + row * ph + 3, pw - 6, ph - 6,
             on[i] and gfx.rgb(0, 200, 120) or gfx.rgb(40, 60, 80))
  end
  gfx.text(4, 8, status, 0xFFE0, w - 8)
  gfx.present()
end

local function note(p, vel)
  if p == nil then return end
  local ok, err = giii.usb.midi(vel > 0 and 0x90 or 0x80, notes[p], vel)
  if not ok and err ~= "GIII_ERR_AGAIN" then status = "USB: " .. tostring(err) end
end

local function open()
  local ok, err = giii.usb.open("midi")
  status = ok and "MIDI to the PC" or ("USB: " .. tostring(err) .. " (mode " .. giii.usb.mode() .. ")")
end

local function release_all()
  for id, p in pairs(held) do note(p, 0) held[id] = nil end
end

giii.on("input", function(e)
  if e.kind ~= "touch" and e.kind ~= "pointer" then return end
  local id = e.code or 0
  if e.phase == "down" then
    held[id] = pad_at(e.x or 0, e.y or 0)
    note(held[id], 100)
  elseif e.phase == "up" or e.phase == "cancel" then
    note(held[id], 0)
    held[id] = nil
  end
  draw()
end)

giii.on("foreground", function() open() draw() end)
giii.on("background", function() release_all() giii.usb.close() end)
open()
draw()
