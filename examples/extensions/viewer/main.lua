-- Image viewer and share target (#25). The OS hands it what was shared: text in the intent
-- itself, a file copied into this app's own "inbox" save slot (nothing else of the sender).
local gfx = giii.gfx
local status = "nothing shared yet"
local sprite

-- uncompressed 24-bit BMP -> RGB565 sprite (small images only: the sample stays simple)
local function bmp_sprite(data)
  if #data < 54 or data:sub(1, 2) ~= "BM" then return nil, "not a BMP" end
  local off, _, w, h, _, bpp = string.unpack("<I4I4i4i4I2I2", data, 11)
  if bpp ~= 24 or w <= 0 or w > 64 or math.abs(h) > 64 then return nil, "use a 24-bit BMP up to 64x64" end
  local stride = (w * 3 + 3) // 4 * 4
  local rows = {}
  for y = 0, math.abs(h) - 1 do
    local src = h > 0 and (math.abs(h) - 1 - y) or y
    local row = {}
    for x = 0, w - 1 do
      local p = off + src * stride + x * 3 + 1
      local b, g, r = data:byte(p, p + 2)
      if not r then return nil, "truncated" end
      row[#row + 1] = string.pack("<I2", (r >> 3) << 11 | (g >> 2) << 5 | (b >> 3))
    end
    rows[#rows + 1] = table.concat(row)
  end
  return gfx.sprite(w, math.abs(h), table.concat(rows))
end

local function draw()
  gfx.clear(gfx.rgb(14, 18, 30))
  gfx.text(8, 8, "Viewer", 0xFFFF)
  gfx.text(8, 26, status, gfx.rgb(150, 160, 180))
  if sprite then gfx.blit(sprite, 120, 90) end
  gfx.present()
end

giii.on("intent", function(i)
  if i.type == "text/plain" then
    status = "text: " .. i.data
  else
    local data = giii.storage.load(i.data)          -- the slot the OS copied the file into
    local s, err = bmp_sprite(data or "")
    if s then sprite = s; status = "image (" .. i.action .. ")" else status = err end
  end
  draw()
end)

draw()
