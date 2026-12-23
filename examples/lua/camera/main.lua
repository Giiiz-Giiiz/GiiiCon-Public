-- Camera view (#10): frames from the camera service, copied into a sprite and shown.
local gfx = giii.gfx
local W, H = 160, 120
local cam, err = giii.camera.open(W, H, giii.camera.RGB565, 10)
local sprite = giii.gfx.sprite(W, H, string.rep("\0", W * H * 2))
local frames, dropped = 0, 0

local function status(msg)
  gfx.fill(0, 200, 320, 40, gfx.rgb(14, 18, 30))
  gfx.text(8, 210, msg, 0xFFFF)
  gfx.present()
end

-- ev: 1 frame, 2 dropped, 3 expired, 4 stopped (GIII_CAM_EV_*)
giii.on("camera", function(ev, frame, value)
  if ev == 1 then
    local px = giii.camera.copy(cam, frame, 0, 0, W, H, giii.camera.RGB565)
    giii.camera.release(cam, frame) -- give it back quickly: the OS reclaims late frames
    if px then
      giii.gfx.sprite_set(sprite, px)
      gfx.blit(sprite, 80, 40)
      frames = frames + 1
      status(("frames %d, dropped %d"):format(frames, dropped))
    end
  elseif ev == 2 then
    dropped = dropped + value
  elseif ev == 4 then
    status("camera stopped: " .. tostring(value))
  end
end)

gfx.clear(gfx.rgb(14, 18, 30))
status(cam and "waiting for the first frame" or ("no camera: " .. tostring(err)))
