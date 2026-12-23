use crate::arch::aarch64::timer::{init_arm64_generic_timer, reload_arm64_timer};
use crate::hal::{ArchVSpace, CurrentArch};
use crate::sched::{
    freeze_current_and_switch, select_next_ready_tid, CURRENT_TID, MAX_THREADS, UNIFIED_TCB_POOL,
};
use crate::syscall_dispatch::unified_syscall_handler;
use crate::{kprintln, TELEMETRY_PAGE, ZAGENT_STATE_NAMES, ZINIT_STATE_NAMES, ZNPUD_STATE_NAMES};
use core::arch::{asm, global_asm};
use core::ptr::{read_volatile, write_volatile};
use core::sync::atomic::Ordering;

const GICD_BASE: usize = 0x0800_0000;
const GICC_BASE: usize = 0x0801_0000;

extern "C" {
    static arm64_exception_vectors: u8;
}

pub unsafe fn init_exceptions_and_gic() {
    let vec_addr = &arm64_exception_vectors as *const u8 as usize;
    asm!("msr vbar_el1, {vbar}", "isb", vbar = in(reg) vec_addr, options(nostack));

    write_volatile(GICD_BASE as *mut u32, 1);
    write_volatile((GICD_BASE + 0x100) as *mut u32, 1 << 30);
    write_volatile((GICC_BASE + 0x004) as *mut u32, 0xFF);
    write_volatile(GICC_BASE as *mut u32, 1);
    init_arm64_generic_timer();
}

