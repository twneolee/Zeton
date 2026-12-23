use core::arch::{asm, global_asm};
use core::ptr::write_volatile;
use core::sync::atomic::Ordering;
use crate::TELEMETRY_PAGE;

pub const KBD_IRQ_VECTOR: u8 = 33; // IRQ 1 -> IDT Vector 33

#[inline(always)]
unsafe fn outb(port: u16, val: u8) {
    asm!("out dx, al", in("dx") port, in("al") val, options(nomem, nostack));
}

#[inline(always)]
unsafe fn inb(port: u16) -> u8 {
    let ret: u8;
    asm!("in al, dx", out("al") ret, in("dx") port, options(nomem, nostack));
    ret
}

/// 初始化 8259 PIC 重映射至 Vector 32..47 並僅解開 IRQ 1 (PS/2 鍵盤) 遮罩
pub unsafe fn init_ps2_keyboard() {
    // 重映射 Master/Slave PIC 至 0x20 (32) 與 0x28 (40)，避免與 CPU 例外 0..31 衝突
    outb(0x20, 0x11);
    outb(0xA0, 0x11);
    outb(0x21, 0x20);
    outb(0xA1, 0x28);
    outb(0x21, 0x04);
    outb(0xA1, 0x02);
    outb(0x21, 0x01);
    outb(0xA1, 0x01);

    // 遮蔽所有 PIC 中斷，僅開啟 IRQ 1 (bit 1 = 0 -> 0xFD) 接收 PS/2 鍵盤按鍵！
    outb(0x21, 0xFD);
    outb(0xA1, 0xFF);

    // 清空 PS/2 鍵盤控制器殘留緩衝區
    while (inb(0x64) & 0x01) != 0 {
        let _ = inb(0x60);
    }
}

/// Scan Code Set 1 (Make Code) 轉 ASCII 字元表
fn scancode_to_ascii(sc: u8) -> Option<u8> {
    match sc {
        0x02..=0x0A => Some(b'1' + (sc - 0x02)),
        0x0B => Some(b'0'),
        0x0E => Some(0x08), // Backspace
        0x1C => Some(b'\n'), // Enter
        0x39 => Some(b' '),  // Space
        0x10 => Some(b'q'), 0x11 => Some(b'w'), 0x12 => Some(b'e'), 0x13 => Some(b'r'),
        0x14 => Some(b't'), 0x15 => Some(b'y'), 0x16 => Some(b'u'), 0x17 => Some(b'i'),
        0x18 => Some(b'o'), 0x19 => Some(b'p'),
        0x1E => Some(b'a'), 0x1F => Some(b's'), 0x20 => Some(b'd'), 0x21 => Some(b'f'),
        0x22 => Some(b'g'), 0x23 => Some(b'h'), 0x24 => Some(b'j'), 0x25 => Some(b'k'),
        0x26 => Some(b'l'),
        0x2C => Some(b'z'), 0x2D => Some(b'x'), 0x2E => Some(b'c'), 0x2F => Some(b'v'),
        0x30 => Some(b'b'), 0x31 => Some(b'n'), 0x32 => Some(b'm'),
        0x0C => Some(b'-'),
        _ => None,
    }
}

/// 將解碼後的 ASCII 按鍵推入無鎖環形緩衝區，供 Ring 3 的 z-shell 零拷貝讀取
pub unsafe fn push_key_to_ring(ch: u8) {
    let head = TELEMETRY_PAGE.kbd_head.load(Ordering::Relaxed) as usize;
    let next = (head + 1) % 64;
    if next != (TELEMETRY_PAGE.kbd_tail.load(Ordering::Acquire) as usize) {
        let buf_ptr = &raw const TELEMETRY_PAGE.kbd_ring as *mut u8;
        write_volatile(buf_ptr.add(head), ch);
        TELEMETRY_PAGE.kbd_head.store(next as u32, Ordering::Release);
    }
}

extern "C" {
    pub fn ps2_keyboard_irq_entry();
}

global_asm!(r#"
.section .text
.globl ps2_keyboard_irq_entry
ps2_keyboard_irq_entry:
    push rax; push rcx; push rdx; push rsi; push rdi; push r8; push r9; push r10; push r11
    call rust_ps2_keyboard_irq
    pop r11; pop r10; pop r9; pop r8; pop rdi; pop rsi; pop rdx; pop rcx; pop rax
    iretq
"#);

#[no_mangle]
extern "C" fn rust_ps2_keyboard_irq() {
    unsafe {
        let sc = inb(0x60);
        // 僅處理按下事件 (最高位 bit 7 == 0)
        if (sc & 0x80) == 0 {
            if let Some(ch) = scancode_to_ascii(sc) {
                push_key_to_ring(ch);
            }
        }
        // 發送 EOI 給 Master PIC (Port 0x20)
        outb(0x20, 0x20);
    }
}
