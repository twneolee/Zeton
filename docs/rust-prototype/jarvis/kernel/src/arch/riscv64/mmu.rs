use crate::hal::{ArchVSpace, CurrentArch};
use core::arch::asm;

pub const PTE_V: u64 = 1 << 0;
pub const PTE_R: u64 = 1 << 1;
pub const PTE_W: u64 = 1 << 2;
pub const PTE_X: u64 = 1 << 3;
pub const PTE_U: u64 = 1 << 4;
pub const PTE_A: u64 = 1 << 6;
pub const PTE_D: u64 = 1 << 7;

pub const SHARED_TENSOR_VA: usize = 0x0000_6000_0000;
pub const TELEMETRY_PAGE_VA: usize = 0x0000_6000_1000;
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

static mut RV_PT_POOL: [RvPageTable4K; 160] = [RvPageTable4K::empty(); 160];
static mut RV_PT_IDX: usize = 0;

unsafe fn alloc_rv_pt() -> &'static mut RvPageTable4K {
    let idx = RV_PT_IDX;
    assert!(idx < 160);
    RV_PT_IDX += 1;
    RV_PT_POOL[idx] = RvPageTable4K::empty();
    &mut RV_PT_POOL[idx]
}

impl ArchVSpace for CurrentArch {
    unsafe fn create_process_vspace(
        stack_pa: usize,
        shm_pa: usize,
        telem_pa: usize,
        shm_writable: bool,
    ) -> usize {
        let l2 = alloc_rv_pt();
        let l2_pa = l2 as *const _ as usize;

        let dev_flags = PTE_V | PTE_R | PTE_W | PTE_A | PTE_D;
        let l1_uart = get_or_create_rv_next(&mut l2.entries[(0x1000_0000usize >> 30) & 0x1FF]);
        let l0_uart = get_or_create_rv_next(&mut l1_uart.entries[(0x1000_0000usize >> 21) & 0x1FF]);
        l0_uart.entries[(0x1000_0000usize >> 12) & 0x1FF] =
            ((0x1000_0000u64 >> 12) << 10) | dev_flags;

        let kern_flags = PTE_V | PTE_R | PTE_W | PTE_X | PTE_A | PTE_D;
        map_2m_megapage_sv39(l2_pa, 0x8000_0000, 0x8000_0000, kern_flags);
        map_2m_megapage_sv39(l2_pa, 0x8020_0000, 0x8020_0000, kern_flags);

        Self::map_user_page(l2_pa, PRIVATE_STACK_VA, stack_pa, true);
        Self::map_user_page(l2_pa, SHARED_TENSOR_VA, shm_pa, shm_writable);
        Self::map_user_page(l2_pa, TELEMETRY_PAGE_VA, telem_pa, true);
        l2_pa
    }

    unsafe fn map_user_page(root_pa: usize, va: usize, pa: usize, writable: bool) {
        let mut flags = PTE_V | PTE_R | PTE_X | PTE_U | PTE_A | PTE_D;
        if writable {
            flags |= PTE_W;
        }
        let l2 = &mut *(root_pa as *mut RvPageTable4K);
        let l1 = get_or_create_rv_next(&mut l2.entries[(va >> 30) & 0x1FF]);
        let l0 = get_or_create_rv_next(&mut l1.entries[(va >> 21) & 0x1FF]);
        l0.entries[(va >> 12) & 0x1FF] = ((pa as u64 >> 12) << 10) | flags;
        asm!("sfence.vma {}, zero", in(reg) va, options(nostack));
    }

    unsafe fn unmap_user_page(root_pa: usize, va: usize) -> Option<usize> {
        let l2 = &mut *(root_pa as *mut RvPageTable4K);
        let e2 = l2.entries[(va >> 30) & 0x1FF];
        if (e2 & PTE_V) == 0 {
            return None;
        }
        let l1 = &mut *(((e2 >> 10) & 0x0FFF_FFFF_FFFF) << 12 as usize as *mut RvPageTable4K);
        let e1 = l1.entries[(va >> 21) & 0x1FF];
        if (e1 & PTE_V) == 0 {
            return None;
        }
        let l0 = &mut *(((e1 >> 10) & 0x0FFF_FFFF_FFFF) << 12 as usize as *mut RvPageTable4K);
        let pte = &mut l0.entries[(va >> 12) & 0x1FF];
        if (*pte & PTE_V) == 0 {
            return None;
        }

        let old_pa = (((*pte >> 10) & 0x0FFF_FFFF_FFFF) << 12) as usize;
        *pte = 0;
        asm!("sfence.vma {}, zero", in(reg) va, options(nostack));
        Some(old_pa)
    }

    unsafe fn switch_vspace(root_pa: usize) {
        let satp_val: usize = (8usize << 60) | (root_pa >> 12);
        asm!("csrw satp, {satp}", "sfence.vma zero, zero", satp = in(reg) satp_val, options(nostack));
    }
}

unsafe fn map_2m_megapage_sv39(l2_pa: usize, va: usize, pa: usize, leaf_flags: u64) {
    let l2 = &mut *(l2_pa as *mut RvPageTable4K);
    let l1 = get_or_create_rv_next(&mut l2.entries[(va >> 30) & 0x1FF]);
    l1.entries[(va >> 21) & 0x1FF] = ((pa as u64 >> 12) << 10) | leaf_flags;
}

unsafe fn get_or_create_rv_next(entry: &mut u64) -> &'static mut RvPageTable4K {
    if (*entry & PTE_V) == 0 {
        let next = alloc_rv_pt();
        *entry = (((next as *const _ as u64) >> 12) << 10) | PTE_V;
        next
    } else {
        let ppn = (*entry >> 10) & 0x0FFF_FFFF_FFFF;
        &mut *((ppn << 12) as usize as *mut RvPageTable4K)
    }
}
