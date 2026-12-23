-- Tilt ball (#10): the accelerometer moves the ball; without one, the ball follows touch.
local gfx = giii.gfx
local W, H = gfx.size()
W, H = W or 320, H or 240
local x, y, vx, vy = W / 2, H / 2, 0, 0
local R = 10
local accel, err = giii.sensors.open("accel", 50)
local target -- touch fallback

local function draw()
  gfx.clear(gfx.rgb(14, 18, 30))
  gfx.fill(math.floor(x) - R, math.floor(y) - R, 2 * R, 2 * R, gfx.rgb(255, 200, 40))
  gfx.text(8, 8, accel and "Tilt the device" or ("No accelerometer (" .. tostring(err) ..
    "): touch to move"), 0xFFFF)
  gfx.present()
end

giii.on("tick", function()
  local ax, ay = 0, 0
  if accel then
    local s = giii.sensors.read(accel)
    if s then ax, ay = -s.x, s.y end -- m/s^2 in the screen frame
  elseif target then
    ax, ay = (target.x - x) * 0.2, (target.y - y) * 0.2
  end
  vx, vy = (vx + ax * 0.5) * 0.95, (vy + ay * 0.5) * 0.95
  x, y = x + vx, y + vy
  if x < R or x > W - R then vx = -vx * 0.6; x = math.max(R, math.min(W - R, x)) end
  if y < R or y > H - R then vy = -vy * 0.6; y = math.max(R, math.min(H - R, y)) end
  draw()
end)

giii.on("input", function(ev)
  if ev.kind == "pointer" then
    target = ev.phase ~= "up" and {x = ev.x, y = ev.y} or nil
  end
end)

draw()
