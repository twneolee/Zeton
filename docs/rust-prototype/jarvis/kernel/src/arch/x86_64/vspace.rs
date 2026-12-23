use core::arch::asm;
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
