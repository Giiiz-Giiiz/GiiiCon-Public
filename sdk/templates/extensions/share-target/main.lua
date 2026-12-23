-- A share target (#25): another app's giii.share("giii.share", "text/plain", ...) reaches
-- here after the owner picked this app. Files arrive in the save slot named by e.data.
local gfx = giii.gfx
local last = "(nothing yet)"

local function draw()
  gfx.clear(0)
  gfx.text(8, 8, "Received:", 0xFFFF)
  gfx.text(8, 28, last, 0xFFE0)
  gfx.present()
end

giii.on("intent", function(e)
  last = e.type == "text/plain" and e.data or ("file in slot " .. e.data)
  draw()
end)
draw()
