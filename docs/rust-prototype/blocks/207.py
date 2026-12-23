from pathlib import Path
import zipfile

ROOT = Path("jarvis")
ZIP_NAME = Path("zeron-os-jarvis-final.zip")
EXCLUDE_DIRS = {"target", ".git"}

FILES_PART22 = {
    # 1. 硬體抽象層 Trait 定義 (kernel/src/hal/mod.rs)
    "kernel/src/hal/mod.rs": r'''#![no_std]

/// 跨架構虛擬記憶體抽象介面（x86_64 CR3 / ARM64 TTBR0_EL1 / RISC-V satp）
pub trait ArchVSpace {
    unsafe fn create_process_vspace(
        stack_pa: usize,
        shm_pa: usize,
        telem_pa: usize,
        shm_writable: bool,
    ) -> usize;

    unsafe fn map_user_page(root_pa: usize, va: usize, pa: usize, writable: bool);
    unsafe fn switch_vspace(root_pa: usize);
}

/// 跨架構硬體計時器與特權降級抽象介面
pub trait ArchTimerAndContext {
    unsafe fn init_periodic_timer();
    unsafe fn ack_timer_irq();
    unsafe fn enter_user_space(entry: usize, stack_top: usize, arg0: usize) -> !;
}
''',

    # 2. 跨平台統一 TCB 搶佔式排程器與故障自癒狀態機 (kernel/src/sched/mod.rs)
    "kernel/src/sched/mod.rs": r'''#![no_std]

pub const MAX_THREADS: usize = 4;

#[derive(Clone, Copy, PartialEq, Eq)]
pub enum ThreadState {
    Ready,
    Faulted,
}

/// 跨架構通用執行緒控制塊 (Unified TCB)
#[repr(C)]
#[derive(Clone, Copy)]
pub struct UnifiedTcb {
    pub pc: usize,          // x86_64: RIP | ARM64: ELR_EL1 | RISC-V: sepc
    pub sp: usize,          // x86_64: RSP | ARM64: SP_EL0  | RISC-V: sp
    pub arg0: usize,        // x86_64: RDI | ARM64: X0      | RISC-V: a0
    pub status_reg: usize,  // x86_64: RFLAGS | ARM64: SPSR_EL1 | RISC-V: sstatus
    pub vspace_root: usize, // CR3 / TTBR0_EL1 / satp 實體基底
    pub init_entry: usize,
    pub init_stack: usize,
    pub restart_count: usize,
    pub pinned_cpu: usize,
    pub state: ThreadState,
}

impl UnifiedTcb {
    pub const fn empty() -> Self {
        Self {
            pc: 0, sp: 0, arg0: 0, status_reg: 0, vspace_root: 0,
            init_entry: 0, init_stack: 0, restart_count: 0, pinned_cpu: 0,
            state: ThreadState::Ready,
        }
    }

    pub fn new_user(entry: usize, stack_top: usize, arg0: usize, root_pa: usize, cpu: usize) -> Self {
        #[cfg(target_arch = "x86_64")]
        let default_status = 0x202; // IF = 1
        #[cfg(target_arch = "aarch64")]
        let default_status = 0x0;   // EL0t, IRQ Unmasked
        #[cfg(target_arch = "riscv64")]
        let default_status = 1 << 5; // SPIE = 1, SPP = 0 (U-Mode)

        Self {
            pc: entry,
            sp: stack_top,
            arg0,
            status_reg: default_status,
            vspace_root: root_pa,
            init_entry: entry,
            init_stack: stack_top,
            restart_count: 0,
            pinned_cpu: cpu,
            state: ThreadState::Ready,
        }
    }
}

#[no_mangle]
pub static mut UNIFIED_TCB_POOL: [UnifiedTcb; MAX_THREADS] = [UnifiedTcb::empty(); MAX_THREADS];

#[no_mangle]
pub static mut CURRENT_TID: usize = 0;

pub unsafe fn init_unified_scheduler(
    entries: [usize; MAX_THREADS],
    stacks: [usize; MAX_THREADS],
    args: [usize; MAX_THREADS],
    roots: [usize; MAX_THREADS],
    cpus: [usize; MAX_THREADS],
) {
    for i in 0..MAX_THREADS {
        UNIFIED_TCB_POOL[i] = UnifiedTcb::new_user(entries[i], stacks[i], args[i], roots[i], cpus[i]);
    }
    CURRENT_TID = 0;
}

/// 跨平台 Round-Robin 排程核心：選出下一個就緒且綁定在當前核心的服務
pub unsafe fn select_next_ready_tid(cpu_id: usize) -> usize {
    let cur = CURRENT_TID;
    for step in 1..=MAX_THREADS {
        let cand = (cur + step) % MAX_THREADS;
        if UNIFIED_TCB_POOL[cand].pinned_cpu == cpu_id && UNIFIED_TCB_POOL[cand].state == ThreadState::Ready {
            CURRENT_TID = cand;
            return cand;
        }
    }
    0
}

/// 跨平台故障凍結機制：當任何架構的 MMU 攔截到越界存取時呼叫，凍結違規服務並切至健康服務
pub unsafe fn freeze_current_and_switch(cpu_id: usize) -> (usize, UnifiedTcb) {
    let fault_tid = CURRENT_TID;
    UNIFIED_TCB_POOL[fault_tid].state = ThreadState::Faulted;
    let next_tid = select_next_ready_tid(cpu_id);
    (fault_tid, UNIFIED_TCB_POOL[next_tid])
}

/// 跨平台監督者重啟機制：由 z-init 透過系統呼叫觸發，重置指定 TID 的現場並恢復排程
pub unsafe fn respawn_service_tcb(target_tid: usize, new_arg0: usize) {
    if target_tid < MAX_THREADS {
        let old = UNIFIED_TCB_POOL[target_tid];
        let mut fresh = UnifiedTcb::new_user(
            old.init_entry,
            old.init_stack,
            new_arg0,
            old.vspace_root,
            old.pinned_cpu,
        );
        fresh.restart_count = old.restart_count + 1;
        UNIFIED_TCB_POOL[target_tid] = fresh;
    }
}
''',

    # 3. 跨平台統一 InitRD ZIMG 與 ELF64 載入器 (kernel/src/loader/mod.rs)
    "kernel/src/loader/mod.rs": r'''#![no_std]

use core::ptr::{copy_nonoverlapping, write_bytes};
use crate::hal::ArchVSpace;

const ZIMG_MAGIC: u32 = 0x5A49_4D47;
const ELF64_MAGIC: [u8; 4] = [0x7F, b'E', b'L', b'F'];

#[repr(C)] #[derive(Clone, Copy)]
struct ZimgHeader { magic: u32, version: u32, file_count: u32, total_size: u32 }

#[repr(C)] #[derive(Clone, Copy)]
struct ZimgEntry { name: [u8; 32], data_offset: u64, data_size: u64, flags: u64, _res: u64 }

#[repr(C)] #[derive(Clone, Copy)]
struct Elf64Header {
    e_ident: [u8; 16], e_type: u16, e_machine: u16, e_version: u32, e_entry: usize,
    e_phoff: usize, e_shoff: usize, e_flags: u32, e_ehsize: u16, e_phentsize: u16,
    e_phnum: u16, e_shentsize: u16, e_shnum: u16, e_shstrndx: u16,
}

#[repr(C)] #[derive(Clone, Copy)]
struct Elf64Phdr {
    p_type: u32, p_flags: u32, p_offset: usize, p_vaddr: usize,
    p_paddr: usize, p_filesz: usize, p_memsz: usize, p_align: usize,
}

pub struct CrossArchPhysAlloc {
    next_pa: usize,
}

impl CrossArchPhysAlloc {
    pub const fn new(start_pa: usize) -> Self {
        Self { next_pa: (start_pa + 4095) & !4095 }
    }
    pub fn alloc_zeroed_4k(&mut self) -> usize {
        let pa = self.next_pa;
        self.next_pa += 4096;
        unsafe { write_bytes(pa as *mut u8, 0, 4096); }
        pa
    }
}

/// 跨架構通用 ELF64 載入器：只要該架構實作了 `ArchVSpace`，即可直接載入獨立 ELF 執行檔！
pub unsafe fn load_elf_into_vspace<V: ArchVSpace>(
    initrd_pa: usize,
    service_name: &str,
    target_root_pa: usize,
    alloc: &mut CrossArchPhysAlloc,
) -> Result<usize, &'static str> {
    let base = initrd_pa as *const u8;
    let hdr = &*(base as *const ZimgHeader);
    if hdr.magic != ZIMG_MAGIC { return Err("無效的 ZIMG Magic"); }

    let entries = core::slice::from_raw_parts(base.add(16) as *const ZimgEntry, hdr.file_count as usize);
    let mut elf_bytes: Option<&[u8]> = None;
    for e in entries {
        let len = e.name.iter().position(|&b| b == 0).unwrap_or(32);
        if &e.name[..len] == service_name.as_bytes() {
            elf_bytes = Some(core::slice::from_raw_parts(base.add(e.data_offset as usize), e.data_size as usize));
            break;
        }
    }

    let elf = elf_bytes.ok_or("InitRD 中找不到服務 ELF")?;
    let ehdr = &*(elf.as_ptr() as *const Elf64Header);
    if ehdr.e_ident[0..4] != ELF64_MAGIC { return Err("無效的 ELF64 檔頭"); }

    let phdrs = core::slice::from_raw_parts(elf.as_ptr().add(ehdr.e_phoff) as *const Elf64Phdr, ehdr.e_phnum as usize);
    for ph in phdrs {
        if ph.p_type != 1 || ph.p_memsz == 0 { continue; }
        let mut va = ph.p_vaddr & !0xFFF;
        let end_va = (ph.p_vaddr + ph.p_memsz + 0xFFF) & !0xFFF;
        while va < end_va {
            let pa = alloc.alloc_zeroed_4k();
            V::map_user_page(target_root_pa, va, pa, true);

            let copy_start = va.max(ph.p_vaddr);
            let copy_end   = (va + 4096).min(ph.p_vaddr + ph.p_filesz);
            if copy_end > copy_start {
                copy_nonoverlapping(
                    elf.as_ptr().add(ph.p_offset + (copy_start - ph.p_vaddr)),
                    (pa + (copy_start - va)) as *mut u8,
                    copy_end - copy_start,
                );
            }
            va += 4096;
        }
    }
    Ok(ehdr.e_entry)
}
''',

    # 4. 更新 ARM64 與 RISC-V 64 的計時器搶佔驅動：接上共用排程器 `select_next_ready_tid`！
    "kernel/src/arch/aarch64/timer.rs": r'''use core::arch::asm;

/// ARM64 Generic Timer (EL1 Physical Timer, PPI IRQ 30) 週期性搶佔初始化
pub unsafe fn init_arm64_generic_timer() {
    let freq: u64;
    asm!("mrs {}, cntfrq_el0", out(reg) freq, options(nomem, nostack));
    // 設定每 10ms 觸發一次搶佔排程中斷 (freq / 100)
    let ticks = freq / 100;
    asm!(
        "msr cntp_tval_el0, {ticks}",
        "mov {ctl}, #1",             // ENABLE = 1, IMASK = 0
        "msr cntp_ctl_el0, {ctl}",
        "isb",
        ticks = in(reg) ticks,
        ctl = out(reg) _,
        options(nostack)
    );
}

#[inline(always)]
pub unsafe fn reload_arm64_timer() {
    let freq: u64;
    asm!("mrs {}, cntfrq_el0", out(reg) freq, options(nomem, nostack));
    asm!("msr cntp_tval_el0, {}", in(reg) freq / 100, options(nostack));
}
''',

    "kernel/src/arch/riscv64/timer.rs": r'''use core::arch::asm;

/// RISC-V 64 OpenSBI Timer 擴充 (EID = 0x54494D45 "TIME", FID = 0) 設定下一次搶佔中斷
pub unsafe fn set_sbi_next_timer(delta_ticks: u64) {
    let cur_time: u64;
    asm!("csrr {}, time", out(reg) cur_time, options(nomem, nostack));
    let next_deadline = cur_time + delta_ticks;

    // 呼叫 OpenSBI set_timer(next_deadline) 並開啟 sie.STIE (bit 5)
    asm!(
        "ecall",
        in("a7") 0x5449_4D45usize,
        in("a6") 0usize,
        in("a0") next_deadline,
        lateout("a0") _,
        lateout("a1") _,
        options(nostack)
    );
    asm!("li t0, (1 << 5); csrs sie, t0", out("t0") _, options(nostack));
}
''',

    "kernel/src/arch/aarch64/mod.rs": "pub mod exception;\npub mod mmu;\npub mod timer;\npub mod uart;\n",
    "kernel/src/arch/riscv64/mod.rs": "pub mod mmu;\npub mod timer;\npub mod trap;\npub mod uart;\n",
}

def main():
    for rel, content in FILES_PART22.items():
        p = ROOT / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(content, encoding="utf-8")

    with zipfile.ZipFile(ZIP_NAME, "w", compression=zipfile.ZIP_DEFLATED) as zf:
        for p in ROOT.rglob("*"):
            if any(part in EXCLUDE_DIRS for part in p.parts):
                continue
            if p.is_file():
