use crate::arch::x86_64::vspace::{map_4k_in_pml4, PTE_P, PTE_U, PTE_W};
use core::ptr::{copy_nonoverlapping, write_bytes};

const ZIMG_MAGIC: u32 = 0x5A49_4D47;
const ELF64_MAGIC: [u8; 4] = [0x7F, b'E', b'L', b'F'];

#[repr(C)]
#[derive(Clone, Copy)]
struct ZimgHeader {
    magic: u32,
    version: u32,
    file_count: u32,
    total_size: u32,
}
#[repr(C)]
#[derive(Clone, Copy)]
struct ZimgEntry {
    name: [u8; 32],
    data_offset: u64,
    data_size: u64,
    flags: u64,
    _res: u64,
}
#[repr(C)]
#[derive(Clone, Copy)]
struct Elf64Header {
    e_ident: [u8; 16],
    e_type: u16,
    e_machine: u16,
    e_version: u32,
    e_entry: usize,
    e_phoff: usize,
    e_shoff: usize,
    e_flags: u32,
    e_ehsize: u16,
    e_phentsize: u16,
    e_phnum: u16,
    e_shentsize: u16,
    e_shnum: u16,
    e_shstrndx: u16,
}
#[repr(C)]
#[derive(Clone, Copy)]
struct Elf64Phdr {
    p_type: u32,
    p_flags: u32,
    p_offset: usize,
    p_vaddr: usize,
    p_paddr: usize,
    p_filesz: usize,
    p_memsz: usize,
    p_align: usize,
}

pub unsafe fn find_mb2_initrd(mb2: usize) -> Option<(usize, usize)> {
    if mb2 == 0 {
        return None;
    }
    let total = *(mb2 as *const u32) as usize;
    let mut off = 8usize;
    while off + 8 <= total {
        let p = (mb2 + off) as *const u32;
        let (t, sz) = (*p, *p.add(1) as usize);
        if t == 0 || sz < 8 {
            break;
        }
        if t == 3 {
            return Some((
                *p.add(2) as usize,
                (*p.add(3) as usize) - (*p.add(2) as usize),
            ));
        }
        off += (sz + 7) & !7;
    }
    None
}

pub struct PhysBumpAlloc {
    next_pa: usize,
}
impl PhysBumpAlloc {
    pub const fn new(start: usize) -> Self {
        Self {
            next_pa: (start + 4095) & !4095,
        }
    }
    pub fn alloc_page(&mut self) -> usize {
        let pa = self.next_pa;

        self.next_pa += 4096;
        unsafe {
            write_bytes(pa as *mut u8, 0, 4096);
        }
        pa
    }
}

pub unsafe fn load_service_elf_from_zimg(
    initrd_pa: usize,
    name: &str,
    pml4: usize,
    alloc: &mut PhysBumpAlloc,
) -> Result<usize, &'static str> {
    let base = initrd_pa as *const u8;
    let hdr = &*(base as *const ZimgHeader);
    if hdr.magic != ZIMG_MAGIC {
        return Err("Bad ZIMG magic");
    }
    let entries =
        core::slice::from_raw_parts(base.add(16) as *const ZimgEntry, hdr.file_count as usize);
    let mut target: Option<&[u8]> = None;
    for e in entries {
        let len = e.name.iter().position(|&b| b == 0).unwrap_or(32);
        if &e.name[..len] == name.as_bytes() {
            target = Some(core::slice::from_raw_parts(
                base.add(e.data_offset as usize),
                e.data_size as usize,
            ));
            break;
        }
    }
    let elf = target.ok_or("Service ELF not found")?;
    let ehdr = &*(elf.as_ptr() as *const Elf64Header);
    if ehdr.e_ident[0..4] != ELF64_MAGIC {
        return Err("Bad ELF64 magic");
    }
    let phdrs = core::slice::from_raw_parts(
        elf.as_ptr().add(ehdr.e_phoff) as *const Elf64Phdr,
        ehdr.e_phnum as usize,
    );
    for ph in phdrs {
        if ph.p_type != 1 || ph.p_memsz == 0 {
            continue;
        }
        let mut va = ph.p_vaddr & !0xFFF;
        let end_va = (ph.p_vaddr + ph.p_memsz + 0xFFF) & !0xFFF;
        while va < end_va {
            let pa = alloc.alloc_page();
            map_4k_in_pml4(pml4, va, pa, PTE_P | PTE_W | PTE_U);
            let cs = va.max(ph.p_vaddr);
            let ce = (va + 4096).min(ph.p_vaddr + ph.p_filesz);
            if ce > cs {
                copy_nonoverlapping(
                    elf.as_ptr().add(ph.p_offset + (cs - ph.p_vaddr)),
                    (pa + (cs - va)) as *mut u8,
                    ce - cs,
                );
            }
            va += 4096;
        }
    }
    Ok(ehdr.e_entry)
}
