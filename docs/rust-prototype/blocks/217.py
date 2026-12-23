from pathlib import Path

ROOT = Path("jarvis")

FILES_PART26A = {
    # 1. 新增跨平台位圖實體頁框分配與回收器 (kernel/src/mm/mod.rs)
    "kernel/src/mm/mod.rs": r'''#![no_std]

use core::ptr::write_bytes;
use core::sync::atomic::{AtomicBool, Ordering};

pub const PAGE_SIZE: usize = 4096;
/// 管理 64 MB 動態實體記憶體池 (16,384 個 4KB 頁框，對應 256 個 u64 位圖)
pub const MAX_MANAGED_FRAMES: usize = 16384;
const BITMAP_WORDS: usize = MAX_MANAGED_FRAMES / 64;

pub struct BitmapFrameAllocator {
    base_pa: usize,
    total_frames: usize,
    allocated_frames: usize,
    bitmap: [u64; BITMAP_WORDS],
}

impl BitmapFrameAllocator {
    pub const fn empty() -> Self {
        Self {
            base_pa: 0,
            total_frames: MAX_MANAGED_FRAMES,
            allocated_frames: 0,
            bitmap: [0; BITMAP_WORDS],
        }
    }

    pub fn init(&mut self, start_pa: usize) {
        self.base_pa = (start_pa + PAGE_SIZE - 1) & !(PAGE_SIZE - 1);
        self.allocated_frames = 0;
        self.bitmap = [0; BITMAP_WORDS];
    }

    /// 配置一個 4KB 實體頁框並清零，回傳實體位址 (PhysAddr)
    pub fn alloc_frame(&mut self) -> Option<usize> {
        for (word_idx, word) in self.bitmap.iter_mut().enumerate() {
            if *word != u64::MAX {
                let bit = (!*word).trailing_zeros() as usize;
                *word |= 1u64 << bit;
                self.allocated_frames += 1;
                let frame_idx = word_idx * 64 + bit;
                let pa = self.base_pa + frame_idx * PAGE_SIZE;
                unsafe { write_bytes(pa as *mut u8, 0, PAGE_SIZE); }
                return Some(pa);
            }
        }
        None
    }

    /// 回收並釋放指定的 4KB 實體頁框，使其可被後續配置重複利用
    pub fn free_frame(&mut self, pa: usize) -> bool {
        if pa < self.base_pa || (pa & (PAGE_SIZE - 1)) != 0 {
            return false;
        }
        let frame_idx = (pa - self.base_pa) / PAGE_SIZE;
        if frame_idx >= self.total_frames {
            return false;
        }
        let word_idx = frame_idx / 64;
        let bit = frame_idx % 64;
        let mask = 1u64 << bit;
        if (self.bitmap[word_idx] & mask) != 0 {
            self.bitmap[word_idx] &= !mask;
            self.allocated_frames -= 1;
            true
        } else {
            false
        }
    }

    pub fn stats(&self) -> (usize, usize, usize) {
        let free = self.total_frames - self.allocated_frames;
        (self.total_frames, self.allocated_frames, free)
    }
}

static FRAME_ALLOC_LOCK: AtomicBool = AtomicBool::new(false);
static mut GLOBAL_FRAME_ALLOC: BitmapFrameAllocator = BitmapFrameAllocator::empty();

fn with_frame_alloc<F, R>(f: F) -> R
where
    F: FnOnce(&mut BitmapFrameAllocator) -> R,
{
    while FRAME_ALLOC_LOCK
        .compare_exchange(false, true, Ordering::Acquire, Ordering::Relaxed)
        .is_err()
    {
        core::hint::spin_loop();
    }
    let res = unsafe { f(&mut *(&raw mut GLOBAL_FRAME_ALLOC)) };
    FRAME_ALLOC_LOCK.store(false, Ordering::Release);
    res
}

pub fn init_global_frame_allocator(start_pa: usize) {
    with_frame_alloc(|a| a.init(start_pa));
}

pub fn alloc_phys_frame() -> Option<usize> {
    with_frame_alloc(|a| a.alloc_frame())
}

pub fn free_phys_frame(pa: usize) -> bool {
    with_frame_alloc(|a| a.free_frame(pa))
}

pub fn frame_allocator_stats() -> (usize, usize, usize) {
    with_frame_alloc(|a| a.stats())
}
''',

    # 2. 更新 kernel/src/hal/mod.rs：在 ArchVSpace 新增 unmap_user_page 解除映射介面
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

    # 3. 更新 x86_64 vspace.rs：實作 unmap_user_page 與 invlpg 單頁 TLB 刷新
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

static mut PT_POOL: [PageTable4K; 160] = [PageTable4K::empty(); 160];
static mut PT_NEXT_IDX: usize = 0;

unsafe fn alloc_zeroed_pt() -> &'static mut PageTable4K {
    let idx = PT_NEXT_IDX;
    assert!(idx < 160);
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
        asm!("invlpg [{}]", in(reg) va, options(nostack));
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
        asm!("invlpg [{}]", in(reg) va, options(nostack));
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

    # 4. 更新 ARM64 mmu.rs：實作 unmap_user_page 與 TLB 刷新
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

static mut ARM_PT_POOL: [ArmPageTable4K; 160] = [ArmPageTable4K::empty(); 160];
static mut ARM_PT_IDX: usize = 0;

unsafe fn alloc_pt() -> &'static mut ArmPageTable4K {
    let idx = ARM_PT_IDX;
    assert!(idx < 160);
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
