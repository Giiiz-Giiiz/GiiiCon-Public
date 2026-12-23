-- A driver written as an app (#26): reads a BH1750 light sensor on Port A (address 0x23) and
-- provides "sensor.light" to every other app. No firmware change: the OS only knows Port A.
-- Wiring (docs/os/hardware-sdk.md): Grove to Port A; the module must be a 3.3 V one.
local gfx = giii.gfx
local ADDR = 0x23
local h, status, lux = nil, "starting", nil
local provided = false

local function open()
  local why
  h, status, why = giii.bus.open("A", {i2c = {ADDR}, clock = 100000, power = 1})
  if not h then status = tostring(status) .. ": " .. tostring(why) return end
  -- power on (0x01), then continuous high-resolution measurement (0x10)
  if giii.bus.i2c(h, ADDR, "\1") and giii.bus.i2c(h, ADDR, "\16") then
    status = "running"
  else
    status = "no BH1750 at 0x23"
    giii.bus.close(h)
    h = nil
  end
end

local function read()
  if not h then return end
  local d, err = giii.bus.i2c(h, ADDR, "", 2)
  if not d then
    status = "sensor: " .. tostring(err) -- unplugged or stuck: the broker marks it gone
    if err == "GIII_ERR_UNAVAILABLE" then giii.bus.close(h) h = nil end
    return
  end
  lux = (d:byte(1) * 256 + d:byte(2)) / 1.2
  if not provided then provided = giii.devices.provide("sensor.light", "BH1750", "lx") end
  giii.devices.publish("sensor.light", lux)
end

local function draw()
  gfx.clear(0)
  gfx.text(8, 8, "BH1750 driver", 0xFFFF)
  gfx.text(8, 30, status, 0xFFE0, 300)
  gfx.text(8, 60, lux and string.format("%.0f lx", lux) or "-", 0x07FF)
  gfx.present()
end

giii.timer.every(200, function() read() draw() end)
giii.timer.every(2000, function() if not h then open() end end)
open()
draw()
