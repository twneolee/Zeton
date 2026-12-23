use crate::hal::{ArchConsole, CurrentArch};
use core::fmt::{self, Write};
use core::ptr::{read_volatile, write_volatile};

const UART0: usize = 0x1000_0000;
pub struct EarlyUart;
impl Write for EarlyUart {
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
            while (read_volatile((UART0 + 5) as *const u8) & (1 << 5)) == 0 {}
            write_volatile(UART0 as *mut u8, ch);
        }
    }
    fn try_getchar() -> Option<u8> {
        unsafe {
            if (read_volatile((UART0 + 5) as *const u8) & 0x01) != 0 {
                Some(read_volatile(UART0 as *const u8))
            } else {
                None
            }
        }
    }
}
