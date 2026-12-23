pub type VirtAddr = usize;
pub type PhysAddr = usize;
pub type IrqNum = u32;
pub type HartId = usize;

/// 跨架構統一的 IPC 暫存器視圖（對應 Fastpath 短訊息傳遞）
/// ARM64 可映射 x0..x7；RISC-V 可映射 a0..a7
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct IpcRegs {
    pub tag: usize,
    pub msg: [usize; 7],
}

/// 執行緒中斷/陷入時的硬體上下文快照
pub trait TrapContext: Sized + Copy {
    fn pc(&self) -> VirtAddr;
    fn set_pc(&mut self, pc: VirtAddr);
    fn sp(&self) -> VirtAddr;
    fn set_sp(&mut self, sp: VirtAddr);

    /// 設定是否啟用硬體單步執行（供 z-debugd 逐行/逐指令除錯）
    fn set_single_step(&mut self, enabled: bool);

    /// 讀取或寫入 IPC 暫存器窗口（供 Fastpath IPC 直接搬移）
    fn read_ipc_regs(&self) -> IpcRegs;
    fn write_ipc_regs(&mut self, regs: IpcRegs);
}

/// 頁表映射權限旗標
#[derive(Clone, Copy)]
pub struct MapFlags {
    pub readable: bool,
    pub writable: bool,
    pub executable: bool,
    pub user: bool,
    pub device_mmio: bool, // True 時設為 Device/Uncached，False 時為 Normal Cacheable
}

/// 位址空間（VSpace）抽象：封裝底層硬體頁表細節
pub trait ArchVSpace {
    /// 映射單一分頁（4KB）
    fn map_page(
        &mut self,
        va: VirtAddr,
        pa: PhysAddr,
        flags: MapFlags,
        alloc_pt: &mut dyn FnMut() -> Option<PhysAddr>,
    ) -> Result<(), HalError>;

    /// 解除分頁映射並觸發對應位址/ASID 的 TLB 失效
    fn unmap_page(&mut self, va: VirtAddr) -> Result<PhysAddr, HalError>;

    /// 啟用此位址空間（切換 TTBR0_EL1 或 satp 並帶入 ASID）
    fn activate(&self);
}

/// 架構層主介面：由 aarch64 與 riscv64 各自實作
pub trait ArchHal {
    type Context: TrapContext;
    type VSpace: ArchVSpace;

    /// 取得目前正在執行的硬體核心 ID（MPIDR_EL1 對應核心索引 / mhartid）
    fn current_hart_id(&self) -> HartId;

    /// 全域或本核開關中斷
    fn irq_enable(&self);
    fn irq_disable(&self);

    /// 中斷控制器與計時器操作
    fn irq_ack_and_claim(&self) -> Option<IrqNum>;
    fn irq_eoi(&self, irq: IrqNum);
    fn irq_set_mask(&self, irq: IrqNum, masked: bool);
    fn set_next_timer_deadline_ns(&self, deadline_ns: u64);
    fn now_ns(&self) -> u64;

    /// 喚醒其他 CPU 核心（ARM64 走 PSCI，RISC-V 走 SBI HSM）
    fn start_secondary_hart(
        &self,
        hart_id: HartId,
        entry_pa: PhysAddr,
        opaque_arg: usize,
    ) -> Result<(), HalError>;

    /// 首次跳轉進入 User Space（如 z-init），永不返回
    fn enter_user_mode(
        &self,
        entry_va: VirtAddr,
        stack_va: VirtAddr,
        arg0: usize,
        arg1: usize,
    ) -> !;

    /// 系統重啟（Watchdog / PSCI System Reset / SBI SRST）
    fn system_reset(&self) -> !;
}
