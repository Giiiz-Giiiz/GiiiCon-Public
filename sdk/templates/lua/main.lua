local gfx = giii.gfx
local function draw()
  gfx.clear(gfx.rgb(20, 40, 80))
  gfx.text(12, 12, "Hello GiiiCon", 0xffff)
  gfx.present()
end
giii.on("tick", draw)
draw()