global_asm!(
    r#"
.section .text
.align 11
.globl arm64_exception_vectors
arm64_exception_vectors:
    .balign 128; b unhandled_arm_exc
    .balign 128; b unhandled_arm_exc
    .balign 128; b unhandled_arm_exc
    .balign 128; b unhandled_arm_exc
    .balign 128; b unhandled_arm_exc
    .balign 128; b unhandled_arm_exc
    .balign 128; b unhandled_arm_exc
    .balign 128; b unhandled_arm_exc
.balign 128; b el0_sync_entry
.balign 128; b el0_irq_entry
    .balign 128; b unhandled_arm_exc
    .balign 128; b unhandled_arm_exc
    .balign 128; b unhandled_arm_exc
    .balign 128; b unhandled_arm_exc
    .balign 128; b unhandled_arm_exc
    .balign 128; b unhandled_arm_exc

unhandled_arm_exc:
    wfe
    b unhandled_arm_exc

.macro SAVE_EL0_CONTEXT
    sub sp, sp, #288
stp x0,  x1,  [sp, #16 * 0];  stp x2,  x3,  [sp, #16 * 1]
stp x4,  x5,  [sp, #16 * 2];  stp x6,  x7,  [sp, #16 * 3]
stp x8,  x9,  [sp, #16 * 4];  stp x10, x11, [sp, #16 * 5]
stp x12, x13, [sp, #16 * 6];  stp x14, x15, [sp, #16 * 7]
stp x16, x17, [sp, #16 * 8];  stp x18, x19, [sp, #16 * 9]
stp x20, x21, [sp, #16 * 10]; stp x22, x23, [sp, #16 * 11]
stp x24, x25, [sp, #16 * 12]; stp x26, x27, [sp, #16 * 13]
    stp x28, x29, [sp, #16 * 14]
mrs x10, elr_el1; mrs x11, spsr_el1; stp x30, x10, [sp, #16 * 15]
mrs x12, sp_el0; stp x11, x12, [sp, #16 * 16]
.endm

.macro RESTORE_EL0_CONTEXT
ldp x11, x12, [sp, #16 * 16]; ldp x30, x10, [sp, #16 * 15]
msr sp_el0, x12; msr spsr_el1, x11; msr elr_el1, x10
ldp x28, x29, [sp, #16 * 14]; ldp x26, x27, [sp, #16 * 13]
ldp x24, x25, [sp, #16 * 12]; ldp x22, x23, [sp, #16 * 11]
ldp x20, x21, [sp, #16 * 10]; ldp x18, x19, [sp, #16 * 9]
ldp x16, x17, [sp, #16 * 8];  ldp x14, x15, [sp, #16 * 7]
ldp x12, x13, [sp, #16 * 6];  ldp x10, x11, [sp, #16 * 5]
ldp x8,  x9,  [sp, #16 * 4];  ldp x6,  x7,  [sp, #16 * 3]
ldp x4,  x5,  [sp, #16 * 2];  ldp x2,  x3,  [sp, #16 * 1]
    ldp x0,  x1,  [sp, #16 * 0]
    add sp, sp, #288
    eret
.endm

el0_sync_entry:
    SAVE_EL0_CONTEXT
    mov x0, sp
    bl rust_arm64_sync_handler
    RESTORE_EL0_CONTEXT

el0_irq_entry:
    SAVE_EL0_CONTEXT
    mov x0, sp
    bl rust_arm64_irq_handler
    RESTORE_EL0_CONTEXT
"#
);

#[repr(C)]
#[derive(Clone, Copy)]
pub struct Arm64FullFrame {
    pub regs: [usize; 31],
    pub elr: usize,
    pub spsr: usize,
    pub sp_el0: usize,
}

static mut ARM64_SAVED_FRAMES: [Arm64FullFrame; MAX_THREADS] = [Arm64FullFrame {
    regs: [0; 31],
    elr: 0,
    spsr: 0,
    sp_el0: 0,
}; MAX_THREADS];

pub unsafe fn reset_saved_frame(tid: usize) {
    if tid < MAX_THREADS {
        ARM64_SAVED_FRAMES[tid].elr = 0;
    }
}

unsafe fn load_fresh_tcb_to_frame(tf: &mut Arm64FullFrame, tid: usize) {
    let tcb = UNIFIED_TCB_POOL[tid];
    tf.regs = [0; 31];
    tf.regs[0] = tcb.arg0;
    tf.elr = tcb.pc;
    tf.spsr = tcb.status_reg;
    tf.sp_el0 = tcb.sp;
}

#[no_mangle]
extern "C" fn rust_arm64_irq_handler(frame: *mut Arm64FullFrame) {
    unsafe {
        let iar = read_volatile((GICC_BASE + 0x00C) as *const u32);
        if (iar & 0x3FF) == 30 {
            let tf = &mut *frame;
            ARM64_SAVED_FRAMES[CURRENT_TID] = *tf;
            let next_tid = select_next_ready_tid(0);
            if ARM64_SAVED_FRAMES[next_tid].elr == 0 {
                load_fresh_tcb_to_frame(tf, next_tid);
            } else {
                *tf = ARM64_SAVED_FRAMES[next_tid];
            }
            CurrentArch::switch_vspace(UNIFIED_TCB_POOL[next_tid].vspace_root);
            reload_arm64_timer();
        }
        write_volatile((GICC_BASE + 0x010) as *mut u32, iar);
    }
}

#[no_mangle]
extern "C" fn rust_arm64_sync_handler(frame: *mut Arm64FullFrame) {
    let esr: u64;
    let far: u64;
    unsafe {
        asm!("mrs {}, esr_el1", out(reg) esr, options(nomem, nostack));
        asm!("mrs {}, far_el1", out(reg) far, options(nomem, nostack));
    }
    let ec = (esr >> 26) & 0x3F;
    let tf = unsafe { &mut *frame };

    if ec == 0x15 {
        tf.regs[0] = unified_syscall_handler(tf.regs[8], tf.regs[0], tf.regs[1], tf.regs[2], 0);
    } else if ec == 0x24 {
        unsafe {
            let (tid, next_tcb) = freeze_current_and_switch(0);
            let st_id = TELEMETRY_PAGE.last_states[tid].load(Ordering::Acquire) as usize;
            let (name, tbl) = match tid {
                0 => ("z-init#A", ZINIT_STATE_NAMES),
                1 => ("z-npud", ZNPUD_STATE_NAMES),
                2 => ("z-agentd", ZAGENT_STATE_NAMES),
                3 => ("z-init#B", ZINIT_STATE_NAMES),
                4 => ("z-shell", &["InteractiveLoop"] as &[&str]),
                _ => ("Unknown", &[] as &[&str]),
            };
            kprintln!("\n[ARM64 DataAbort 凍結] 服務 '{}' 違規存取！當機位置: State='{}' (ID={}) | FAR={:#x}", name, tbl.get(st_id).copied().unwrap_or("Unknown"), st_id, far);
            TELEMETRY_PAGE
                .fault_tid
                .store(tid as u32, Ordering::Relaxed);
            TELEMETRY_PAGE
                .fault_state
                .store(st_id as u32, Ordering::Relaxed);
            TELEMETRY_PAGE.fault_pending.store(1, Ordering::Release);

            let next_tid = CURRENT_TID;
            if ARM64_SAVED_FRAMES[next_tid].elr == 0 {
                load_fresh_tcb_to_frame(tf, next_tid);
            } else {
                *tf = ARM64_SAVED_FRAMES[next_tid];
            }
            CurrentArch::switch_vspace(next_tcb.vspace_root);
        }
    } else {
        panic!("ARM64 Unhandled Sync Fault EC={:#x} FAR={:#x}", ec, far);
    }
}

pub unsafe fn enter_el0_process(entry_addr: usize, user_stack_top: usize, boot_arg: usize) -> ! {
    asm!(
    "msr sp_el0, {stack}", "msr elr_el1, {entry}", "msr spsr_el1, xzr", "mov x0, {arg}", "eret",
    stack = in(reg) user_stack_top, entry = in(reg) entry_addr, arg = in(reg) boot_arg, options(noreturn)
            );
}
