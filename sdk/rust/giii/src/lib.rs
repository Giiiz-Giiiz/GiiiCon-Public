//! GiiiCon WASM app SDK for Rust (#9). `no_std`; build apps as `cdylib` for
//! `wasm32-unknown-unknown` and export `giii_event` (and optionally `giii_start`)
//! with `#[no_mangle] pub extern "C"`.
//!
//! ABI v1 is described in components/giii_wasm/include/giii/wasm/runtime.h. Every
//! call returns a negative `giii_err_t` on failure; handles are opaque.
#![no_std]

pub mod sys {
    #[link(wasm_import_module = "giii")]
    extern "C" {
        pub fn abi_version() -> i32;
        pub fn log(level: i32, ptr: *const u8, len: u32);
        pub fn time_us() -> i64;
        pub fn feature(ptr: *const u8, len: u32) -> i32;
        pub fn exit(code: i32);
        pub fn gfx_size(which: i32) -> i32;
        pub fn gfx_submit(cmds: *const u8, len: u32, sprites: *const i32, n: u32) -> i32;
        pub fn sprite_create(w: i32, h: i32, px: *const u16, bytes: u32) -> i32;
        pub fn sprite_destroy(sprite: i32) -> i32;
        pub fn pcm_open(rate: i32, channels: i32) -> i32;
        pub fn pcm_write(pcm: i32, frames: *const i16, count: i32) -> i32;
        pub fn pcm_close(pcm: i32) -> i32;
        pub fn cam_open(w: i32, h: i32, fmt: i32, fps: i32) -> i32;
        pub fn cam_copy(cam: i32, frame: i32, req: *const u32) -> i32;
        pub fn cam_release(cam: i32, frame: i32) -> i32;
        pub fn cam_close(cam: i32) -> i32;
        pub fn mic_open(rate: i32, mode: i32) -> i32;
        pub fn mic_read(mic: i32, pcm: *mut i16, samples: i32) -> i32;
        pub fn mic_close(mic: i32) -> i32;
        pub fn sensor_open(kind: i32, hz: i32) -> i32;
        pub fn sensor_read(sensor: i32, sample: *mut super::SensorSample) -> i32;
        pub fn sensor_close(sensor: i32) -> i32;
        pub fn save_write(slot: *const u8, n: u32, data: *const u8, len: u32) -> i32;
        pub fn save_read(slot: *const u8, n: u32, data: *mut u8, cap: u32) -> i32;
        pub fn bus_open(request: *const super::BusRequest) -> i32;
        pub fn bus_i2c(
            lease: i32,
            address: i32,
            write: *const u8,
            wn: u32,
            read: *mut u8,
            rn: u32,
        ) -> i32;
        pub fn bus_close(lease: i32) -> i32;
        pub fn device_read(index: i32, device: *mut super::Device) -> i32;
        pub fn usb_open(kind: i32) -> i32;
        pub fn usb_close() -> i32;
        pub fn usb_send(what: i32, data: *const u8, len: u32) -> i32;
        pub fn usb_mode(mode: *mut u8, cap: u32) -> i32;
        pub fn save_remove(slot: *const u8, n: u32) -> i32;
    }
}

pub const EV_START: i32 = 1;
pub const EV_STOP: i32 = 6;
pub const EV_TICK: i32 = 64;
pub const EV_INPUT: i32 = 65;
pub const EV_SENSOR: i32 = 66;

#[derive(Copy, Clone, PartialEq, Eq, Debug)]
pub enum Feature {
    Supported,
    Unavailable,
    Unsupported,
}

pub fn log(level: i32, msg: &str) {
    unsafe { sys::log(level, msg.as_ptr(), msg.len() as u32) }
}

pub fn now_us() -> i64 {
    unsafe { sys::time_us() }
}

pub fn feature(name: &str) -> Feature {
    match unsafe { sys::feature(name.as_ptr(), name.len() as u32) } {
        0 => Feature::Supported,
        1 => Feature::Unavailable,
        _ => Feature::Unsupported,
    }
}

pub fn exit(code: i32) -> ! {
    unsafe { sys::exit(code) };
    loop {}
}

pub const fn rgb(r: u8, g: u8, b: u8) -> u16 {
    (((r as u16) & 0xF8) << 8) | (((g as u16) & 0xFC) << 3) | ((b as u16) >> 3)
}

/// A drawing batch (components/giii_gfx/include/giii/gfx/cmd.h) in a caller buffer.
pub struct Batch<'a> {
    buf: &'a mut [u8],
    len: usize,
    overflow: bool,
}

impl<'a> Batch<'a> {
    pub fn new(buf: &'a mut [u8]) -> Self {
        Batch {
            buf,
            len: 0,
            overflow: false,
        }
    }

    fn put(&mut self, bytes: &[u8]) {
        if self.len + bytes.len() > self.buf.len() {
            self.overflow = true;
            return;
        }
        self.buf[self.len..self.len + bytes.len()].copy_from_slice(bytes);
        self.len += bytes.len();
    }

    fn i16(&mut self, v: i16) {
        self.put(&v.to_le_bytes());
    }

    pub fn clear(&mut self, color: u16) -> &mut Self {
        self.put(&[0x01]);
        self.i16(color as i16);
        self
    }

    pub fn fill_rect(&mut self, x: i16, y: i16, w: i16, h: i16, color: u16) -> &mut Self {
        self.put(&[0x02]);
        for v in [x, y, w, h, color as i16] {
            self.i16(v);
        }
        self
    }

