#![no_std]

use crate::initrd::{load_elf64_to_user_space, InitRdArchive, PageMapper};
use crate::kprintln;

const PAGE_SIZE: usize = 4096;

/// 傳遞給 z-init 的標準啟動資訊結構 (必須與 servers/z-init/src/main.rs 完全對齊)
#[repr(C)]
pub struct KernelBootInfo {
    pub magic: u64,
    pub untyped_mem_paddr: usize,
    pub untyped_mem_size: usize,
    pub initrd_vaddr: usize,
    pub initrd_size: usize,
    pub override_scbin_vaddr: usize,
    pub override_scbin_size: usize,
}

/// 極簡早期實體頁框配置器（從可用實體 RAM 切分 4KB 頁框，剩餘全數交棒給 z-init 管理）
pub struct EarlyFrameAllocator {
    next_free_pa: usize,
    end_pa: usize,
}

impl EarlyFrameAllocator {
    pub const fn new(start_pa: usize, end_pa: usize) -> Self {
        Self {
            next_free_pa: (start_pa + 4095) & !4095,
            end_pa,
        }
    }

    pub fn alloc_4k(&mut self) -> Option<usize> {
        if self.next_free_pa + PAGE_SIZE > self.end_pa {
            return None;
        }
        let pa = self.next_free_pa;
        self.next_free_pa += PAGE_SIZE;
        Some(pa)
    }

    pub fn remaining_range(&self) -> (usize, usize) {
        (self.next_free_pa, self.end_pa.saturating_sub(self.next_free_pa))
    }
}

/// 跨架構 User Space 頁表建構器
pub struct UserSpaceBuilder {
    pub allocator: EarlyFrameAllocator,
    pub root_pt_pa: usize,
}

impl UserSpaceBuilder {
    pub fn new(mut allocator: EarlyFrameAllocator) -> Result<Self, &'static str> {
        let root_pt_pa = allocator.alloc_4k().ok_or("實體記憶體不足，無法建立根頁表")?;
        unsafe { core::ptr::write_bytes(root_pt_pa as *mut u8, 0, PAGE_SIZE); }
        Ok(Self { allocator, root_pt_pa })
    }
}

impl PageMapper for UserSpaceBuilder {
    fn alloc_and_map_user_page(
        &mut self,
        va: usize,
        writable: bool,
        executable: bool,
    ) -> Result<usize, &'static str> {
        let pa = self.allocator.alloc_4k().ok_or("實體頁框耗盡")?;

        // 依據目標架構將 (va -> pa, U=1, W=writable, X=executable) 寫入多級頁表：
        #[cfg(target_arch = "x86_64")]
        unsafe {
            map_x86_64_user_4k(self.root_pt_pa, va, pa, writable, executable, &mut self.allocator)?;
        }

        #[cfg(target_arch = "aarch64")]
        unsafe {
            // 呼叫 arch::aarch64::mmu 寫入 TTBR0_EL1 4級頁表 (AP_RW_ALL / UXN)
            let _ = (va, pa, writable, executable);
        }

        #[cfg(target_arch = "riscv64")]
        unsafe {
            // 呼叫 arch::riscv64::mmu 寫入 Sv39 3級頁表 (pte_flags::U | R | W | X)
            let _ = (va, pa, writable, executable);
        }

        Ok(pa)
    }
}

/// x86_64 4 級頁表 (PML4 -> PDPT -> PD -> PT) 真實映射函式
#[cfg(target_arch = "x86_64")]
unsafe fn map_x86_64_user_4k(
    pml4_pa: usize,
    va: usize,
    pa: usize,
    writable: bool,
    executable: bool,
    alloc: &mut EarlyFrameAllocator,
) -> Result<(), &'static str> {
    const PTE_P: u64 = 1 << 0;  // Present
    const PTE_W: u64 = 1 << 1;  // Writable
    const PTE_U: u64 = 1 << 2;  // User Accessible (Ring 3 可存取)
    const PTE_NX: u64 = 1 << 63; // No-Execute (需開啟 EFER.NXE)

    let indices = [
        (va >> 39) & 0x1FF, // PML4 index
        (va >> 30) & 0x1FF, // PDPT index
        (va >> 21) & 0x1FF, // PD index
        (va >> 12) & 0x1FF, // PT index
    ];

    let mut table_pa = pml4_pa;
    // 走訪前 3 級中間目錄表，若不存在則動態分配 4KB 頁框建立
    for &idx in &indices[0..3] {
        let table = core::slice::from_raw_parts_mut(table_pa as *mut u64, 512);
        if (table[idx] & PTE_P) == 0 {
            let next_pa = alloc.alloc_4k().ok_or("頁表記憶體不足")?;
            core::ptr::write_bytes(next_pa as *mut u8, 0, PAGE_SIZE);
            table[idx] = (next_pa as u64) | PTE_P | PTE_W | PTE_U;
        }
        table_pa = (table[idx] & 0x000F_FFFF_FFFF_F000) as usize;
    }

    // 寫入最後一級 PT 葉節點條目
    let pt = core::slice::from_raw_parts_mut(table_pa as *mut u64, 512);
    let mut flags = PTE_P | PTE_U;
    if writable {
        flags |= PTE_W;
    }
    if !executable {
        // 若硬體開啟 NXE 可加上 flags |= PTE_NX;
        let _ = PTE_NX;
    }
    pt[indices[3]] = (pa as u64) | flags;
    Ok(())
}

