use core::fmt::{self, Write};
use core::ptr::{read_volatile, write_volatile};

/// QEMU RISC-V virt 平台的 NS16550 UART 實體基底位址
const UART0_BASE: usize = 0x1000_0000;
const UART_THR: usize = 0; // Transmit Holding Register
const UART_LSR: usize = 5; // Line Status Register
const LSR_TX_IDLE: u8 = 1 << 5;

pub struct EarlyUart;

impl EarlyUart {
    pub fn putchar(&self, c: u8) {
        unsafe {
            let lsr = (UART0_BASE + UART_LSR) as *const u8;
            let thr = (UART0_BASE + UART_THR) as *mut u8;
            // 輪詢等待傳送緩衝區空閒
            while (read_volatile(lsr) & LSR_TX_IDLE) == 0 {}
            write_volatile(thr, c);
        }
    }
}

impl Write for EarlyUart {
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

#[macro_export]
macro_rules! kprint {
    ($($arg:tt)*) => ({
        use core::fmt::Write;
        let _ = write!($crate::arch::riscv64::uart::EarlyUart, $($arg)*);
    });
}

#[macro_export]
macro_rules! kprintln {
    () => ($crate::kprint!("\n"));
    ($($arg:tt)*) => ($crate::kprint!("{}\n", format_args!($($arg)*)));
}
