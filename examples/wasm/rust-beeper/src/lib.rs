//! The beeper sample in Rust (#9): same behaviour as examples/wasm/beeper.c.
#![no_std]

use giii::{Batch, Feature, Pcm};

static mut PCM: Option<Pcm> = None;
static mut TONE: [i16; 256] = [0; 256];
static mut CMDS: [u8; 256] = [0; 256];
static mut BEEPS: u32 = 0;

#[no_mangle]
pub extern "C" fn giii_start() -> i32 {
    unsafe {
        for (i, s) in (*core::ptr::addr_of_mut!(TONE)).iter_mut().enumerate() {
            *s = if (i / 8) & 1 == 1 { 8000 } else { -8000 };
        }
        if giii::feature("speaker") == Feature::Supported {
            PCM = Pcm::open(16000, 1).ok();
        }
    }
    giii::log(1, if giii::feature("imu.accel") == Feature::Supported {
        "rust: shake to beep"
    } else {
        "rust: tap to beep"
    });
    0
}

fn beep() {
    unsafe {
        BEEPS += 1;
        if let Some(p) = &*core::ptr::addr_of!(PCM) {
            p.write(&*core::ptr::addr_of!(TONE), 256);
        }
        let mut b = Batch::new(&mut *core::ptr::addr_of_mut!(CMDS));
        b.clear(if BEEPS & 1 == 1 { giii::rgb(0, 120, 60) } else { giii::rgb(0, 40, 20) })
            .text(10, 10, 300, 40, 0xFFFF, "beep");
        let _ = b.submit(&[]);
    }
}

#[no_mangle]
pub extern "C" fn giii_event(kind: i32, a: i32, _b: i32, _h: i32, _t: i64) -> i32 {
    let touch_down = kind == giii::EV_INPUT && (a & 0xFF) == 3 && ((a >> 8) & 0xFF) == 1;
    if (kind == giii::EV_SENSOR && a == 1) || touch_down {
        beep();
    } else if kind == giii::EV_STOP {
        unsafe { PCM = None };
    }
    0
}
