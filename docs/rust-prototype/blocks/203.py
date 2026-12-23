from pathlib import Path
import zipfile

ROOT = Path("jarvis")
ZIP_NAME = Path("zeron-os-jarvis-final.zip")
EXCLUDE_DIRS = {"target", ".git"}

FILES_PART21 = {
    # 1. RISC-V 64 Sv39 3級頁表與 satp MMU 管理 (kernel/src/arch/riscv64/mmu.rs)
    "kernel/src/arch/riscv64/mmu.rs": r'''use core::arch::asm;

pub const PTE_V: u64 = 1 << 0; // Valid
pub const PTE_R: u64 = 1 << 1; // Readable
pub const PTE_W: u64 = 1 << 2; // Writable
pub const PTE_X: u64 = 1 << 3; // Executable
pub const PTE_U: u64 = 1 << 4; // User Mode Accessible
pub const PTE_A: u64 = 1 << 6; // Accessed
pub const PTE_D: u64 = 1 << 7; // Dirty

pub const SHARED_TENSOR_VA: usize = 0x0000_6000_0000;
pub const PRIVATE_STACK_VA: usize = 0x0000_7000_0000;

#[repr(C, align(4096))]
#[derive(Clone, Copy)]
pub struct RvPageTable4K {
    pub entries: [u64; 512],
}

impl RvPageTable4K {
    pub const fn empty() -> Self {
        Self { entries: [0; 512] }
    }
}

static mut RV_PT_POOL: [RvPageTable4K; 32] = [RvPageTable4K::empty(); 32];
static mut RV_PT_IDX: usize = 0;

unsafe fn alloc_rv_pt() -> &'static mut RvPageTable4K {
    let idx = RV_PT_IDX;
    assert!(idx < 32, "RISC-V 頁表池已耗盡");
    RV_PT_IDX += 1;
    RV_PT_POOL[idx] = RvPageTable4K::empty();
    &mut RV_PT_POOL[idx]
}

/// 建立 RISC-V Sv39 獨立頂層頁表 (L2)：
/// - 映射 QEMU virt NS16550 UART0 (0x1000_0000, 僅 S-Mode 核心可存取)
/// - 映射核心與內嵌服務程式碼區 (0x8000_0000 .. 0x8040_0000, 2MB Megapage)
/// - 映射跨空間共享張量頁 (0x6000_0000, 支援 U-Mode R/W 或 R/O 權限隔離)
/// - 映射該服務專屬私有堆疊 (0x7000_0000, U-Mode R/W)
pub unsafe fn build_riscv64_sv39_root(
    private_stack_pa: usize,
    shared_tensor_pa: usize,
    shm_writable: bool,
) -> usize {
    let l2 = alloc_rv_pt();
    let l2_pa = l2 as *const _ as usize;

    // 1. 映射 UART0 MMIO (0x1000_0000, 僅 S-Mode 可存取，不設 PTE_U)
    map_4k_sv39(l2_pa, 0x1000_0000, 0x1000_0000, PTE_V | PTE_R | PTE_W | PTE_A | PTE_D);

    // 2. 映射 0x8000_0000 .. 0x8040_0000 (OpenSBI + 微核心與服務程式碼區，2MB Megapage)
    let code_flags = PTE_V | PTE_R | PTE_W | PTE_X | PTE_U | PTE_A | PTE_D;
    map_2m_megapage_sv39(l2_pa, 0x8000_0000, 0x8000_0000, code_flags);
    map_2m_megapage_sv39(l2_pa, 0x8020_0000, 0x8020_0000, code_flags);

    // 3. 映射該服務專屬 4KB 私有堆疊 (0x7000_0000)
    let stack_flags = PTE_V | PTE_R | PTE_W | PTE_U | PTE_A | PTE_D;
    map_4k_sv39(l2_pa, PRIVATE_STACK_VA, private_stack_pa, stack_flags);

    // 4. 映射跨 satp 零拷貝共享張量頁 (0x6000_0000，支援 R/W 或 R/O 隔離)
    let mut shm_flags = PTE_V | PTE_R | PTE_U | PTE_A | PTE_D;
    if shm_writable {
        shm_flags |= PTE_W;
    }
    map_4k_sv39(l2_pa, SHARED_TENSOR_VA, shared_tensor_pa, shm_flags);

    l2_pa
}

unsafe fn map_2m_megapage_sv39(l2_pa: usize, va: usize, pa: usize, leaf_flags: u64) {
    let l2 = &mut *(l2_pa as *mut RvPageTable4K);
    let l1 = get_or_create_rv_next(&mut l2.entries[(va >> 30) & 0x1FF]);
    // Sv39 中 L1 條目若設 R/W/X 任一位元，即為 2MB Megapage 葉節點
    l1.entries[(va >> 21) & 0x1FF] = ((pa as u64 >> 12) << 10) | leaf_flags;
}

unsafe fn map_4k_sv39(l2_pa: usize, va: usize, pa: usize, leaf_flags: u64) {
    let l2 = &mut *(l2_pa as *mut RvPageTable4K);
    let l1 = get_or_create_rv_next(&mut l2.entries[(va >> 30) & 0x1FF]);
    let l0 = get_or_create_rv_next(&mut l1.entries[(va >> 21) & 0x1FF]);
    l0.entries[(va >> 12) & 0x1FF] = ((pa as u64 >> 12) << 10) | leaf_flags;
}

unsafe fn get_or_create_rv_next(entry: &mut u64) -> &'static mut RvPageTable4K {
    if (*entry & PTE_V) == 0 {
        let next = alloc_rv_pt();
        let ppn = (next as *const _ as u64) >> 12;
        // 中間目錄指標僅設 PTE_V (R=0, W=0, X=0)
        *entry = (ppn << 10) | PTE_V;
        next
    } else {
        let ppn = (*entry >> 10) & 0x0FFF_FFFF_FFFF;
        &mut *((ppn << 12) as usize as *mut RvPageTable4K)
    }
}

/// 寫入 satp 暫存器啟用 Sv39 分頁 (Mode = 8) 並執行 sfence.vma 刷新 TLB
#[inline(always)]
pub unsafe fn switch_satp_sv39(root_l2_pa: usize) {
    let satp_val: usize = (8usize << 60) | (root_l2_pa >> 12);
    asm!(
        "csrw satp, {satp}",
        "sfence.vma zero, zero",
        satp = in(reg) satp_val,
        options(nostack)
    );
}
''',

    # 2. RISC-V 64 stvec 陷阱向量表、ecall 系統呼叫分派與 sret 降級 U-Mode (kernel/src/arch/riscv64/trap.rs)
    "kernel/src/arch/riscv64/trap.rs": r'''use core::arch::{asm, global_asm};
use crate::kprintln;

extern "C" {
    fn riscv64_trap_entry();
}

#[no_mangle]
static mut RV64_KERNEL_TRAP_SP: usize = 0;

/// 設定 stvec 陷阱入口與 sscratch 核心堆疊指標，開啟 sstatus.SUM 允許 S-Mode 安全讀取 U-Mode 記憶體
pub unsafe fn init_traps(kernel_trap_stack_top: usize) {
    RV64_KERNEL_TRAP_SP = kernel_trap_stack_top;
    let entry_addr = riscv64_trap_entry as usize;
    asm!(
        "csrw stvec, {vec}",
        "csrw sscratch, {ksp}",
        "li {sum}, (1 << 18)", // sstatus.SUM = 1 (Supervisor User Memory access)
        "csrs sstatus, {sum}",
        vec = in(reg) entry_addr,
        ksp = in(reg) kernel_trap_stack_top,
        sum = out(reg) _,
        options(nostack)
    );
}

// ============================================================================
// RISC-V 64 陷阱組語入口：使用 csrrw sp, sscratch, sp 無鎖切換至 S-Mode 核心堆疊！
// ============================================================================
global_asm!(r#"
.section .text
.align 4
.globl riscv64_trap_entry
riscv64_trap_entry:
    # 1. 交換 U-Mode SP 與 sscratch 中的 S-Mode Kernel SP
    csrrw sp, sscratch, sp

    # 2. 保存全部 31 個通用暫存器 (x1..x31)、原 U-Mode SP 與 sepc 至核心堆疊 (264 Bytes)
    addi sp, sp, -264
    sd x1,  0*8(sp)
    sd x3,  2*8(sp)
    sd x4,  3*8(sp)
    sd x5,  4*8(sp)
    sd x6,  5*8(sp)
    sd x7,  6*8(sp)
    sd x8,  7*8(sp)
    sd x9,  8*8(sp)
    sd x10, 9*8(sp)
    sd x11, 10*8(sp)
    sd x12, 11*8(sp)
    sd x13, 12*8(sp)
    sd x14, 13*8(sp)
    sd x15, 14*8(sp)
    sd x16, 15*8(sp)
    sd x17, 16*8(sp)
    sd x18, 17*8(sp)
    sd x19, 18*8(sp)
    sd x20, 19*8(sp)
    sd x21, 20*8(sp)
    sd x22, 21*8(sp)
    sd x23, 22*8(sp)
    sd x24, 23*8(sp)
    sd x25, 24*8(sp)
    sd x26, 25*8(sp)
    sd x27, 26*8(sp)
    sd x28, 27*8(sp)
    sd x29, 28*8(sp)
    sd x30, 29*8(sp)
    sd x31, 30*8(sp)

    csrr t0, sscratch
    sd t0, 1*8(sp)       # 保存原 U-Mode SP (x2)
    csrr t1, sepc
    sd t1, 31*8(sp)      # 保存觸發陷阱的 PC (sepc)

    # 3. 傳入 a0 = TrapFrame 指標呼叫 Rust 陷阱/ecall 分派器
    mv a0, sp
    call rust_riscv64_trap_handler

    # 4. 還原 sepc、暫存器與 U-Mode SP，執行 sret 返回 U-Mode！
    ld t1, 31*8(sp)
    csrw sepc, t1
    ld t0, 1*8(sp)       # 取出 U-Mode SP

    ld x1,  0*8(sp)
    ld x3,  2*8(sp)
    ld x4,  3*8(sp)
    ld x5,  4*8(sp)
    ld x6,  5*8(sp)
    ld x7,  6*8(sp)
    ld x8,  7*8(sp)
    ld x9,  8*8(sp)
    ld x10, 9*8(sp)
    ld x11, 10*8(sp)
    ld x12, 11*8(sp)
    ld x13, 12*8(sp)
    ld x14, 13*8(sp)
    ld x15, 14*8(sp)
    ld x16, 15*8(sp)
    ld x17, 16*8(sp)
    ld x18, 17*8(sp)
    ld x19, 18*8(sp)
    ld x20, 19*8(sp)
    ld x21, 20*8(sp)
    ld x22, 21*8(sp)
    ld x23, 22*8(sp)
    ld x24, 23*8(sp)
    ld x25, 24*8(sp)
    ld x26, 25*8(sp)
    ld x27, 26*8(sp)
    ld x28, 27*8(sp)
    ld x29, 28*8(sp)
    ld x30, 29*8(sp)
    ld x31, 30*8(sp)

    addi sp, sp, 264
    csrw sscratch, sp    # 將乾淨的 S-Mode Kernel SP 存回 sscratch 備用
    mv sp, t0            # 恢復 U-Mode SP
    sret
"#);

#[repr(C)]
pub struct Rv64TrapFrame {
    pub regs: [usize; 31], // index 9 = a0 (x10), 10 = a1 (x11), 11 = a2 (x12), 16 = a7 (x17)
    pub sepc: usize,
}

#[no_mangle]
extern "C" fn rust_riscv64_trap_handler(frame: *mut Rv64TrapFrame) {
    let scause: usize;
    let stval: usize;
    unsafe {
        asm!("csrr {}, scause", out(reg) scause, options(nomem, nostack));
        asm!("csrr {}, stval", out(reg) stval, options(nomem, nostack));
    }

    // scause == 8 代表來自 U-Mode 的 `ecall` 系統呼叫！
    if scause == 8 {
        let tf = unsafe { &mut *frame };
        tf.sepc += 4; // 跳過 4-byte `ecall` 指令，否則返回 U-Mode 會重複觸發！

        let sys_id = tf.regs[16]; // a7 (x17) = Syscall ID
        let a0 = tf.regs[9];      // a0 (x10)
        let a1 = tf.regs[10];     // a1 (x11)
        let a2 = tf.regs[11];     // a2 (x12)

        match sys_id {
            0 => {
                kprintln!(
                    "[RISC-V S-Mode | ecall] 收到 U-Mode 系統呼叫！ServiceID={}, Seq=#{}, Payload={:#x}",
                    a0, a1, a2
                );
                tf.regs[9] = 0; // 回傳值寫入 a0
            }
            _ => {
                tf.regs[9] = usize::MAX;
            }
        }
    } else {
        panic!("RISC-V 64 U-Mode Trap! scause={:#x}, stval={:#x}, sepc={:#x}", scause, stval, unsafe { (*frame).sepc });
    }
}

/// 執行 RISC-V 64 特權降級 (S-Mode -> U-Mode)，設定 sepc、清除 sstatus.SPP 後呼叫 `sret`！
pub unsafe fn enter_umode_process(entry_addr: usize, user_stack_top: usize, boot_arg: usize) -> ! {
    asm!(
        "csrw sepc, {entry}",
        "li {spp}, (1 << 8)",      // sstatus.SPP bit 8
        "csrc sstatus, {spp}",     // 清除 SPP = 0 (目標特權級為 U-Mode)
        "li {spie}, (1 << 5)",     // sstatus.SPIE = 1 (返回後開啟中斷)
        "csrs sstatus, {spie}",
        "mv a0, {arg}",            // 第一參數 a0
        "mv sp, {stack}",          // 切換至 U-Mode 虛擬堆疊頂端
        "sret",
        entry = in(reg) entry_addr,
        stack = in(reg) user_stack_top,
        arg = in(reg) boot_arg,
        spp = out(reg) _,
        spie = out(reg) _,
        options(noreturn)
    );
}
''',

    # 3. 更新 RISC-V 64 模組匯出 mmu 與 trap
    "kernel/src/arch/riscv64/mod.rs": "pub mod mmu;\npub mod trap;\npub mod uart;\n",

    # 4. 更新 libs/zeron-syscall/src/lib.rs：補齊 RISC-V 64 原生 `ecall` 系統呼叫內聯組語
    "libs/zeron-syscall/src/lib.rs": r'''#![no_std]
use core::arch::asm;

#[inline(always)]
pub unsafe fn sys_call3(id: usize, a0: usize, a1: usize, a2: usize) -> usize {
    #[cfg(target_arch = "x86_64")]
    {
        let ret: usize;
        asm!(
            "syscall",
            inlateout("rax") id => ret,
            in("rdi") a0,
            in("rsi") a1,
            in("rdx") a2,
            out("rcx") _,
            out("r11") _,
            options(nostack)
        );
        return ret;
    }

    #[cfg(target_arch = "aarch64")]
    {
