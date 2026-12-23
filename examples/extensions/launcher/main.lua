-- A replacement Home (#25): four big buttons instead of the built-in list. It asks the OS
-- to open things with giii.share("giii.shell" / "giii.launch", ...); it cannot change
-- settings or permissions itself. HOME (the power key) always reaches the built-in shell.
local gfx = giii.gfx
local w, h = gfx.size()
local buttons = {
  {"Library", "giii.shell", "screen/library"},
  {"Store", "giii.shell", "screen/catalog"},
  {"Settings", "giii.shell", "screen/settings"},
  {"Pet", "giii.launch", "app/dev.giiicon.ext.pet"},
}

local function cell(i)
  local col, row = (i - 1) % 2, (i - 1) // 2
  return col * (w // 2) + 6, 30 + row * ((h - 36) // 2), w // 2 - 12, (h - 36) // 2 - 8
end

local function draw()
  gfx.clear(gfx.rgb(10, 30, 20))
  gfx.text(8, 8, "GiiiCon", 0xFFFF)
  for i, b in ipairs(buttons) do
    local x, y, bw, bh = cell(i)
    gfx.fill(x, y, bw, bh, gfx.rgb(40, 160, 90))
    gfx.text(x + 10, y + bh // 2 - 6, b[1], 0x0000)
  end
  gfx.present()
end

giii.on("input", function(e)
  if e.kind ~= "touch" or e.phase ~= "up" then return end
  for i, b in ipairs(buttons) do
    local x, y, bw, bh = cell(i)
    if e.x >= x and e.x < x + bw and e.y >= y and e.y < y + bh then
      giii.share(b[2], b[3], "")
    end
  end
end)

giii.on("foreground", draw)
draw()
