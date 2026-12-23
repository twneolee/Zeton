from pathlib import Path
import zipfile

ROOT = Path("jarvis")
ZIP_NAME = Path("zeron-os-jarvis-final.zip")
EXCLUDE_DIRS = {"target", ".git"}

FILES_PART26 = {
    # 1. 新增跨平台實體頁框配置與回收器 (kernel/src/mm/pmm.rs)
    "kernel/src/mm/mod.rs": "pub mod pmm;\n",

    "kernel/src/mm/pmm.rs": r'''#![no_std]

use core::ptr::write_bytes;
use core::sync::atomic::{AtomicBool, AtomicU64, AtomicUsize, Ordering};

pub const PAGE_SIZE: usize = 4096;
/// 管理 16,384 個 4KB 實體頁框 = 64 MB 動態實體記憶體池 (256 個 u64 點陣圖)
pub const TOTAL_FRAMES: usize = 16384;
const BITMAP_WORDS: usize = TOTAL_FRAMES / 64;

static PMM_LOCK: AtomicBool = AtomicBool::new(false);
static PMM_BASE_PA: AtomicUsize = AtomicUsize::new(0);
static FREE_FRAMES: AtomicUsize = AtomicUsize::new(0);
static FRAME_BITMAP: [AtomicU64; BITMAP_WORDS] = {
    const ZERO: AtomicU64 = AtomicU64::new(0);
    [ZERO; BITMAP_WORDS]
};

#[inline]
fn lock_pmm() {
    while PMM_LOCK.compare_exchange_weak(false, true, Ordering::Acquire, Ordering::Relaxed).is_err() {
        core::hint::spin_loop();
    }
}

#[inline]
fn unlock_pmm() {
    PMM_LOCK.store(false, Ordering::Release);
}

/// 初始化實體頁框分配器，設定動態記憶體池實體起始位址（4KB 對齊）
pub unsafe fn init_pmm(base_pa: usize) {
    lock_pmm();
    let aligned_base = (base_pa + PAGE_SIZE - 1) & !(PAGE_SIZE - 1);
    PMM_BASE_PA.store(aligned_base, Ordering::Release);
    for w in &FRAME_BITMAP {
        w.store(0, Ordering::Relaxed);
    }
    FREE_FRAMES.store(TOTAL_FRAMES, Ordering::Release);
    unlock_pmm();
}

/// 配置一個 4KB 實體頁框並強制清零（防止跨服務記憶體殘留資料洩漏）
pub unsafe fn alloc_frame_zeroed() -> Option<usize> {
    lock_pmm();
    let base = PMM_BASE_PA.load(Ordering::Acquire);
    let mut allocated_pa = None;

    for word_idx in 0..BITMAP_WORDS {
        let word = FRAME_BITMAP[word_idx].load(Ordering::Relaxed);
        if word != u64::MAX {
            let bit = (!word).trailing_zeros() as usize;
            FRAME_BITMAP[word_idx].store(word | (1u64 << bit), Ordering::Relaxed);
            FREE_FRAMES.fetch_sub(1, Ordering::Relaxed);
            let frame_idx = word_idx * 64 + bit;
            allocated_pa = Some(base + frame_idx * PAGE_SIZE);
            break;
        }
    }
    unlock_pmm();

    if let Some(pa) = allocated_pa {
        write_bytes(pa as *mut u8, 0, PAGE_SIZE);
    }
    allocated_pa
}

/// 回收釋放指定實體位址的 4KB 頁框，重新標記為可用狀態
pub unsafe fn free_frame(pa: usize) -> bool {
    let base = PMM_BASE_PA.load(Ordering::Acquire);
    if pa < base || (pa & (PAGE_SIZE - 1)) != 0 {
        return false;
    }
    let frame_idx = (pa - base) / PAGE_SIZE;
    if frame_idx >= TOTAL_FRAMES {
        return false;
    }

    lock_pmm();
    let word_idx = frame_idx / 64;
    let bit = frame_idx % 64;
    let word = FRAME_BITMAP[word_idx].load(Ordering::Relaxed);
    let ok = if (word & (1u64 << bit)) != 0 {
        FRAME_BITMAP[word_idx].store(word & !(1u64 << bit), Ordering::Relaxed);
        FREE_FRAMES.fetch_add(1, Ordering::Relaxed);
        true
    } else {
        false // 防止重複釋放 (Double-Free)
    };
    unlock_pmm();
    ok
}

pub fn free_frame_count() -> usize {
    FREE_FRAMES.load(Ordering::Acquire)
}
''',

    # 2. 更新 kernel/src/hal/mod.rs：在 ArchVSpace 新增 unmap_user_page (回傳被解除映射的實體頁框位址並刷新 TLB)
    "kernel/src/hal/mod.rs": r'''#![no_std]

pub trait ArchVSpace {
    unsafe fn create_process_vspace(
        stack_pa: usize,
        shm_pa: usize,
        telem_pa: usize,
        shm_writable: bool,
    ) -> usize;

    unsafe fn map_user_page(root_pa: usize, va: usize, pa: usize, writable: bool);
    unsafe fn unmap_user_page(root_pa: usize, va: usize) -> Option<usize>;
    unsafe fn switch_vspace(root_pa: usize);
}

pub trait ArchConsole {
    fn putchar(ch: u8);
    fn try_getchar() -> Option<u8>;
}

pub struct CurrentArch;
''',

    # 3. 更新三大架構分頁實作，補齊 unmap_user_page 並刷新單頁 TLB (invlpg / tlbi vaae1 / sfence.vma)
    "kernel/src/arch/x86_64/vspace.rs": r'''use core::arch::asm;
use crate::hal::{ArchVSpace, CurrentArch};

pub const PTE_P: u64  = 1 << 0;
pub const PTE_W: u64  = 1 << 1;
pub const PTE_U: u64  = 1 << 2;
pub const PTE_PS: u64 = 1 << 7;

pub const SHARED_TENSOR_POOL_VA: usize = 0x0000_6000_0000;
pub const TELEMETRY_PAGE_VA: usize     = 0x0000_6000_1000;
pub const PRIVATE_STACK_VA: usize      = 0x0000_7000_0000;

#[repr(C, align(4096))]
#[derive(Clone, Copy)]
pub struct PageTable4K { pub entries: [u64; 512] }
impl PageTable4K { pub const fn empty() -> Self { Self { entries: [0; 512] } } }

static mut PT_POOL: [PageTable4K; 128] = [PageTable4K::empty(); 128];
static mut PT_NEXT_IDX: usize = 0;

unsafe fn alloc_zeroed_pt() -> &'static mut PageTable4K {
    let idx = PT_NEXT_IDX;
    assert!(idx < 128);
    PT_NEXT_IDX += 1;
    PT_POOL[idx] = PageTable4K::empty();
    &mut PT_POOL[idx]
}

impl ArchVSpace for CurrentArch {
    unsafe fn create_process_vspace(stack_pa: usize, shm_pa: usize, telem_pa: usize, shm_writable: bool) -> usize {
        let pml4 = alloc_zeroed_pt();
        map_2m_huge(pml4, 0x0000_0000, 0x0000_0000, PTE_P | PTE_W);
        map_2m_huge(pml4, 0x0020_0000, 0x0020_0000, PTE_P | PTE_W);
        map_2m_huge(pml4, 0xFEE0_0000, 0xFEE0_0000, PTE_P | PTE_W);

        let pml4_pa = pml4 as *const _ as usize;
        Self::map_user_page(pml4_pa, PRIVATE_STACK_VA, stack_pa, true);
        Self::map_user_page(pml4_pa, SHARED_TENSOR_POOL_VA, shm_pa, shm_writable);
        Self::map_user_page(pml4_pa, TELEMETRY_PAGE_VA, telem_pa, true);
        pml4_pa
    }

    unsafe fn map_user_page(root_pa: usize, va: usize, pa: usize, writable: bool) {
        let mut flags = PTE_P | PTE_U;
        if writable { flags |= PTE_W; }
        let pml4 = &mut *(root_pa as *mut PageTable4K);
        let pdpt = get_or_create_next(&mut pml4.entries[(va >> 39) & 0x1FF], flags);
        let pd   = get_or_create_next(&mut pdpt.entries[(va >> 30) & 0x1FF], flags);
        let pt   = get_or_create_next(&mut pd.entries[(va >> 21) & 0x1FF], flags);
        pt.entries[(va >> 12) & 0x1FF] = (pa as u64) | flags;
        asm!("invlpg [{}]", in(reg) va, options(nostack, preserves_flags));
    }

    unsafe fn unmap_user_page(root_pa: usize, va: usize) -> Option<usize> {
        let pml4 = &mut *(root_pa as *mut PageTable4K);
        let e4 = pml4.entries[(va >> 39) & 0x1FF];
        if (e4 & PTE_P) == 0 { return None; }
        let pdpt = &mut *((e4 & 0x000F_FFFF_FFFF_F000) as usize as *mut PageTable4K);
        let e3 = pdpt.entries[(va >> 30) & 0x1FF];
        if (e3 & PTE_P) == 0 { return None; }
        let pd = &mut *((e3 & 0x000F_FFFF_FFFF_F000) as usize as *mut PageTable4K);
        let e2 = pd.entries[(va >> 21) & 0x1FF];
        if (e2 & PTE_P) == 0 { return None; }
        let pt = &mut *((e2 & 0x000F_FFFF_FFFF_F000) as usize as *mut PageTable4K);
        let pte = &mut pt.entries[(va >> 12) & 0x1FF];
        if (*pte & PTE_P) == 0 { return None; }

        let old_pa = (*pte & 0x000F_FFFF_FFFF_F000) as usize;
        *pte = 0;
        asm!("invlpg [{}]", in(reg) va, options(nostack, preserves_flags));
        Some(old_pa)
    }

    unsafe fn switch_vspace(root_pa: usize) {
        switch_cr3(root_pa);
    }
}

#[inline(always)]
pub unsafe fn switch_cr3(new_pml4_pa: usize) {
    let cur: usize;
    asm!("mov {}, cr3", out(reg) cur, options(nomem, nostack));
    if cur != new_pml4_pa { asm!("mov cr3, {}", in(reg) new_pml4_pa, options(nostack)); }
}

unsafe fn map_2m_huge(pml4: &mut PageTable4K, va: usize, pa: usize, flags: u64) {
    let pdpt = get_or_create_next(&mut pml4.entries[(va >> 39) & 0x1FF], flags);
    let pd   = get_or_create_next(&mut pdpt.entries[(va >> 30) & 0x1FF], flags);
    pd.entries[(va >> 21) & 0x1FF] = (pa as u64) | flags | PTE_PS;
}

unsafe fn get_or_create_next(entry: &mut u64, flags: u64) -> &'static mut PageTable4K {
    if (*entry & PTE_P) == 0 {
        let next_pt = alloc_zeroed_pt();
        *entry = (next_pt as *const _ as u64) | PTE_P | PTE_W | (flags & PTE_U);
        next_pt
    } else {
        if (flags & PTE_U) != 0 { *entry |= PTE_U; }
        &mut *((*entry & 0x000F_FFFF_FFFF_F000) as usize as *mut PageTable4K)
    }
}
''',

    "kernel/src/arch/aarch64/mmu.rs": r'''use core::arch::asm;
use crate::hal::{ArchVSpace, CurrentArch};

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

pub const SHARED_TENSOR_VA: usize  = 0x0000_6000_0000;
pub const TELEMETRY_PAGE_VA: usize = 0x0000_6000_1000;
pub const PRIVATE_STACK_VA: usize  = 0x0000_7000_0000;

#[repr(C, align(4096))]
#[derive(Clone, Copy)]
pub struct ArmPageTable4K { pub entries: [u64; 512] }
impl ArmPageTable4K { pub const fn empty() -> Self { Self { entries: [0; 512] } } }

static mut ARM_PT_POOL: [ArmPageTable4K; 128] = [ArmPageTable4K::empty(); 128];
static mut ARM_PT_IDX: usize = 0;

unsafe fn alloc_pt() -> &'static mut ArmPageTable4K {
    let idx = ARM_PT_IDX;
    assert!(idx < 128);
    ARM_PT_IDX += 1;
    ARM_PT_POOL[idx] = ArmPageTable4K::empty();
    &mut ARM_PT_POOL[idx]
}

pub unsafe fn init_mmu_registers() {
    let mair: u64 = 0x0000_0000_0000_FF00;
    let tcr: u64 = (16 << 0) | (1 << 8) | (1 << 10) | (3 << 12) | (0 << 14) | (2 << 32);
    asm!("msr mair_el1, {mair}", "msr tcr_el1, {tcr}", "isb", mair = in(reg) mair, tcr = in(reg) tcr, options(nostack));
}

impl ArchVSpace for CurrentArch {
    unsafe fn create_process_vspace(stack_pa: usize, shm_pa: usize, telem_pa: usize, shm_writable: bool) -> usize {
        let l0 = alloc_pt();
        let l0_pa = l0 as *const _ as usize;

        let dev_flags = PTE_VALID | PTE_BLOCK | PTE_AF | PTE_AP_RW_EL1 | PTE_ATTR_DEVICE;
        map_2m_block_arm(l0_pa, 0x0800_0000, 0x0800_0000, dev_flags);
