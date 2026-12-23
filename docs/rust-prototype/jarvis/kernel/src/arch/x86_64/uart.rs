use crate::hal::{ArchConsole, CurrentArch};
use core::arch::asm;
use core::fmt::{self, Write};

const COM1: u16 = 0x3F8;
unsafe fn outb(p: u16, v: u8) {
    asm!("out dx, al", in("dx") p, in("al") v, options(nomem, nostack));
}
unsafe fn inb(p: u16) -> u8 {
    let r: u8;
    asm!("in al, dx", out("al") r, in("dx") p, options(nomem, nostack));
    r
}
pub struct EarlyCom1;
impl EarlyCom1 {
    pub fn init() {
        unsafe {
            outb(COM1 + 1, 0x00);
            outb(COM1 + 3, 0x80);
            outb(COM1 + 0, 0x01);
            outb(COM1 + 1, 0x00);
            outb(COM1 + 3, 0x03);
            outb(COM1 + 2, 0xC7);
        }
    }
    pub fn putchar(&self, c: u8) {
        unsafe {
            while (inb(COM1 + 5) & 0x20) == 0 {}
            outb(COM1, c);
        }
    }
}
impl Write for EarlyCom1 {
    fn write_str(&mut self, s: &str) -> fmt::Result {
        for b in s.bytes() {
            if b == b'\n' {
                self.putchar(b'\r');
            }
            self.putchar(b);
        }
        Ok(())
    }
}
impl ArchConsole for CurrentArch {
    fn putchar(ch: u8) {
        EarlyCom1.putchar(ch);
    }
    fn try_getchar() -> Option<u8> {
        unsafe {
            if (inb(COM1 + 5) & 0x01) != 0 {
                Some(inb(COM1))
            } else {
                None
            }
        }
    }
}
