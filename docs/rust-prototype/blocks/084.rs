#![no_std]

use core::fmt::{self, Write};
use core::ptr::{read_volatile, write_volatile};

/// QEMU aarch64 virt 平台的 PL011 UART 實體基底位址
const PL011_BASE: usize = 0x0900_0000;
const UART_DR: usize = 0x00;        // Data Register
const UART_FR: usize = 0x18;        // Flag Register
const FR_TXFF: u32 = 1 << 5;        // Transmit FIFO Full 旗標

pub struct EarlyPl011;

impl EarlyPl011 {
    pub fn putchar(&self, c: u8) {
        unsafe {
            let fr = (PL011_BASE + UART_FR) as *const u32;
            let dr = (PL011_BASE + UART_DR) as *mut u32;
            // 等待傳送 FIFO 有空位
            while (read_volatile(fr) & FR_TXFF) != 0 {}
            write_volatile(dr, c as u32);
        }
    }
}

impl Write for EarlyPl011 {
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
