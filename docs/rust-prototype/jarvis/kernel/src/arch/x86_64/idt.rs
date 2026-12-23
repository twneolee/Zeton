use core::arch::{asm, global_asm};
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
