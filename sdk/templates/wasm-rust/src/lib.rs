#![no_std]
#[no_mangle]
pub extern "C" fn giii_start() -> i32 { giii::log(1, "Hello GiiiCon"); 0 }
#[no_mangle]
pub extern "C" fn giii_event(_: i32, _: i32, _: i32, _: i32, _: i64) -> i32 { 0 }
