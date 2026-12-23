-- A replacement Home (#25). It cannot change settings or permissions: it asks the OS to open
-- a built-in screen ("giii.shell") or an app ("giii.launch"). HOME always reaches the built-in
-- shell, and a crash brings the built-in Home back.
local gfx = giii.gfx
local w, h = gfx.size()

local function draw()
  gfx.clear(gfx.rgb(0, 0, 0))
  gfx.fill(10, 40, w - 20, 60, gfx.rgb(60, 60, 200))
  gfx.text(20, 62, "Settings", 0xFFFF)
  gfx.present()
end

giii.on("input", function(e)
  if e.kind == "touch" and e.phase == "up" and e.y >= 40 and e.y < 100 then
    giii.share("giii.shell", "screen/settings", "")
  end
end)
giii.on("foreground", draw)
draw()
