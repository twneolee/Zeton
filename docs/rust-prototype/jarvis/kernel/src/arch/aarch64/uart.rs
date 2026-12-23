use crate::hal::{ArchConsole, CurrentArch};
use core::fmt::{self, Write};
use core::ptr::{read_volatile, write_volatile};

const PL011: usize = 0x0900_0000;
pub struct EarlyPl011;
impl Write for EarlyPl011 {
    fn write_str(&mut self, s: &str) -> fmt::Result {
        for b in s.bytes() {
            if b == b'\n' {
                CurrentArch::putchar(b'\r');
            }
            CurrentArch::putchar(b);
        }
        Ok(())
    }
}
impl ArchConsole for CurrentArch {
    fn putchar(ch: u8) {
        unsafe {
            while (read_volatile((PL011 + 0x18) as *const u32) & (1 << 5)) != 0 {}
            write_volatile(PL011 as *mut u32, ch as u32);
        }
    }
    fn try_getchar() -> Option<u8> {
        unsafe {
            if (read_volatile((PL011 + 0x18) as *const u32) & (1 << 4)) == 0 {
                Some((read_volatile(PL011 as *const u32) & 0xFF) as u8)
            } else {
                None
            }
        }
    }
}
