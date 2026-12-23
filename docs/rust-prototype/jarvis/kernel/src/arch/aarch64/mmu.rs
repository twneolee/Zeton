use crate::hal::{ArchVSpace, CurrentArch};
use core::arch::asm;

pub const PTE_VALID: u64 = 1 << 0;
pub const PTE_TABLE: u64 = 1 << 1;
pub const PTE_PAGE: u64 = 1 << 1;
pub const PTE_BLOCK: u64 = 0 << 1;
pub const PTE_AF: u64 = 1 << 10;
pub const PTE_SH_INNER: u64 = 3 << 8;
pub const PTE_AP_RW_EL1: u64 = 0 << 6;
pub const PTE_AP_RW_EL0: u64 = 1 << 6;
pub const PTE_AP_RO_EL0: u64 = 3 << 6;
pub const PTE_ATTR_DEVICE: u64 = 0 << 2;
pub const PTE_ATTR_NORMAL: u64 = 1 << 2;

pub const SHARED_TENSOR_VA: usize = 0x0000_6000_0000;
pub const TELEMETRY_PAGE_VA: usize = 0x0000_6000_1000;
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
    unsafe fn create_process_vspace(
        stack_pa: usize,
        shm_pa: usize,
        telem_pa: usize,
        shm_writable: bool,
    ) -> usize {
        let l0 = alloc_pt();
        let l0_pa = l0 as *const _ as usize;
        let dev_flags = PTE_VALID | PTE_BLOCK | PTE_AF | PTE_AP_RW_EL1 | PTE_ATTR_DEVICE;
        map_2m_block_arm(l0_pa, 0x0800_0000, 0x0800_0000, dev_flags);
        map_2m_block_arm(l0_pa, 0x0900_0000, 0x0900_0000, dev_flags);

        let kern_flags =
            PTE_VALID | PTE_BLOCK | PTE_AF | PTE_SH_INNER | PTE_AP_RW_EL1 | PTE_ATTR_NORMAL;
        map_2m_block_arm(l0_pa, 0x4000_0000, 0x4000_0000, kern_flags);
        map_2m_block_arm(l0_pa, 0x4020_0000, 0x4020_0000, kern_flags);

        Self::map_user_page(l0_pa, PRIVATE_STACK_VA, stack_pa, true);
        Self::map_user_page(l0_pa, SHARED_TENSOR_VA, shm_pa, shm_writable);
        Self::map_user_page(l0_pa, TELEMETRY_PAGE_VA, telem_pa, true);
        l0_pa
    }

    unsafe fn map_user_page(root_pa: usize, va: usize, pa: usize, writable: bool) {
        let ap = if writable {
            PTE_AP_RW_EL0
        } else {
            PTE_AP_RO_EL0
        };
        let page_flags = PTE_VALID | PTE_PAGE | PTE_AF | PTE_SH_INNER | ap | PTE_ATTR_NORMAL;
        let l0 = &mut *(root_pa as *mut ArmPageTable4K);
        let l1 = get_or_create_table(&mut l0.entries[(va >> 39) & 0x1FF]);
        let l2 = get_or_create_table(&mut l1.entries[(va >> 30) & 0x1FF]);
        let l3 = get_or_create_table(&mut l2.entries[(va >> 21) & 0x1FF]);
        l3.entries[(va >> 12) & 0x1FF] = (pa as u64) | page_flags;
        asm!(
            "dsb ishst",
            "tlbi vmalle1",
            "dsb ish",
            "isb",
            options(nostack)
        );
    }

    unsafe fn unmap_user_page(root_pa: usize, va: usize) -> Option<usize> {
        let l0 = &mut *(root_pa as *mut ArmPageTable4K);
        let e0 = l0.entries[(va >> 39) & 0x1FF];
        if (e0 & PTE_VALID) == 0 {
            return None;
        }
        let l1 = &mut *((e0 & 0x0000_FFFF_FFFF_F000) as usize as *mut ArmPageTable4K);
        let e1 = l1.entries[(va >> 30) & 0x1FF];
        if (e1 & PTE_VALID) == 0 {
            return None;
        }
        let l2 = &mut *((e1 & 0x0000_FFFF_FFFF_F000) as usize as *mut ArmPageTable4K);
        let e2 = l2.entries[(va >> 21) & 0x1FF];
        if (e2 & PTE_VALID) == 0 {
            return None;
        }
        let l3 = &mut *((e2 & 0x0000_FFFF_FFFF_F000) as usize as *mut ArmPageTable4K);
        let pte = &mut l3.entries[(va >> 12) & 0x1FF];
        if (*pte & PTE_VALID) == 0 {
            return None;
        }

        let old_pa = (*pte & 0x0000_FFFF_FFFF_F000) as usize;
        *pte = 0;
        asm!(
            "dsb ishst",
            "tlbi vmalle1",
            "dsb ish",
            "isb",
            options(nostack)
        );
        Some(old_pa)
    }

    unsafe fn switch_vspace(root_pa: usize) {
        asm!(
        "msr ttbr0_el1, {ttbr}", "isb", "tlbi vmalle1", "dsb ish", "isb",
                "mrs {sctlr}, sctlr_el1",
                    "orr {sctlr}, {sctlr}, #1",
                    "orr {sctlr}, {sctlr}, #(1 << 2)",
                    "orr {sctlr}, {sctlr}, #(1 << 12)",
        "msr sctlr_el1, {sctlr}", "isb",
        ttbr = in(reg) root_pa, sctlr = out(reg) _, options(nostack)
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