    pub fn text(&mut self, x: i16, y: i16, w: i16, h: i16, color: u16, s: &str) -> &mut Self {
        self.put(&[0x05]);
        for v in [x, y, w, h, color as i16] {
            self.i16(v);
        }
        self.put(&[1]);
        self.i16(s.len() as i16);
        self.put(s.as_bytes());
        self
    }

    /// Draws the batch; Err(code) if it overflowed or the host refused it.
    pub fn submit(&self, sprites: &[i32]) -> Result<u32, i32> {
        if self.overflow {
            return Err(-17);
        }
        let r = unsafe {
            sys::gfx_submit(
                self.buf.as_ptr(),
                self.len as u32,
                sprites.as_ptr(),
                sprites.len() as u32,
            )
        };
        if r < 0 {
            Err(r)
        } else {
            Ok(r as u32)
        }
    }
}

/// One PCM output stream (16-bit samples).
pub struct Pcm(i32);

impl Pcm {
    pub fn open(rate: i32, channels: i32) -> Result<Pcm, i32> {
        let h = unsafe { sys::pcm_open(rate, channels) };
        if h < 0 {
            Err(h)
        } else {
            Ok(Pcm(h))
        }
    }

    pub fn write(&self, frames: &[i16], count: i32) -> i32 {
        unsafe { sys::pcm_write(self.0, frames.as_ptr(), count) }
    }
}

impl Drop for Pcm {
    fn drop(&mut self) {
        unsafe { sys::pcm_close(self.0) };
    }
}

#[cfg(target_arch = "wasm32")]
#[panic_handler]
fn panic(_: &core::panic::PanicInfo) -> ! {
    core::arch::wasm32::unreachable() // a trap: the OS reports it and fails the app
}

/// Fixed ABI sensor layout; units and axes match the sensor service.
#[repr(C)]
#[derive(Default, Copy, Clone)]
pub struct SensorSample {
    pub sensor: u8,
    pub quality: u8,
    pub flags: u8,
    pub reserved: u8,
    pub missed: u32,
    pub t_us: i64,
    pub v: [f32; 4],
}

pub fn save(slot: &str, bytes: &[u8]) -> i32 {
    unsafe {
        sys::save_write(
            slot.as_ptr(),
            slot.len() as u32,
            bytes.as_ptr(),
            bytes.len() as u32,
        )
    }
}
pub fn load(slot: &str, bytes: &mut [u8]) -> i32 {
    unsafe {
        sys::save_read(
            slot.as_ptr(),
            slot.len() as u32,
            bytes.as_mut_ptr(),
            bytes.len() as u32,
        )
    }
}
pub fn remove(slot: &str) -> i32 {
    unsafe { sys::save_remove(slot.as_ptr(), slot.len() as u32) }
}

/// A capture lease; drop closes it, app termination also reclaims it.
pub struct Mic(i32);
impl Mic {
    pub fn open(rate: i32, mode: i32) -> Result<Self, i32> {
        let h = unsafe { sys::mic_open(rate, mode) };
        if h < 0 {
            Err(h)
        } else {
            Ok(Self(h))
        }
    }
    pub fn read(&self, samples: &mut [i16]) -> i32 {
        if samples.len() > 4096 {
            return -1;
        }
        unsafe { sys::mic_read(self.0, samples.as_mut_ptr(), samples.len() as i32) }
    }
}
impl Drop for Mic {
    fn drop(&mut self) {
        unsafe { sys::mic_close(self.0) };
    }
}

/// A sensor subscription; no new sample returns GIII_ERR_AGAIN.
pub struct Sensor(i32);
impl Sensor {
    pub fn open(kind: i32, hz: i32) -> Result<Self, i32> {
        let h = unsafe { sys::sensor_open(kind, hz) };
        if h < 0 {
            Err(h)
        } else {
            Ok(Self(h))
        }
    }
    pub fn read(&self) -> Result<SensorSample, i32> {
        let mut sample = SensorSample::default();
        let r = unsafe { sys::sensor_read(self.0, &mut sample) };
        if r < 0 {
            Err(r)
        } else {
            Ok(sample)
        }
    }
}
impl Drop for Sensor {
    fn drop(&mut self) {
        unsafe { sys::sensor_close(self.0) };
    }
}
const _: [(); 32] = [(); core::mem::size_of::<SensorSample>()];

/// Fixed 32-byte external bus request, identical to the C SDK wire layout.
#[repr(C)]
#[derive(Default, Copy, Clone)]
pub struct BusRequest {
    pub port: [u8; 4],
    pub function: u8,
    pub naddr: u8,
    pub pins: u8,
    pub reserved: u8,
    pub addrs: [u8; 8],
    pub hz: u32,
    pub timeout_ms: u32,
    pub baud: u32,
    pub power_ma: u16,
    pub modes: [u8; 2],
}
/// Device registry record (96 bytes); enumerate slots 0..23.
#[repr(C)]
#[derive(Default, Copy, Clone)]
pub struct Device {
    pub source: u8,
    pub nvalue: u8,
    pub reserved: [u8; 6],
    pub t_us: i64,
    pub value: [f32; 3],
    pub name: [u8; 24],
    pub feature: [u8; 32],
    pub unit: [u8; 8],
    pub tail: [u8; 4],
}
