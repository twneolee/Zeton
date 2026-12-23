from pathlib import Path
import zipfile

ROOT = Path("jarvis")
ZIP_NAME = Path("zeron-os-jarvis-final.zip")
EXCLUDE_DIRS = {"target", ".git"}

FILES_PART24 = {
    # 1. 更新根目錄 Cargo.toml：將 servers/z-shell 加入工作區成員
    "Cargo.toml": r'''[workspace]
resolver = "2"
members = [
    "kernel",
    "libs/zeron-syscall",
    "libs/zeron-scxml",
    "libs/zeron-tiny-infer",
    "servers/z-init",
    "servers/z-npud",
    "servers/z-agentd",
    "servers/z-shell",
    "tests/e2e_simulation",
]

[profile.dev]
panic = "abort"

[profile.release]
panic = "abort"
opt-level = 2
lto = true
''',

    # 2. 新增 PS/2 鍵盤與 PIC/IOAPIC IRQ 1 中斷驅動 (kernel/src/arch/x86_64/keyboard.rs)
    "kernel/src/arch/x86_64/keyboard.rs": r'''use core::arch::{asm, global_asm};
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
''',

    # 3. 更新 x86_64 模組匯出 keyboard，並在 idt.rs 註冊 Vector 33
    "kernel/src/arch/x86_64/mod.rs": "pub mod idt;\npub mod keyboard;\npub mod sched;\npub mod smp;\npub mod syscall;\npub mod uart;\npub mod vga;\npub mod vspace;\n",

    "kernel/src/arch/x86_64/idt.rs": r'''use core::arch::{asm, global_asm};
use core::sync::atomic::Ordering;
use crate::arch::x86_64::keyboard::{ps2_keyboard_irq_entry, KBD_IRQ_VECTOR};
use crate::arch::x86_64::sched::{apic_timer_irq_entry, freeze_faulted_and_yield, InterruptFrame, TIMER_VECTOR};
use crate::{kprintln, TELEMETRY_PAGE, ZAGENT_STATE_NAMES, ZINIT_STATE_NAMES, ZNPUD_STATE_NAMES};

#[repr(C, packed)]
#[derive(Clone, Copy)]
struct IdtEntry {
    offset_low: u16, selector: u16, ist: u8, type_attr: u8,
    offset_mid: u16, offset_high: u32, zero: u32,
}
impl IdtEntry {
    const fn missing() -> Self { Self { offset_low: 0, selector: 0, ist: 0, type_attr: 0, offset_mid: 0, offset_high: 0, zero: 0 } }
    fn new_gate(h: usize) -> Self {
        Self { offset_low: h as u16, selector: 0x08, ist: 0, type_attr: 0x8E, offset_mid: (h >> 16) as u16, offset_high: (h >> 32) as u32, zero: 0 }
    }
}
#[repr(C, packed)]
struct IdtPtr { limit: u16, base: u64 }
static mut IDT: [IdtEntry; 256] = [IdtEntry::missing(); 256];
extern "C" { fn page_fault_entry(); }

pub unsafe fn init_idt() {
    IDT[14] = IdtEntry::new_gate(page_fault_entry as usize);
    IDT[TIMER_VECTOR as usize] = IdtEntry::new_gate(apic_timer_irq_entry as usize);
    IDT[KBD_IRQ_VECTOR as usize] = IdtEntry::new_gate(ps2_keyboard_irq_entry as usize);
    let ptr = IdtPtr { limit: (core::mem::size_of::<[IdtEntry; 256]>() - 1) as u16, base: IDT.as_ptr() as u64 };
    asm!("lidt [{}]", in(reg) &ptr, options(readonly, nostack, preserves_flags));
}

global_asm!(r#"
.section .text
.globl page_fault_entry
page_fault_entry:
    xchg r15, [rsp]
    push r14; push r13; push r12; push r11; push r10; push r9; push r8
    push rbp; push rdi; push rsi; push rdx; push rcx; push rbx; push rax
    mov rdi, rsp
    mov rsi, r15
    call rust_page_fault_handler
    pop rax; pop rbx; pop rcx; pop rdx; pop rsi; pop rdi; pop rbp
    pop r8;  pop r9;  pop r10; pop r11; pop r12; pop r13; pop r14; pop r15
    iretq
"#);

#[no_mangle]
extern "C" fn rust_page_fault_handler(frame: *mut InterruptFrame, error_code: usize) {
    let fault_va: usize;
    let fault_rip: usize;
    unsafe { asm!("mov {}, cr2", out(reg) fault_va, options(nomem, nostack)); fault_rip = (*frame).rip; }
    if (error_code & 0x4) != 0 {
        let tid = unsafe { freeze_faulted_and_yield(frame) };
        let st_id = unsafe { TELEMETRY_PAGE.last_states[tid].load(Ordering::Acquire) as usize };
        let (name, tbl) = match tid {
            0 => ("z-init#A", ZINIT_STATE_NAMES),
            1 => ("z-npud", ZNPUD_STATE_NAMES),
            2 => ("z-agentd", ZAGENT_STATE_NAMES),
            3 => ("z-init#B", ZINIT_STATE_NAMES),
            4 => ("z-shell", &["InteractiveLoop"] as &[&str]),
            _ => ("Unknown", &[] as &[&str]),
        };
        let st_name = tbl.get(st_id).copied().unwrap_or("Unknown");
        kprintln!("\n[Kernel #PF 凍結] 服務 '{}' 違規存取！當機位置: State='{}' (ID={}) | FaultVA={:#x}, RIP={:#x}", name, st_name, st_id, fault_va, fault_rip);
        unsafe {
            TELEMETRY_PAGE.fault_tid.store(tid as u32, Ordering::Relaxed);
            TELEMETRY_PAGE.fault_state.store(st_id as u32, Ordering::Relaxed);
            TELEMETRY_PAGE.fault_pending.store(1, Ordering::Release);
        }
    } else {
        panic!("Kernel #PF VA={:#x} RIP={:#x}", fault_va, fault_rip);
    }
}
''',

    # 4. 更新 sched.rs：擴充 MAX_THREADS = 5 (加入 TID=4 z-shell 互動終端機進程)
    "kernel/src/arch/x86_64/sched.rs": r'''use core::arch::{asm, global_asm};
use core::ptr::{read_volatile, write_volatile};
use crate::arch::x86_64::vspace::switch_cr3;

const LAPIC_BASE: usize = 0xFEE0_0000;
const LAPIC_SVR: usize  = LAPIC_BASE + 0x0F0;
const LAPIC_EOI: usize  = LAPIC_BASE + 0x0B0;
const LAPIC_LVT_TIMER: usize = LAPIC_BASE + 0x320;
const LAPIC_TICR: usize = LAPIC_BASE + 0x380;
const LAPIC_TDCR: usize = LAPIC_BASE + 0x3E0;

pub const TIMER_VECTOR: u8 = 32;
pub const MAX_THREADS: usize = 5;

#[derive(Clone, Copy, PartialEq, Eq)]
pub enum ThreadState { Ready, Faulted }

#[repr(C)]
#[derive(Clone, Copy)]
pub struct InterruptFrame {
    pub r15: usize, pub r14: usize, pub r13: usize, pub r12: usize,
    pub r11: usize, pub r10: usize, pub r9: usize,  pub r8: usize,
    pub rbp: usize, pub rdi: usize, pub rsi: usize, pub rdx: usize,
    pub rcx: usize, pub rbx: usize, pub rax: usize,
    pub rip: usize, pub cs: usize,  pub rflags: usize, pub rsp: usize, pub ss: usize,
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct ThreadControlBlock {
    pub frame: InterruptFrame,
    pub cr3: usize,
    pub init_entry: usize,
    pub init_stack: usize,
    pub restart_count: usize,
    pub pinned_cpu: usize,
    pub state: ThreadState,
}

impl ThreadControlBlock {
    pub const fn empty() -> Self {
        Self {
            frame: InterruptFrame {
                r15: 0, r14: 0, r13: 0, r12: 0, r11: 0, r10: 0, r9: 0, r8: 0,
                rbp: 0, rdi: 0, rsi: 0, rdx: 0, rcx: 0, rbx: 0, rax: 0,
                rip: 0, cs: 0x23, rflags: 0x202, rsp: 0, ss: 0x1B,
            },
            cr3: 0, init_entry: 0, init_stack: 0, restart_count: 0, pinned_cpu: 0,
            state: ThreadState::Ready,
        }
    }
    pub fn new_ring3(entry: usize, stack_top: usize, arg0: usize, pml4: usize, cpu: usize) -> Self {
        let mut t = Self::empty();
        t.frame.rip = entry; t.frame.rsp = stack_top; t.frame.rdi = arg0;
        t.cr3 = pml4; t.init_entry = entry; t.init_stack = stack_top; t.pinned_cpu = cpu;
        t
    }
}

#[no_mangle]
pub static mut TCB_LIST: [ThreadControlBlock; MAX_THREADS] = [ThreadControlBlock::empty(); MAX_THREADS];
#[no_mangle]
pub static mut CURRENT_TID: usize = 0;

pub unsafe fn init_tcb_pool(e: [usize; 5], s: [usize; 5], a: [usize; 5], p: [usize; 5], c: [usize; 5]) {
    for i in 0..MAX_THREADS { TCB_LIST[i] = ThreadControlBlock::new_ring3(e[i], s[i], a[i], p[i], c[i]); }
    CURRENT_TID = 0;
}
