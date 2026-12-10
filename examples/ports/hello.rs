#![no_std]
#![no_main]
extern "C" {
    fn print(s: *const u8);
}
#[no_mangle]
pub extern "C" fn main(_argc: i32, _argv: *const *const u8) -> i32 {
    // The string has static lifetime and a C terminator.
    unsafe { print(b"PORT-RUST-OK\n\0".as_ptr()); }
    0
}
