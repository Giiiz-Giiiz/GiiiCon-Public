-- Slide puzzle (#10): tap a tile next to the gap, or move the gap with the D-pad.
local gfx = giii.gfx
local N, SIZE, X0, Y0 = 3, 64, 64, 24
local tiles, moves = {}, 0
local colors = {gfx.rgb(60, 140, 255), gfx.rgb(255, 140, 60), gfx.rgb(80, 200, 120)}

local function at(r, c) return tiles[r * N + c + 1] end

local function gap()
  for i = 1, N * N do
    if tiles[i] == 0 then return (i - 1) // N, (i - 1) % N end
  end
end

local function solved()
  for i = 1, N * N - 1 do
    if tiles[i] ~= i then return false end
  end
  return true
end

local function swap(r1, c1, r2, c2)
  local a, b = r1 * N + c1 + 1, r2 * N + c2 + 1
  tiles[a], tiles[b] = tiles[b], tiles[a]
end

local function slide(r, c)
  local gr, gc = gap()
  if math.abs(gr - r) + math.abs(gc - c) == 1 then
    swap(r, c, gr, gc)
    return true
  end
  return false
end

local function shuffle()
  for i = 1, N * N do tiles[i] = i % (N * N) end
  for _ = 1, 200 do -- random legal moves keep it solvable
    local gr, gc = gap()
    local d = ({{0, 1}, {0, -1}, {1, 0}, {-1, 0}})[math.random(4)]
    local r, c = gr + d[1], gc + d[2]
    if r >= 0 and r < N and c >= 0 and c < N then swap(r, c, gr, gc) end
  end
  moves = 0
end

local function draw()
  gfx.clear(gfx.rgb(14, 18, 30))
  for r = 0, N - 1 do
    for c = 0, N - 1 do
      local v = at(r, c)
      if v ~= 0 then
        local x, y = X0 + c * SIZE, Y0 + r * SIZE
        gfx.fill(x + 2, y + 2, SIZE - 4, SIZE - 4, colors[v % 3 + 1])
        gfx.text(x + SIZE // 2 - 4, y + SIZE // 2 - 6, tostring(v), 0xFFFF)
      end
    end
  end
  local status = solved() and ("Solved in %d moves! Tap to play again"):format(moves)
    or ("Moves: %d"):format(moves)
  gfx.text(8, 220, status, 0xFFFF)
  gfx.present()
end

giii.on("input", function(ev)
  if ev.kind == "pointer" and ev.phase == "up" then
    if solved() then
      shuffle()
    else
      local c, r = (ev.x - X0) // SIZE, (ev.y - Y0) // SIZE
      if r >= 0 and r < N and c >= 0 and c < N and slide(r, c) then moves = moves + 1 end
    end
    draw()
  elseif ev.kind == "button" and ev.value == 1 then
    local gr, gc = gap()
    local d = ({[giii.input.UP] = {1, 0}, [giii.input.DOWN] = {-1, 0},
                [giii.input.LEFT] = {0, 1}, [giii.input.RIGHT] = {0, -1}})[ev.code]
    if d and gr + d[1] >= 0 and gr + d[1] < N and gc + d[2] >= 0 and gc + d[2] < N then
      slide(gr + d[1], gc + d[2])
      moves = moves + 1
      draw()
    end
  end
end)

giii.on("foreground", draw)
shuffle()
draw()
