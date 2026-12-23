---@meta
-- Editor definitions (LuaLS) for the GiiiCon Lua API, ABI v1 (#10). Not loaded on the
-- device: the OS provides `giii`. Reference: docs/os/lua.md.
--
-- Failure convention: functions that can fail return `nil, name, code` where `name` is
-- "GIII_ERR_..." and `code` the negative giii_err_t, the same numbers WASM returns.

---@class giii
giii = {}

---@return integer abi 1
function giii.abi_version() end

--- 0 supported, 1 present but unavailable, 2 not on this device.
---@param name string e.g. "speaker", "camera", "imu.accel"
---@return integer status
function giii.feature(name) end

---@param level integer 0 debug .. 3 error
function giii.log(level, ...) end

--- Ends the app (cannot be caught by pcall). 0 = normal exit.
---@param code? integer
function giii.exit(code) end

---@alias giii.event_name "input"|"tick"|"foreground"|"background"|"suspend"|"resume"|"stop"|"camera"|"sensor"|"low_memory"|"storage"|"time"|"power"|"event"|"intent"

---@class giii.input_event
---@field kind "touch"|"pointer"|"gesture"|"button"|"axis"|"text"|"action"|"device"|"other"
---@field phase? "down"|"move"|"up"|"cancel"
---@field code integer button code (compare with giii.input.A ...) or contact id
---@field x? integer touch / pointer / gesture
---@field y? integer
---@field value? integer button 1/0, axis -32767..32767
---@field t_us integer

--- Registers (or with nil removes) the handler for an event.
---@param name giii.event_name
---@param fn? function
function giii.on(name, fn) end

---@class giii.intent
---@field action string "giii.share", "giii.view", ...
---@field type string "image/bmp", "text/plain", ...
---@field data string the text, or the name of your own save slot holding the file ("inbox")
---@field sender integer

--- Hands data to another app (#25): the owner picks which share target / viewer gets it.
--- A file is the name of one of your save slots; the receiver gets a copy in its own slot.
--- A replacement Home asks the OS with "giii.shell" ("screen/settings") or "giii.launch"
--- ("app/<id>"). Raises an error when nobody can take it.
---@param action string 1..31 bytes
---@param type string 1..31 bytes
---@param data? string up to 256 bytes
---@return boolean
function giii.share(action, type, data) end

giii.time = {}
---@return integer microseconds since boot
function giii.time.us() end
---@return integer milliseconds since boot
function giii.time.ms() end

giii.timer = {}
---@param ms integer 0..86400000
---@param fn fun(id: integer)
---@return integer|nil id
function giii.timer.after(ms, fn) end
---@param ms integer 10..86400000
---@param fn fun(id: integer)
---@return integer|nil id
function giii.timer.every(ms, fn) end
---@param id integer
---@return boolean cancelled
function giii.timer.cancel(id) end

giii.gfx = {}
---@return integer|nil w, integer h
function giii.gfx.size() end
---@return integer rgb565
function giii.gfx.rgb(r, g, b) end
---@param color integer RGB565
function giii.gfx.clear(color) end
function giii.gfx.fill(x, y, w, h, color) end
function giii.gfx.rect(x, y, w, h, color) end
--- Line from (x0, y0) to (x1, y1).
function giii.gfx.line(x0, y0, x1, y1, color) end
---@param s string UTF-8, up to 1024 bytes per call
---@param w? integer box width (default: to the right edge)
---@param h? integer box height (default: one line)
---@param wrap? boolean
function giii.gfx.text(x, y, s, color, w, h, wrap) end
--- Clip to a rectangle; no arguments reset it.
function giii.gfx.clip(x, y, w, h) end
---@param key? integer RGB565 transparent color, -1 = opaque
---@return boolean|nil ok
function giii.gfx.blit(sprite, dx, dy, sx, sy, sw, sh, key) end
--- Draws everything queued since the last present.
---@return integer|nil executed
function giii.gfx.present() end
---@param pixels string w*h*2 bytes, RGB565 little-endian (up to 256x256)
---@return integer|nil sprite
function giii.gfx.sprite(w, h, pixels) end
---@return boolean|nil ok
function giii.gfx.sprite_set(sprite, pixels) end
---@return boolean|nil ok
function giii.gfx.sprite_free(sprite) end

giii.audio = {}
---@param rate integer 8000..48000
---@param channels? integer 1 or 2
---@return integer|nil stream
function giii.audio.open(rate, channels) end
---@param pcm string int16 little-endian, interleaved; up to 4096 frames per call
---@return integer|nil frames_accepted
function giii.audio.write(stream, pcm) end
---@param hz number 20..20000
---@param ms integer 1..2000
---@param volume? number 0..1 (default 0.5)
---@return integer|nil frames_accepted
function giii.audio.tone(stream, hz, ms, volume) end
---@return boolean|nil ok
function giii.audio.close(stream) end
---@param mode? integer 1 mic1, 2 mic2, 3 both, 4 mono (default)
---@return integer|nil mic
function giii.audio.mic_open(rate, mode) end
---@param max? integer samples, up to 4096
---@return string|nil pcm int16 little-endian
function giii.audio.mic_read(mic, max) end
---@return boolean|nil ok
function giii.audio.mic_close(mic) end

giii.camera = {RGB565 = 1, GRAY8 = 2, YUV422 = 3}
---@return integer|nil camera
function giii.camera.open(w, h, fmt, fps) end
---@return string|nil pixels
function giii.camera.copy(camera, frame, x, y, w, h, fmt) end
---@return boolean|nil ok
function giii.camera.release(camera, frame) end
---@return boolean|nil ok
function giii.camera.close(camera) end

giii.sensors = {}
---@param kind "accel"|"gyro"|"mag"|"light"|"proximity"|"orientation"
---@param hz? integer 1..400 (default 50)
---@return integer|nil sensor
function giii.sensors.open(kind, hz) end
---@class giii.sample
---@field x number
---@field y number
---@field z number
---@field w number
---@field quality integer 0 good .. 3 unavailable
---@field missed integer
---@field t_us integer
---@return giii.sample|nil
function giii.sensors.read(sensor) end
---@return boolean|nil ok
function giii.sensors.close(sensor) end

giii.storage = {}
--- The app's own save slots (up to 64 KB each).
---@return boolean|nil ok
function giii.storage.save(slot, data) end
---@return string|nil data
function giii.storage.load(slot) end
---@return boolean|nil ok
function giii.storage.remove(slot) end

--- USB (#21): the device as a PC's controller or MIDI instrument. The owner picks the mode in
--- Settings > USB; an app then opens an output while it is on screen (needs "hid_output" in its
--- manifest). The OS shows that input goes to the PC for as long as it lasts, and ends the
--- output when the app leaves the screen, the cable is pulled or the mode changes.
giii.usb = {}
---@return "charge"|"sync"|"controller"|"midi"|"host"
function giii.usb.mode() end
---@param kind "hid"|"midi"
---@return boolean|nil ok
function giii.usb.open(kind) end
function giii.usb.close() end
--- The gamepad's state: buttons (bit n = button n+1), hat -1 (centred) .. 7, axes -127..127.
---@param state {buttons?: integer, hat?: integer, x?: integer, y?: integer, z?: integer, rz?: integer}
---@return boolean|nil ok
function giii.usb.pad(state) end
--- Keys held (HID usage ids, 0x04 = a; up to 6) and modifier bits (0x02 = left shift).
---@param modifiers integer
---@param keys? integer[]
---@return boolean|nil ok
function giii.usb.keys(modifiers, keys) end
--- One MIDI message: giii.usb.midi(0x90, 60, 100) is note on, middle C.
---@return boolean|nil ok
function giii.usb.midi(status, data1, data2) end

--- External hardware (#26): the connectors this device really has, through the Bus Broker.
--- Needs "external_bus" in the manifest. Internal buses (PMIC, flash, LCD, camera) are not on
--- the list and cannot be reached. Leases end when the app ends.
giii.bus = {}
---@return {id: string, name: string, i2c: boolean, gpio: boolean, uart: boolean, five_volt: boolean, pins: string[]}[]
function giii.bus.ports() end
--- giii.bus.open("A", {i2c = {0x23}, clock = 100000, timeout = 20, power = 10})
--- giii.bus.open("B", {gpio = {"in_pullup", "out"}}) / giii.bus.open("C", {uart = 9600})
---@return integer|nil handle, string? error, string? why
function giii.bus.open(port, options) end
---@return boolean|nil ok
function giii.bus.close(handle) end
--- Writes `write` (up to 64 bytes) to one of the lease's addresses, then reads `read_len`.
---@return string|nil data
function giii.bus.i2c(handle, address, write, read_len) end
---@return boolean|nil level
function giii.bus.read(handle, pin) end
---@return boolean|nil ok
function giii.bus.write(handle, pin, level) end
---@return boolean|nil ok
function giii.bus.send(handle, data) end
---@return string|nil data
function giii.bus.recv(handle, max) end

--- Devices (built-in, on a connector, USB, BLE) and the features providers add.
giii.devices = {}
---@return {name: string, feature: string, unit: string, source: string, value?: number[], age_ms?: integer}[]
function giii.devices.list() end
--- nil when nothing provides it: an optional feature then shows its other UI.
function giii.devices.find(feature) end
--- A driver adds a feature it reads ("sensor.light"); needs "external_bus".
---@return boolean|nil ok
function giii.devices.provide(feature, name, unit) end
---@return boolean|nil ok
function giii.devices.publish(feature, v1, v2, v3) end

giii.input = {UP = 1, DOWN = 2, LEFT = 3, RIGHT = 4, A = 5, B = 6, X = 7, Y = 8, L = 9, R = 10,
              L2 = 11, R2 = 12, START = 13, SELECT = 14}
