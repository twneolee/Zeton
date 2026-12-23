#![no_std]

use core::arch::asm;

/// ARM64 4KB 顆粒分頁描述符旗標 (Stage 1 Page Descriptor)
pub mod desc_flags {
    pub const VALID: u64 = 1 << 0;
    pub const TABLE_OR_PAGE: u64 = 1 << 1; // L0~L2 表描述符與 L3 4KB 頁描述符皆設為 1
    pub const ACCESS_FLAG: u64 = 1 << 10;  // AF bit (必須設為 1，否則首次存取會觸發 Access Fault)

    // 存取權限 AP[2:1] (bits [7:6])
    pub const AP_RW_EL1: u64 = 0b00 << 6;  // 僅 Kernel (EL1) 可讀寫，User (EL0) 禁止存取
    pub const AP_RW_ALL: u64 = 0b01 << 6;  // Kernel 與 User (EL0) 皆可讀寫
    pub const AP_RO_ALL: u64 = 0b11 << 6;  // Kernel 與 User 皆唯讀

    // 執行權限控制 (UXN = Unprivileged Execute Never, PXN = Privileged Execute Never)
    pub const UXN: u64 = 1 << 54;          // 禁止 User Space 執行
    pub const PXN: u64 = 1 << 53;          // 禁止 Kernel Space 執行 (防範權限提升攻擊)

    // 記憶體屬性索引 AttrIndx (對應 MAIR_EL1 暫存器槽位)
    pub const ATTR_NORMAL_CACHEABLE: u64 = 0 << 2; // 槽位 0：一般快取記憶體 (RAM / z-tensor-pool)
    pub const ATTR_DEVICE_MMIO: u64      = 1 << 2; // 槽位 1：裝置暫存器 (Strongly-Ordered, Non-Cacheable)
}

#[repr(C, align(4096))]
pub struct Arm64PageTable {
    pub entries: [u64; 512],
}

impl Arm64PageTable {
    pub const fn empty() -> Self {
        Self { entries: [0; 512] }
    }

    /// 配置 MAIR_EL1 與 TCR_EL1，並分別載入 User (TTBR0) 與 Kernel (TTBR1) 雙頁表！
    pub unsafe fn enable_dual_ttbr(
        user_l0_pa: usize,
        kernel_l0_pa: usize,
        asid: u16,
    ) {
        // 1. 設定 MAIR_EL1 (Memory Attribute Indirection Register):
        //    Attr0 (0xFF) = Normal Memory, Inner/Outer Write-Back Non-transient
        //    Attr1 (0x00) = Device-nGnRnE (專供 MMIO 暫存器使用，嚴禁重排與快取)
        let mair: u64 = (0x00 << 8) | 0xFF;
        asm!("msr mair_el1, {0}", in(reg) mair);

        // 2. 設定 TCR_EL1 (Translation Control Register):
        //    T0SZ = 16 (48-bit User Space), T1SZ = 16 (48-bit Kernel Space), TG0 = 4KB, TG1 = 4KB
        let tcr: u64 = (16 << 0)        // T0SZ = 16
            | (0b00 << 14)              // TG0 = 4KB
            | (0b11 << 12)              // SH0 = Inner Shareable (多核快取一致性)
            | (0b01 << 10)              // ORGN0 = Write-Back
            | (0b01 << 8)               // IRGN0 = Write-Back
            | (16 << 16)                // T1SZ = 16
            | (0b10 << 30)              // TG1 = 4KB
            | (0b11 << 28)              // SH1 = Inner Shareable
            | (0b01 << 26)              // ORGN1 = Write-Back
            | (0b01 << 24)              // IRGN1 = Write-Back
            | (0b101 << 32);            // IPS = 48-bit 實體位址空間 (256 TB)
        asm!("msr tcr_el1, {0}", in(reg) tcr);

        // 3. 寫入雙頁表基底暫存器 (帶入 ASID)
        let ttbr0_val = ((asid as u64) << 48) | (user_l0_pa as u64);
        let ttbr1_val = kernel_l0_pa as u64;
        asm!(
            "msr ttbr0_el1, {0}",
            "msr ttbr1_el1, {1}",
            "isb",
            in(reg) ttbr0_val,
            in(reg) ttbr1_val
        );

        // 4. 開啟 SCTLR_EL1 的 MMU (bit 0) 與資料/指令快取 (bits 2 & 12)
        let mut sctlr: u64;
        asm!("mrs {0}, sctlr_el1", out(reg) sctlr);
        sctlr |= (1 << 0) | (1 << 2) | (1 << 12);
        asm!(
            "msr sctlr_el1, {0}",
            "isb",
            "tlbi vmalle1",
            "dsb sy",
            "isb",
            in(reg) sctlr
        );
    }
}
