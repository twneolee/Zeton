#![no_std]

use core::ptr::{copy_nonoverlapping, write_bytes};

pub const ZIMG_MAGIC: u32 = 0x5A49_4D47; // "ZIMG"
pub const ELF64_MAGIC: [u8; 4] = [0x7F, b'E', b'L', b'F'];
pub const PT_LOAD: u32 = 1;

/// InitRD 歸檔總標頭
#[repr(C)]
#[derive(Clone, Copy)]
pub struct ZimgHeader {
    pub magic: u32,
    pub version: u32,
    pub file_count: u32,
    pub total_size: u32,
}

/// 單一內嵌服務檔案描述條目 (固定 64 Bytes)
#[repr(C)]
#[derive(Clone, Copy)]
pub struct ZimgEntry {
    pub name: [u8; 32],   // UTF-8 服務名稱 (以 \0 結尾，如 "z-init")
    pub data_offset: u64, // 相對於 InitRD 起始位址的偏移量 (保證 4KB 對齊)
    pub data_size: u64,   // 檔案位元組長度
    pub flags: u64,       // 預留旗標 (例如是否附帶外部熱替換 .scbin)
    pub _reserved: u64,
}

/// 標準 ELF64 檔案標頭 (僅保留載入器所需的關鍵欄位)
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Elf64Header {
    pub e_ident: [u8; 16],
    pub e_type: u16,
    pub e_machine: u16,
    pub e_version: u32,
    pub e_entry: usize,     // User Space 程式進入點虛擬位址 (_start)
    pub e_phoff: usize,     // Program Header Table 檔案偏移量
    pub e_shoff: usize,
    pub e_flags: u32,
    pub e_ehsize: u16,
    pub e_phentsize: u16,
    pub e_phnum: u16,       // Program Header 數量
    pub e_shentsize: u16,
    pub e_shnum: u16,
    pub e_shstrndx: u16,
}

/// 標準 ELF64 Program Header (描述需要載入記憶體的區段)
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Elf64ProgramHeader {
    pub p_type: u32,
    pub p_flags: u32,       // PF_X=1, PF_W=2, PF_R=4
    pub p_offset: usize,    // 在 ELF 檔案中的偏移量
    pub p_vaddr: usize,     // 目標虛擬位址
    pub p_paddr: usize,
    pub p_filesz: usize,    // 在檔案中佔用的大小 (.text + .rodata + .data)
    pub p_memsz: usize,     // 在記憶體中佔用的大小 (包含需清零的 .bss)
    pub p_align: usize,
}

/// InitRD 唯讀解析句柄
pub struct InitRdArchive<'a> {
    base_ptr: *const u8,
    entries: &'a [ZimgEntry],
}

impl<'a> InitRdArchive<'a> {
    /// 從記憶體位址掛載 InitRD 映像
    pub unsafe fn from_addr(initrd_paddr: usize) -> Result<Self, &'static str> {
        let base_ptr = initrd_paddr as *const u8;
        let header = &*(base_ptr as *const ZimgHeader);
        if header.magic != ZIMG_MAGIC {
            return Err("無效的 InitRD ZIMG Magic Number");
        }

        let entries_ptr = base_ptr.add(core::mem::size_of::<ZimgHeader>()) as *const ZimgEntry;
        let entries = core::slice::from_raw_parts(entries_ptr, header.file_count as usize);

        Ok(Self { base_ptr, entries })
    }

    /// 依名稱尋找內嵌檔案的原始位元組切片 (例如尋找 "z-init")
    pub fn find_file(&self, target_name: &str) -> Option<&'a [u8]> {
        for entry in self.entries {
            let name_len = entry.name.iter().position(|&b| b == 0).unwrap_or(entry.name.len());
            if &entry.name[..name_len] == target_name.as_bytes() {
                let slice = unsafe {
                    core::slice::from_raw_parts(
                        self.base_ptr.add(entry.data_offset as usize),
                        entry.data_size as usize,
                    )
                };
                return Some(slice);
            }
        }
        None
    }
}

/// 跨三架構統一的「單頁框映射回呼介面」
pub trait PageMapper {
    /// 分配一塊 4KB 實體頁框並映射至指定的 User Space 虛擬位址 (設定 U=1)
    fn alloc_and_map_user_page(&mut self, va: usize, writable: bool, executable: bool) -> Result<usize, &'static str>;
}

/// 解析 ELF64 執行檔，將所有 PT_LOAD 區段映射進 User Space 頁表並回傳入口位址 (e_entry)
pub unsafe fn load_elf64_to_user_space<M: PageMapper>(
    elf_bytes: &[u8],
    mapper: &mut M,
) -> Result<usize, &'static str> {
    if elf_bytes.len() < core::mem::size_of::<Elf64Header>() {
        return Err("ELF 檔案過小");
    }

    let ehdr = &*(elf_bytes.as_ptr() as *const Elf64Header);
    if ehdr.e_ident[0..4] != ELF64_MAGIC {
        return Err("非合法 ELF64 執行檔");
    }

    let ph_base = elf_bytes.as_ptr().add(ehdr.e_phoff) as *const Elf64ProgramHeader;
    let phdrs = core::slice::from_raw_parts(ph_base, ehdr.e_phnum as usize);

    for ph in phdrs {
        if ph.p_type != PT_LOAD || ph.p_memsz == 0 {
            continue;
        }

        let writable = (ph.p_flags & 0x2) != 0;
        let executable = (ph.p_flags & 0x1) != 0;

        let start_va = ph.p_vaddr & !0xFFF;
        let end_va = (ph.p_vaddr + ph.p_memsz + 0xFFF) & !0xFFF;

        // 1. 逐頁配置實體 RAM 並映射至 User Space 頁表 (U=1)
        let mut cur_va = start_va;
        while cur_va < end_va {
            let pa = mapper.alloc_and_map_user_page(cur_va, writable, executable)?;
            // 先將整頁 4KB 清零（天然完成 .bss 清零）
            write_bytes(pa as *mut u8, 0, 4096);
            cur_va += 4096;
        }

        // 2. 將 ELF 檔案中的程式碼與初始化資料拷貝至對應記憶體區段
        if ph.p_filesz > 0 {
            let src = elf_bytes.as_ptr().add(ph.p_offset);
            let dst = ph.p_vaddr as *mut u8;
            copy_nonoverlapping(src, dst, ph.p_filesz);
        }
    }

    Ok(ehdr.e_entry)
}
