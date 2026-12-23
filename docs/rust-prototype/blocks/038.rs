use core::arch::asm;
use core::fmt::{self, Write};

const COM1_PORT: u16 = 0x3F8;

#[inline]
unsafe fn outb(port: u16, val: u8) {
    asm!("out dx, al", in("dx") port, in("al") val, options(nomem, nostack, preserves_flags));
}

#[inline]
unsafe fn inb(port: u16) -> u8 {
    let ret: u8;
    asm!("in al, dx", out("al") ret, in("dx") port, options(nomem, nostack, preserves_flags));
    ret
}

pub struct EarlyCom1;

impl EarlyCom1 {
    pub fn init() {
        unsafe {
            outb(COM1_PORT + 1, 0x00); // 關閉中斷
            outb(COM1_PORT + 3, 0x80); // 開啟 DLAB 設定鮑率
            outb(COM1_PORT + 0, 0x01); // 除數低位 = 1 (115200 bps)
            outb(COM1_PORT + 1, 0x00); // 除數高位 = 0
            outb(COM1_PORT + 3, 0x03); // 8 bits, 無同位檢查, 1 停止位 (8N1)
            outb(COM1_PORT + 2, 0xC7); // 啟用並清空 FIFO
        }
    }

    pub fn putchar(&self, c: u8) {
        unsafe {
            while (inb(COM1_PORT + 5) & 0x20) == 0 {}
            outb(COM1_PORT, c);
        }
    }
}

impl Write for EarlyCom1 {
    fn write_str(&mut self, s: &str) -> fmt::Result {
        for byte in s.bytes() {
            if byte == b'\n' {
                self.putchar(b'\r');
            }
            self.putchar(byte);
        }
        Ok(())
    }
}
