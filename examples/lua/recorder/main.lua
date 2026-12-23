-- Voice memo (#10): A records up to 5 s, B plays it back. Real-time audio stays in the
-- audio service: Lua only moves blocks of samples in and out on each tick.
local gfx = giii.gfx
local RATE, MAX = 16000, 5 * 16000
local mic, out = nil, nil
local chunks, samples, playing, pos = {}, 0, nil, 1
local level = 0

local function draw(msg)
  gfx.clear(gfx.rgb(14, 18, 30))
  gfx.text(8, 8, "A: record   B: play", 0xFFFF)
  gfx.text(8, 40, msg or ("%.1f s recorded"):format(samples / RATE), 0xFFFF)
  gfx.fill(8, 80, math.floor(level * 300), 16, gfx.rgb(80, 200, 120))
  gfx.present()
end

local function stop_recording()
  if mic then giii.audio.mic_close(mic); mic = nil end
  playing = table.concat(chunks)
  draw()
end

giii.on("input", function(ev)
  if ev.kind ~= "button" or ev.value ~= 1 then return end
  if ev.code == giii.input.A then
    if mic then return stop_recording() end
    local err
    mic, err = giii.audio.mic_open(RATE)
    if not mic then return draw("microphone: " .. tostring(err)) end
    chunks, samples = {}, 0
    draw("recording...")
  elseif ev.code == giii.input.B and playing and #playing > 0 then
    out = out or giii.audio.open(RATE, 1)
    pos = 1
  end
end)

giii.on("tick", function()
  if mic then
    local block = giii.audio.mic_read(mic, 1024)
    if block and #block > 0 then
      chunks[#chunks + 1] = block
      samples = samples + #block // 2
      local peak = 0
      for i = 1, #block - 1, 64 do -- a coarse level meter, not every sample
        local v = string.unpack("<i2", block, i)
        if v < 0 then v = -v end
        if v > peak then peak = v end
      end
      level = peak / 32768
      if samples >= MAX then return stop_recording() end
      draw("recording...")
    end
  end
  if out and playing and pos <= #playing then
    local n = giii.audio.write(out, playing:sub(pos, pos + 4095)) or 0
    pos = pos + n * 2
  end
end)

draw()
