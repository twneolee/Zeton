from pathlib import Path
import zipfile

ROOT = Path("jarvis")
ZIP_NAME = Path("zeron-os-jarvis-final.zip")
EXCLUDE_DIRS = {"target", ".git"}

FILES_PART20 = {
    # 1. ARM64 4級頁表與 TTBR0_EL1 MMU 管理 (kernel/src/arch/aarch64/mmu.rs)
    "kernel/src/arch/aarch64/mmu.rs": r'''use core::arch::asm;

pub const PTE_VALID: u64    = 1 << 0;
pub const PTE_TABLE: u64    = 1 << 1; // L0-L2 Table Descriptor
pub const PTE_PAGE: u64     = 1 << 1; // L3 4KB Page Descriptor
pub const PTE_BLOCK: u64    = 0 << 1; // L1/L2 Block Descriptor
pub const PTE_AF: u64       = 1 << 10; // Access Flag (必須設為 1 否則觸發 Access Fault)
pub const PTE_SH_INNER: u64 = 3 << 8;  // Inner Shareable (SMP 多核快取一致性必備)

// AP[2:1] 權限控制位元 (bits [7:6])
pub const PTE_AP_RW_EL1: u64 = 0 << 6; // 僅 EL1 核心可讀寫 (EL0 禁止存取)
pub const PTE_AP_RW_EL0: u64 = 1 << 6; // EL1 與 EL0 皆可讀寫
pub const PTE_AP_RO_EL0: u64 = 3 << 6; // EL1 與 EL0 皆嚴格唯讀 (Read-Only)

// MAIR_EL1 屬性索引 (bits [4:2])
pub const PTE_ATTR_DEVICE: u64 = 0 << 2; // Index 0: Device-nGnRnE (MMIO 專用)
pub const PTE_ATTR_NORMAL: u64 = 1 << 2; // Index 1: Normal Write-Back Cacheable

pub const SHARED_TENSOR_VA: usize = 0x0000_6000_0000;
pub const PRIVATE_STACK_VA: usize = 0x0000_7000_0000;

#[repr(C, align(4096))]
#[derive(Clone, Copy)]
pub struct ArmPageTable4K {
    pub entries: [u64; 512],
}

impl ArmPageTable4K {
    pub const fn empty() -> Self {
        Self { entries: [0; 512] }
    }
}

static mut ARM_PT_POOL: [ArmPageTable4K; 32] = [ArmPageTable4K::empty(); 32];
static mut ARM_PT_IDX: usize = 0;

unsafe fn alloc_pt() -> &'static mut ArmPageTable4K {
    let idx = ARM_PT_IDX;
    assert!(idx < 32, "ARM64 頁表池已耗盡");
    ARM_PT_IDX += 1;
    ARM_PT_POOL[idx] = ArmPageTable4K::empty();
    &mut ARM_PT_POOL[idx]
}

/// 初始化 MAIR_EL1 與 TCR_EL1 系統暫存器，準備啟用 48-bit 4KB 分頁 MMU
pub unsafe fn init_mmu_registers() {
    // MAIR_EL1: Attr0 = 0x00 (Device-nGnRnE), Attr1 = 0xFF (Normal Inner/Outer WB RW Allocate)
    let mair: u64 = 0x0000_0000_0000_FF00;
    // TCR_EL1: T0SZ = 16 (48-bit VA), TG0 = 0 (4KB), SH0 = 3 (Inner Shareable), ORGN0/IRGN0 = 1 (WB), IPS = 2 (40-bit PA)
    let tcr: u64 = (16 << 0) | (1 << 8) | (1 << 10) | (3 << 12) | (0 << 14) | (2 << 32);

    asm!(
        "msr mair_el1, {mair}",
        "msr tcr_el1, {tcr}",
        "isb",
        mair = in(reg) mair,
        tcr = in(reg) tcr,
        options(nostack)
    );
}

/// 建立 ARM64 獨立 TTBR0_EL1 頂層頁表：
/// - 映射 QEMU virt PL011 UART (0x0900_0000, Device 屬性, 僅 EL1 核心可存取)
/// - 映射核心與內嵌服務程式碼區 (0x4000_0000 .. 0x4040_0000, Normal 屬性)
/// - 映射跨空間共享張量頁 (0x6000_0000, 支援 EL0 R/W 或 R/O 權限隔離)
/// - 映射該服務專屬私有堆疊 (0x7000_0000, EL0 R/W)
pub unsafe fn build_arm64_process_ttbr0(
    private_stack_pa: usize,
    shared_tensor_pa: usize,
    shm_writable: bool,
) -> usize {
    let l0 = alloc_pt();
    let l0_pa = l0 as *const _ as usize;

    // 1. 映射 PL011 UART MMIO (0x0900_0000, Device, 僅 EL1 核心可見)
    let dev_flags = PTE_VALID | PTE_PAGE | PTE_AF | PTE_AP_RW_EL1 | PTE_ATTR_DEVICE;
    map_4k_arm(l0_pa, 0x0900_0000, 0x0900_0000, dev_flags);

    // 2. 映射 0x4000_0000 .. 0x4040_0000 (4MB 程式碼與唯讀資料區，使用 2MB Block 映射)
    let code_flags = PTE_VALID | PTE_BLOCK | PTE_AF | PTE_SH_INNER | PTE_AP_RW_EL0 | PTE_ATTR_NORMAL;
    map_2m_block_arm(l0_pa, 0x4000_0000, 0x4000_0000, code_flags);
    map_2m_block_arm(l0_pa, 0x4020_0000, 0x4020_0000, code_flags);

    // 3. 映射該服務專屬 4KB 私有堆疊 (0x7000_0000)
    let stack_flags = PTE_VALID | PTE_PAGE | PTE_AF | PTE_SH_INNER | PTE_AP_RW_EL0 | PTE_ATTR_NORMAL;
    map_4k_arm(l0_pa, PRIVATE_STACK_VA, private_stack_pa, stack_flags);

    // 4. 映射跨 TTBR0 零拷貝共享張量頁 (0x6000_0000，支援 R/W 或 R/O 隔離)
    let ap_flag = if shm_writable { PTE_AP_RW_EL0 } else { PTE_AP_RO_EL0 };
    let shm_flags = PTE_VALID | PTE_PAGE | PTE_AF | PTE_SH_INNER | ap_flag | PTE_ATTR_NORMAL;
    map_4k_arm(l0_pa, SHARED_TENSOR_VA, shared_tensor_pa, shm_flags);

    l0_pa
}

unsafe fn map_2m_block_arm(l0_pa: usize, va: usize, pa: usize, block_flags: u64) {
    let l0 = &mut *(l0_pa as *mut ArmPageTable4K);
    let l1 = get_or_create_table(&mut l0.entries[(va >> 39) & 0x1FF]);
    let l2 = get_or_create_table(&mut l1.entries[(va >> 30) & 0x1FF]);
    l2.entries[(va >> 21) & 0x1FF] = (pa as u64) | block_flags;
}

unsafe fn map_4k_arm(l0_pa: usize, va: usize, pa: usize, page_flags: u64) {
    let l0 = &mut *(l0_pa as *mut ArmPageTable4K);
    let l1 = get_or_create_table(&mut l0.entries[(va >> 39) & 0x1FF]);
    let l2 = get_or_create_table(&mut l1.entries[(va >> 30) & 0x1FF]);
    let l3 = get_or_create_table(&mut l2.entries[(va >> 21) & 0x1FF]);
    l3.entries[(va >> 12) & 0x1FF] = (pa as u64) | page_flags;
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

/// 寫入 TTBR0_EL1 切換頁表並刷新 TLB，若 MMU 尚未開啟則一併開啟 SCTLR_EL1.M
#[inline(always)]
pub unsafe fn switch_ttbr0_and_enable_mmu(ttbr0_pa: usize) {
    asm!(
        "msr ttbr0_el1, {ttbr}",
        "isb",
        "tlbi vmalle1",
        "dsb ish",
        "isb",
        "mrs {sctlr}, sctlr_el1",
        "orr {sctlr}, {sctlr}, #1",       // SCTLR_EL1.M = 1 (Enable MMU)
        "orr {sctlr}, {sctlr}, #(1 << 2)", // SCTLR_EL1.C = 1 (Data Cache)
        "orr {sctlr}, {sctlr}, #(1 << 12)",// SCTLR_EL1.I = 1 (Instruction Cache)
        "msr sctlr_el1, {sctlr}",
        "isb",
        ttbr = in(reg) ttbr0_pa,
        sctlr = out(reg) _,
        options(nostack)
    );
}
''',

    # 2. ARM64 VBAR_EL1 例外向量表、svc #0 系統呼叫分派與 eret 降級 EL0 (kernel/src/arch/aarch64/exception.rs)
    "kernel/src/arch/aarch64/exception.rs": r'''use core::arch::{asm, global_asm};
use crate::kprintln;

extern "C" {
    static arm64_exception_vectors: u8;
}

/// 安裝 2KB 對齊的 VBAR_EL1 例外向量表，接管 EL0 發出的 `svc #0` 系統呼叫與頁表異常
pub unsafe fn init_exceptions() {
    let vec_addr = &arm64_exception_vectors as *const u8 as usize;
    asm!(
        "msr vbar_el1, {vbar}",
        "isb",
        vbar = in(reg) vec_addr,
        options(nostack)
    );
}

// ============================================================================
// ARM64 標準 2048 Bytes (16 個 128-Byte 槽位) VBAR_EL1 例外向量表
// 偏移 +0x400 為「來自 Lower EL (EL0) 的 64-bit 同步例外 (含 svc #0 與 Data Abort)」
// ============================================================================
global_asm!(r#"
.section .text
.align 11
.globl arm64_exception_vectors
arm64_exception_vectors:
    // +0x000: Current EL with SP0
    .balign 128; b unhandled_arm_exc
    .balign 128; b unhandled_arm_exc
    .balign 128; b unhandled_arm_exc
    .balign 128; b unhandled_arm_exc

    // +0x200: Current EL with SPx
    .balign 128; b unhandled_arm_exc
    .balign 128; b unhandled_arm_exc
    .balign 128; b unhandled_arm_exc
    .balign 128; b unhandled_arm_exc

    // +0x400: Lower EL using AArch64 (EL0 -> EL1 系統呼叫 svc #0 入口！)
    .balign 128
    b el0_sync_exception_entry
    .balign 128; b unhandled_arm_exc
    .balign 128; b unhandled_arm_exc
    .balign 128; b unhandled_arm_exc

    // +0x600: Lower EL using AArch32
    .balign 128; b unhandled_arm_exc
    .balign 128; b unhandled_arm_exc
    .balign 128; b unhandled_arm_exc
    .balign 128; b unhandled_arm_exc

unhandled_arm_exc:
    wfe
    b unhandled_arm_exc

el0_sync_exception_entry:
    // 保存全部通用暫存器 X0-X30 與 ELR_EL1 / SPSR_EL1 至 EL1 核心堆疊
    sub sp, sp, #272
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
    str x11,      [sp, #16 * 16]

    // 傳入 X0 = Stack Frame 指標，呼叫 Rust 同步例外/系統呼叫分派器
    mov x0, sp
    bl rust_arm64_sync_handler

    // 還原暫存器現場並執行 eret 返回 EL0！
    ldr x11,      [sp, #16 * 16]
    ldp x30, x10, [sp, #16 * 15]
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
    add sp, sp, #272
    eret
"#);

#[repr(C)]
pub struct Arm64TrapFrame {
    pub regs: [usize; 31],
    pub elr: usize,
    pub spsr: usize,
}

#[no_mangle]
extern "C" fn rust_arm64_sync_handler(frame: *mut Arm64TrapFrame) {
    let esr: u64;
    let far: u64;
    unsafe {
        asm!("mrs {}, esr_el1", out(reg) esr, options(nomem, nostack));
        asm!("mrs {}, far_el1", out(reg) far, options(nomem, nostack));
    }

    // ESR_EL1 bits [31:26] 為 Exception Class (EC); 0x15 代表來自 AArch64 EL0 的 `svc` 指令！
    let ec = (esr >> 26) & 0x3F;
    if ec == 0x15 {
        let tf = unsafe { &mut *frame };
        let sys_id = tf.regs[8]; // ARM64 標準 ABI: X8 = Syscall ID, X0..X2 = 參數
        let a0 = tf.regs[0];
        let a1 = tf.regs[1];
        let a2 = tf.regs[2];

        match sys_id {
            0 => {
                kprintln!(
                    "[ARM64 EL1 | svc #0] 收到 EL0 系統呼叫！ServiceID={}, Seq=#{}, Payload={:#x}",
                    a0, a1, a2
                );
                tf.regs[0] = 0;
            }
            _ => {
                tf.regs[0] = usize::MAX;
            }
        }
    } else {
