use core::arch::asm;

const PAGE_SIZE: usize = 4096;

/// Sv39 頁表條目 (PTE) 權限位元定義
pub mod pte_flags {
    pub const V: usize = 1 << 0; // Valid (有效)
    pub const R: usize = 1 << 1; // Readable (可讀)
    pub const W: usize = 1 << 2; // Writable (可寫)
    pub const X: usize = 1 << 3; // Executable (可執行)
    pub const U: usize = 1 << 4; // User (1 = User Space 可存取; 0 = 僅 Kernel Space 可存取)
    pub const A: usize = 1 << 6; // Accessed
    pub const D: usize = 1 << 7; // Dirty
}

/// 4KB 對齊的 Sv39 單級頁表（512 個 64-bit 條目）
#[repr(C, align(4096))]
pub struct PageTable {
    pub entries: [usize; 512],
}

impl PageTable {
    pub const fn empty() -> Self {
        Self { entries: [0; 512] }
    }

    /// 映射單一 4KB 分頁（簡化版：由呼叫端傳入預先分配的 L1/L0 中間頁表）
    pub fn map_4k(
        &mut self,
        va: usize,
        pa: usize,
        flags: usize,
        l1_table: &mut PageTable,
        l0_table: &mut PageTable,
    ) {
        let vpn2 = (va >> 30) & 0x1FF;
        let vpn1 = (va >> 21) & 0x1FF;
        let vpn0 = (va >> 12) & 0x1FF;

        // 指向下一級頁表的 PTE (R=0, W=0, X=0, V=1)
        let l1_pa = l1_table as *const _ as usize;
        self.entries[vpn2] = ((l1_pa >> 12) << 10) | pte_flags::V;

        let l0_pa = l0_table as *const _ as usize;
        l1_table.entries[vpn1] = ((l0_pa >> 12) << 10) | pte_flags::V;

        // 葉節點 PTE 填入實體頁框號 (PPN) 與權限旗標
        l0_table.entries[vpn0] = ((pa >> 12) << 10) | flags | pte_flags::V | pte_flags::A | pte_flags::D;
    }

    /// 啟動 Sv39 分頁模式 (Mode = 8) 並刷新 TLB
    pub unsafe fn activate(&self, asid: usize) {
        let root_ppn = (self as *const _ as usize) >> 12;
        let satp_val = (8usize << 60) | ((asid & 0xFFFF) << 44) | root_ppn;
        asm!(
            "csrw satp, {0}",
            "sfence.vma zero, zero",
            in(reg) satp_val
        );
    }
}

/// 執行特權級降級 (S-Mode -> U-Mode)，正式啟動第一個 SCXML 服務 (z-init)！
pub unsafe fn enter_user_space(user_entry_va: usize, user_stack_va: usize, boot_info_va: usize) -> ! {
    // 1. 設定 sstatus：清除 SPP 位元 (bit 8 = 0 代表 sret 後進入 User Mode)，開啟 SPIE (bit 5 = 1)
    let mut sstatus: usize;
    asm!("csrr {0}, sstatus", out(reg) sstatus);
    sstatus &= !(1 << 8); // SPP = 0 (U-Mode)
    sstatus |= 1 << 5;    // SPIE = 1 (進入 User Mode 後允許中斷)
    asm!("csrw sstatus, {0}", in(reg) sstatus);

    // 2. 設定 sepc 為 z-init 的 User Space 虛擬入口位址
    asm!("csrw sepc, {0}", in(reg) user_entry_va);

    // 3. 設定 User Stack (sp)、將 BootInfo 指標放入 a0 傳給 z-init，並執行 sret 跳轉！
    asm!(
        "mv sp, {stack}",
        "mv a0, {boot_info}",
        "sret",
        stack = in(reg) user_stack_va,
        boot_info = in(reg) boot_info_va,
        options(noreturn)
    );
}
