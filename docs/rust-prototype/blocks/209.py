from pathlib import Path
import zipfile

ROOT = Path("jarvis")
ZIP_NAME = Path("zeron-os-jarvis-final.zip")
EXCLUDE_DIRS = {"target", ".git"}

FILES_PART23 = {
    # 1. ARM64 與 RISC-V 64 獨立 User Space ELF64 連結腳本（統一連結於標準虛擬位址 0x400000）
    "servers/user_aarch64.ld": r'''OUTPUT_ARCH(aarch64)
ENTRY(_start)
SECTIONS {
    . = 0x400000;
    .text : ALIGN(4K) { *(.text.entry) *(.text .text.*) }
    .rodata : ALIGN(4K) { *(.rodata .rodata.*) }
    .data : ALIGN(4K) { *(.data .data.*) }
    .bss : ALIGN(4K) { *(COMMON) *(.bss .bss.*) }
}
''',
    "servers/user_riscv64.ld": r'''OUTPUT_ARCH(riscv)
ENTRY(_start)
SECTIONS {
    . = 0x400000;
    .text : ALIGN(4K) { *(.text.entry) *(.text .text.*) }
    .rodata : ALIGN(4K) { *(.rodata .rodata.*) }
    .data : ALIGN(4K) { *(.data .data.*) }
    .bss : ALIGN(4K) { *(COMMON) *(.bss .bss.*) }
}
''',

    # 2. 更新 ARM64 MMU：實作 ArchVSpace Trait，開放 map_4k_arm 與遙測頁 (0x6000_1000) 映射
    "kernel/src/arch/aarch64/mmu.rs": r'''use core::arch::asm;
use crate::hal::ArchVSpace;

pub const PTE_VALID: u64    = 1 << 0;
pub const PTE_TABLE: u64    = 1 << 1;
pub const PTE_PAGE: u64     = 1 << 1;
pub const PTE_BLOCK: u64    = 0 << 1;
pub const PTE_AF: u64       = 1 << 10;
pub const PTE_SH_INNER: u64 = 3 << 8;

pub const PTE_AP_RW_EL1: u64 = 0 << 6;
pub const PTE_AP_RW_EL0: u64 = 1 << 6;
pub const PTE_AP_RO_EL0: u64 = 3 << 6;

pub const PTE_ATTR_DEVICE: u64 = 0 << 2;
pub const PTE_ATTR_NORMAL: u64 = 1 << 2;

pub const SHARED_TENSOR_VA: usize = 0x0000_6000_0000;
pub const TELEMETRY_PAGE_VA: usize = 0x0000_6000_1000;
pub const PRIVATE_STACK_VA: usize  = 0x0000_7000_0000;

#[repr(C, align(4096))]
#[derive(Clone, Copy)]
pub struct ArmPageTable4K { pub entries: [u64; 512] }
impl ArmPageTable4K { pub const fn empty() -> Self { Self { entries: [0; 512] } } }

static mut ARM_PT_POOL: [ArmPageTable4K; 96] = [ArmPageTable4K::empty(); 96];
static mut ARM_PT_IDX: usize = 0;

unsafe fn alloc_pt() -> &'static mut ArmPageTable4K {
    let idx = ARM_PT_IDX;
    assert!(idx < 96, "ARM64 頁表池已耗盡");
    ARM_PT_IDX += 1;
    ARM_PT_POOL[idx] = ArmPageTable4K::empty();
    &mut ARM_PT_POOL[idx]
}

pub unsafe fn init_mmu_registers() {
    let mair: u64 = 0x0000_0000_0000_FF00;
    let tcr: u64 = (16 << 0) | (1 << 8) | (1 << 10) | (3 << 12) | (0 << 14) | (2 << 32);
    asm!("msr mair_el1, {mair}", "msr tcr_el1, {tcr}", "isb", mair = in(reg) mair, tcr = in(reg) tcr, options(nostack));
}

pub struct Arm64VSpace;

impl ArchVSpace for Arm64VSpace {
    unsafe fn create_process_vspace(
        stack_pa: usize,
        shm_pa: usize,
        telem_pa: usize,
        shm_writable: bool,
    ) -> usize {
        let l0 = alloc_pt();
        let l0_pa = l0 as *const _ as usize;

        // 1. 映射 GICv2 (0x0800_0000) 與 PL011 UART (0x0900_0000) 為 Device (僅 EL1 核心可見)
        let dev_flags = PTE_VALID | PTE_BLOCK | PTE_AF | PTE_AP_RW_EL1 | PTE_ATTR_DEVICE;
        map_2m_block_arm(l0_pa, 0x0800_0000, 0x0800_0000, dev_flags);
        map_2m_block_arm(l0_pa, 0x0900_0000, 0x0900_0000, dev_flags);

        // 2. 映射微核心程式碼區 (0x4000_0000 .. 0x4040_0000, 僅 EL1 核心可見)
        let kern_flags = PTE_VALID | PTE_BLOCK | PTE_AF | PTE_SH_INNER | PTE_AP_RW_EL1 | PTE_ATTR_NORMAL;
        map_2m_block_arm(l0_pa, 0x4000_0000, 0x4000_0000, kern_flags);
        map_2m_block_arm(l0_pa, 0x4020_0000, 0x4020_0000, kern_flags);

        // 3. 映射 EL0 私有堆疊、跨空間共享張量頁與遙測頁
        Self::map_user_page(l0_pa, PRIVATE_STACK_VA, stack_pa, true);
        Self::map_user_page(l0_pa, SHARED_TENSOR_VA, shm_pa, shm_writable);
        Self::map_user_page(l0_pa, TELEMETRY_PAGE_VA, telem_pa, true);

        l0_pa
    }

    unsafe fn map_user_page(root_pa: usize, va: usize, pa: usize, writable: bool) {
        let ap = if writable { PTE_AP_RW_EL0 } else { PTE_AP_RO_EL0 };
        let page_flags = PTE_VALID | PTE_PAGE | PTE_AF | PTE_SH_INNER | ap | PTE_ATTR_NORMAL;
        let l0 = &mut *(root_pa as *mut ArmPageTable4K);
        let l1 = get_or_create_table(&mut l0.entries[(va >> 39) & 0x1FF]);
        let l2 = get_or_create_table(&mut l1.entries[(va >> 30) & 0x1FF]);
        let l3 = get_or_create_table(&mut l2.entries[(va >> 21) & 0x1FF]);
        l3.entries[(va >> 12) & 0x1FF] = (pa as u64) | page_flags;
    }

    unsafe fn switch_vspace(root_pa: usize) {
        asm!(
            "msr ttbr0_el1, {ttbr}",
            "isb",
            "tlbi vmalle1",
            "dsb ish",
            "isb",
            "mrs {sctlr}, sctlr_el1",
            "orr {sctlr}, {sctlr}, #1",
            "orr {sctlr}, {sctlr}, #(1 << 2)",
            "orr {sctlr}, {sctlr}, #(1 << 12)",
            "msr sctlr_el1, {sctlr}",
            "isb",
            ttbr = in(reg) root_pa,
            sctlr = out(reg) _,
            options(nostack)
        );
    }
}

unsafe fn map_2m_block_arm(l0_pa: usize, va: usize, pa: usize, block_flags: u64) {
    let l0 = &mut *(l0_pa as *mut ArmPageTable4K);
    let l1 = get_or_create_table(&mut l0.entries[(va >> 39) & 0x1FF]);
    let l2 = get_or_create_table(&mut l1.entries[(va >> 30) & 0x1FF]);
    l2.entries[(va >> 21) & 0x1FF] = (pa as u64) | block_flags;
}

unsafe fn get_or_create_table(entry: &mut u64) -> &'static mut ArmPageTable4K {
    if (*entry & PTE_VALID) == 0 {
        let next = alloc_pt();
        *entry = (next as *const _ as u64) | PTE_VALID | PTE_TABLE;
        next
    } else {
        &mut *((*entry & 0x0000_FFFF_FFFF_F000) as usize as *mut ArmPageTable4K)
    }
}
''',

    # 3. 更新 ARM64 異常與計時器搶佔排程 (kernel/src/arch/aarch64/exception.rs)：接上 GICv2 與共用 TCB 排程器！
    "kernel/src/arch/aarch64/exception.rs": r'''use core::arch::{asm, global_asm};
use core::ptr::{read_volatile, write_volatile};
use core::sync::atomic::Ordering;
use crate::arch::aarch64::mmu::Arm64VSpace;
use crate::arch::aarch64::timer::{init_arm64_generic_timer, reload_arm64_timer};
use crate::hal::ArchVSpace;
use crate::sched::{
    freeze_current_and_switch, respawn_service_tcb, select_next_ready_tid, CURRENT_TID, UNIFIED_TCB_POOL,
};
use crate::{kprintln, TELEMETRY_PAGE, ZAGENT_STATE_NAMES, ZINIT_STATE_NAMES, ZNPUD_STATE_NAMES};

const GICD_BASE: usize = 0x0800_0000;
const GICC_BASE: usize = 0x0801_0000;

extern "C" { static arm64_exception_vectors: u8; }

/// 初始化 GICv2 中斷控制器 (開啟 PPI IRQ 30 Generic Timer) 並安裝 VBAR_EL1
pub unsafe fn init_exceptions_and_gic() {
    let vec_addr = &arm64_exception_vectors as *const u8 as usize;
    asm!("msr vbar_el1, {vbar}", "isb", vbar = in(reg) vec_addr, options(nostack));

    // 啟用 GIC Distributor 與 CPU Interface，解開 IRQ 30 (PPI 14 = EL1 Physical Timer) 遮罩
    write_volatile(GICD_BASE as *mut u32, 1);
    write_volatile((GICD_BASE + 0x100) as *mut u32, 1 << 30); // GICD_ISENABLER0 bit 30
    write_volatile((GICC_BASE + 0x004) as *mut u32, 0xFF);    // GICC_PMR (允許所有優先級)
    write_volatile(GICC_BASE as *mut u32, 1);                 // GICC_CTLR Enable

    init_arm64_generic_timer();
}

global_asm!(r#"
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

    // +0x400: Lower EL using AArch64 Synchronous (svc #0 系統呼叫 & Data Abort 頁表違規)
    .balign 128
    b el0_sync_entry

    // +0x480: Lower EL using AArch64 IRQ (Generic Timer 搶佔排程中斷！)
    .balign 128
    b el0_irq_entry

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
    stp x0,  x1,  [sp, #16 * 0]
    stp x2,  x3,  [sp, #16 * 1]
    stp x4,  x5,  [sp, #16 * 2]
    stp x6,  x7,  [sp, #16 * 3]
    stp x8,  x9,  [sp, #16 * 4]
    stp x10, x11, [sp, #16 * 5]
    stp x12, x13, [sp, #16 * 6]
    stp x14, x15, [sp, #16 * 7]
    stp x16, x17, [sp, #16 * 8]
    stp x18, x19, [sp, #16 * 9]
    stp x20, x21, [sp, #16 * 10]
    stp x22, x23, [sp, #16 * 11]
    stp x24, x25, [sp, #16 * 12]
    stp x26, x27, [sp, #16 * 13]
    stp x28, x29, [sp, #16 * 14]
    mrs x10, elr_el1
    mrs x11, spsr_el1
    stp x30, x10, [sp, #16 * 15]
    mrs x12, sp_el0
    stp x11, x12, [sp, #16 * 16]
.endm

.macro RESTORE_EL0_CONTEXT
    ldp x11, x12, [sp, #16 * 16]
    ldp x30, x10, [sp, #16 * 15]
    msr sp_el0,   x12
    msr spsr_el1, x11
    msr elr_el1,  x10
    ldp x28, x29, [sp, #16 * 14]
    ldp x26, x27, [sp, #16 * 13]
    ldp x24, x25, [sp, #16 * 12]
    ldp x22, x23, [sp, #16 * 11]
    ldp x20, x21, [sp, #16 * 10]
    ldp x18, x19, [sp, #16 * 9]
    ldp x16, x17, [sp, #16 * 8]
    ldp x14, x15, [sp, #16 * 7]
    ldp x12, x13, [sp, #16 * 6]
    ldp x10, x11, [sp, #16 * 5]
    ldp x8,  x9,  [sp, #16 * 4]
    ldp x6,  x7,  [sp, #16 * 3]
    ldp x4,  x5,  [sp, #16 * 2]
    ldp x2,  x3,  [sp, #16 * 1]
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
"#);

#[repr(C)]
#[derive(Clone, Copy)]
pub struct Arm64FullFrame {
    pub regs: [usize; 31],
    pub elr: usize,
    pub spsr: usize,
    pub sp_el0: usize,
}

static mut ARM64_SAVED_FRAMES: [Arm64FullFrame; 4] = [Arm64FullFrame {
    regs: [0; 31], elr: 0, spsr: 0, sp_el0: 0,
}; 4];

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
