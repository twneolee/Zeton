use core::ptr::write_volatile;
const VGA_BUF: usize = 0xB8000;
pub struct VgaText {
    row: usize,
    col: usize,
    attr: u8,
}
impl VgaText {
    pub const fn new(attr: u8) -> Self {
        Self {
            row: 0,
            col: 0,
            attr,
        }
    }
    pub fn clear(&mut self) {
        for i in 0..(80 * 25) {
            unsafe {
                write_volatile(
                    (VGA_BUF as *mut u16).add(i),
                    ((self.attr as u16) << 8) | b' ' as u16,
                );
            }
        }
        self.row = 0;
        self.col = 0;
    }
    pub fn write_str(&mut self, s: &str) {
        for b in s.bytes() {
            if b == b'\n' {
                self.row = (self.row + 1).min(24);
                self.col = 0;
                continue;
            }
            if self.col >= 80 {
                self.row = (self.row + 1).min(24);
                self.col = 0;
            }
            let idx = self.row * 80 + self.col;
            unsafe {
                write_volatile(
                    (VGA_BUF as *mut u16).add(idx),
                    ((self.attr as u16) << 8) | b as u16,
                );
            }
            self.col += 1;
        }
    }
}
