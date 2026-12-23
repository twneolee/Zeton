use crate::arch::riscv64::timer::set_sbi_next_timer;
use crate::hal::{ArchVSpace, CurrentArch};
use crate::sched::{
    freeze_current_and_switch, select_next_ready_tid, CURRENT_TID, MAX_THREADS, UNIFIED_TCB_POOL,
};
use crate::syscall_dispatch::unified_syscall_handler;
use crate::{kprintln, TELEMETRY_PAGE, ZAGENT_STATE_NAMES, ZINIT_STATE_NAMES, ZNPUD_STATE_NAMES};
use core::arch::{asm, global_asm};
use core::sync::atomic::Ordering;

extern "C" {
    fn riscv64_trap_entry();
}

pub unsafe fn init_traps_and_timer(kernel_trap_stack_top: usize) {
    let entry_addr = riscv64_trap_entry as usize;
    asm!(
    "csrw stvec, {vec}", "csrw sscratch, {ksp}", "li {sum}, (1 << 18)", "csrs sstatus, {sum}",
    vec = in(reg) entry_addr, ksp = in(reg) kernel_trap_stack_top, sum = out(reg) _, options(nostack)
            );
    set_sbi_next_timer(100_000);
}

global_asm!(
    r#"
.section .text
.align 4
.globl riscv64_trap_entry
riscv64_trap_entry:
        csrrw sp, sscratch, sp
    addi sp, sp, -264
sd x1,  0*8(sp);  sd x3,  2*8(sp);  sd x4,  3*8(sp);  sd x5,  4*8(sp)
sd x6,  5*8(sp);  sd x7,  6*8(sp);  sd x8,  7*8(sp);  sd x9,  8*8(sp)
sd x10, 9*8(sp);  sd x11, 10*8(sp); sd x12, 11*8(sp); sd x13, 12*8(sp)
sd x14, 13*8(sp); sd x15, 14*8(sp); sd x16, 15*8(sp); sd x17, 16*8(sp)
sd x18, 17*8(sp); sd x19, 18*8(sp); sd x20, 19*8(sp); sd x21, 20*8(sp)
sd x22, 21*8(sp); sd x23, 22*8(sp); sd x24, 23*8(sp); sd x25, 24*8(sp)
sd x26, 25*8(sp); sd x27, 26*8(sp); sd x28, 27*8(sp); sd x29, 28*8(sp)
sd x30, 29*8(sp); sd x31, 30*8(sp)

csrr t0, sscratch; sd t0, 1*8(sp)
csrr t1, sepc;     sd t1, 31*8(sp)

        mv a0, sp
    call rust_riscv64_trap_handler

ld t1, 31*8(sp); csrw sepc, t1
ld t0, 1*8(sp)

ld x1,  0*8(sp);  ld x3,  2*8(sp);  ld x4,  3*8(sp);  ld x5,  4*8(sp)
ld x6,  5*8(sp);  ld x7,  6*8(sp);  ld x8,  7*8(sp);  ld x9,  8*8(sp)
ld x10, 9*8(sp);  ld x11, 10*8(sp); ld x12, 11*8(sp); ld x13, 12*8(sp)
ld x14, 13*8(sp); ld x15, 14*8(sp); ld x16, 15*8(sp); ld x17, 16*8(sp)
ld x18, 17*8(sp); ld x19, 18*8(sp); ld x20, 19*8(sp); ld x21, 20*8(sp)
ld x22, 21*8(sp); ld x23, 22*8(sp); ld x24, 23*8(sp); ld x25, 24*8(sp)
ld x26, 25*8(sp); ld x27, 26*8(sp); ld x28, 27*8(sp); ld x29, 28*8(sp)
ld x30, 29*8(sp); ld x31, 30*8(sp)

    addi sp, sp, 264
csrw sscratch, sp
mv sp, t0
        sret
"#
);

#[repr(C)]
#[derive(Clone, Copy)]
pub struct Rv64TrapFrame {
    pub regs: [usize; 31],
    pub sepc: usize,
}

static mut RV64_SAVED_FRAMES: [Rv64TrapFrame; MAX_THREADS] = [Rv64TrapFrame {
    regs: [0; 31],
    sepc: 0,
}; MAX_THREADS];

pub unsafe fn reset_saved_frame(tid: usize) {
    if tid < MAX_THREADS {
        RV64_SAVED_FRAMES[tid].sepc = 0;
    }
}

unsafe fn load_fresh_rv_tcb(tf: &mut Rv64TrapFrame, tid: usize) {
    let tcb = UNIFIED_TCB_POOL[tid];
    tf.regs = [0; 31];
    tf.regs[1] = tcb.sp;
    tf.regs[9] = tcb.arg0;
    tf.sepc = tcb.pc;
}

#[no_mangle]
extern "C" fn rust_riscv64_trap_handler(frame: *mut Rv64TrapFrame) {
    let scause: usize;
    let stval: usize;
    unsafe {
        asm!("csrr {}, scause", out(reg) scause, options(nomem, nostack));
        asm!("csrr {}, stval", out(reg) stval, options(nomem, nostack));
    }
    let tf = unsafe { &mut *frame };

    if scause == ((1usize << 63) | 5) {
        unsafe {
            RV64_SAVED_FRAMES[CURRENT_TID] = *tf;
            let next_tid = select_next_ready_tid(0);
            if RV64_SAVED_FRAMES[next_tid].sepc == 0 {
                load_fresh_rv_tcb(tf, next_tid);
            } else {
                *tf = RV64_SAVED_FRAMES[next_tid];
            }
            CurrentArch::switch_vspace(UNIFIED_TCB_POOL[next_tid].vspace_root);
            set_sbi_next_timer(100_000);
        }
    } else if scause == 8 {
        tf.sepc += 4;
        tf.regs[9] = unified_syscall_handler(tf.regs[16], tf.regs[9], tf.regs[10], tf.regs[11], 0);
    } else if scause == 13 || scause == 15 {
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
            kprintln!("\n[RV64 PageFault 凍結] 服務 '{}' 違規存取！當機位置: State='{}' (ID={}) | stval={:#x}", name, tbl.get(st_id).copied().unwrap_or("Unknown"), st_id, stval);
            TELEMETRY_PAGE
                .fault_tid
                .store(tid as u32, Ordering::Relaxed);
            TELEMETRY_PAGE
                .fault_state
                .store(st_id as u32, Ordering::Relaxed);
            TELEMETRY_PAGE.fault_pending.store(1, Ordering::Release);

            let next_tid = CURRENT_TID;
            if RV64_SAVED_FRAMES[next_tid].sepc == 0 {
                load_fresh_rv_tcb(tf, next_tid);
            } else {
                *tf = RV64_SAVED_FRAMES[next_tid];
            }
            CurrentArch::switch_vspace(next_tcb.vspace_root);
        }
    } else {
        panic!(
            "RISC-V 64 Unhandled Trap scause={:#x} stval={:#x}",
            scause, stval
        );
    }
}

pub unsafe fn enter_umode_process(entry_addr: usize, user_stack_top: usize, boot_arg: usize) -> ! {
    asm!(
    "csrw sepc, {entry}", "li {spp}, (1 << 8)", "csrc sstatus, {spp}",
    "li {spie}, (1 << 5)", "csrs sstatus, {spie}", "mv a0, {arg}", "mv sp, {stack}", "sret",
    entry = in(reg) entry_addr, stack = in(reg) user_stack_top, arg = in(reg) boot_arg,
    spp = out(reg) _, spie = out(reg) _, options(noreturn)
            );
}