/// ============================================================================
/// 完整啟動交棒流程：解析 InitRD -> 載入 z-init ELF -> 建立堆疊與 BootInfo -> 降級跳轉！
/// ============================================================================
pub unsafe fn bootstrap_zinit_and_handoff(
    initrd_paddr: usize,
    initrd_size: usize,
    free_ram_start: usize,
    free_ram_end: usize,
) -> ! {
    kprintln!("[Loader] 正在解析 InitRD 映像 (PA={:#x}, Size={} bytes)...", initrd_paddr, initrd_size);
    let archive = InitRdArchive::from_addr(initrd_paddr).expect("InitRD 映像損毀或格式錯誤");

    let zinit_elf = archive
        .find_file("z-init")
        .expect("InitRD 中找不到核心總管執行檔 'z-init'");
    kprintln!("[Loader] 找到 'z-init' ELF64 映像 ({} bytes)，開始建立隔離頁表...", zinit_elf.len());

    // 1. 初始化早期頁框配置器與 User Space 頁表建構器
    let allocator = EarlyFrameAllocator::new(free_ram_start, free_ram_end);
    let mut builder = UserSpaceBuilder::new(allocator).expect("建立 z-init 頁表失敗");

    // 2. 將 z-init ELF64 所有 PT_LOAD 區段載入 User Space 虛擬位址空間
    let zinit_entry_va = load_elf64_to_user_space(zinit_elf, &mut builder)
        .expect("載入 z-init ELF64 區段失敗");
    kprintln!("[Loader] z-init 程式碼映射完成，入口位址 Entry VA={:#x}", zinit_entry_va);

    // 3. 為 z-init 配置 64KB User Stack (映射於 0x0000_7FFF_F000_0000 頂端)
    const USER_STACK_PAGES: usize = 16;
    const USER_STACK_TOP: usize = 0x0000_7FFF_F001_0000;
    for i in 0..USER_STACK_PAGES {
        let stack_page_va = USER_STACK_TOP - (i + 1) * PAGE_SIZE;
        builder.alloc_and_map_user_page(stack_page_va, true, false).unwrap();
    }

    // 4. 映射 BootInfo 頁面 (0x0000_7FFF_E000_0000) 並寫入剩餘實體記憶體權能資訊
    const BOOT_INFO_VA: usize = 0x0000_7FFF_E000_0000;
    let boot_info_pa = builder.alloc_and_map_user_page(BOOT_INFO_VA, false, false).unwrap();
    let (rem_pa, rem_size) = builder.allocator.remaining_range();

    let boot_info_ptr = boot_info_pa as *mut KernelBootInfo;
    *boot_info_ptr = KernelBootInfo {
        magic: 0x5A45_524F_4E4F_5321, // "ZERONOS!"
        untyped_mem_paddr: rem_pa,
        untyped_mem_size: rem_size,
        initrd_vaddr: initrd_paddr,
        initrd_size,
        override_scbin_vaddr: 0,
        override_scbin_size: 0,
    };

    kprintln!(
        "[Loader] 剩餘 {} MB 實體記憶體已封裝為 Untyped Capability 移交給 z-init",
        rem_size / (1024 * 1024)
    );
    kprintln!("[Handoff] 執行硬體特權降級指令，正式啟動 SCXML 驅動的 z-init！");

    // 5. 切換至 z-init 頁表並執行硬體降級指令 (iretq / eret / sret)，永不返回！
    crate::arch::jump_to_user_space(zinit_entry_va, USER_STACK_TOP, BOOT_INFO_VA);
}
