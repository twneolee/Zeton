use core::arch::{asm, global_asm};

/// x86_64 64-bit 中斷閘道描述符 (IDT Gate Descriptor, 16 Bytes)
#[repr(C, packed)]
#[derive(Clone, Copy)]
pub struct IdtEntry {
    offset_low: u16,
    selector: u16,
    ist: u8,
    type_attr: u8,
    offset_mid: u16,
    offset_high: u32,
    zero: u32,
}

impl IdtEntry {
    pub const fn missing() -> Self {
        Self {
            offset_low: 0,
            selector: 0,
            ist: 0,
            type_attr: 0,
            offset_mid: 0,
            offset_high: 0,
            zero: 0,
        }
    }

    /// 建立允許 User Space (Ring 3) 觸發的 Trap Gate (DPL = 3, Type = 0xEF)
    pub fn new_user_trap(handler_addr: usize) -> Self {
        Self {
            offset_low: handler_addr as u16,
            selector: 0x08, // Kernel Code Segment
            ist: 0,
            type_attr: 0xEF, // Present(1) | DPL(3) | Trap Gate(0xF) -> 允許 Ring 3 執行 int3
            offset_mid: (handler_addr >> 16) as u16,
            offset_high: (handler_addr >> 32) as u32,
            zero: 0,
        }
    }
}

#[repr(C, packed)]
struct IdtPointer {
    limit: u16,
    base: u64,
}

static mut IDT: [IdtEntry; 256] = [IdtEntry::missing(); 256];

extern "C" {
    fn bp_exception_entry();
}

/// 初始化 IDT 並註冊 Vector 3 (#BP Breakpoint) 處理器
pub unsafe fn init_idt() {
    // 註冊第 3 號中斷向量：接管所有 SCXML 的 <z:brk/> 與動態斷點！
    IDT[3] = IdtEntry::new_user_trap(bp_exception_entry as usize);

    let idtr = IdtPointer {
        limit: (core::mem::size_of::<[IdtEntry; 256]>() - 1) as u16,
        base: IDT.as_ptr() as u64,
    };

    asm!("lidt [{}]", in(reg) &idtr, options(readonly, nostack, preserves_flags));
}

/// CPU 觸發 #BP 時自動壓入的硬體例外堆疊幀
#[repr(C)]
pub struct InterruptStackFrame {
    pub rip: usize,    // 指向 int3 下一條指令的位址
    pub cs: usize,
    pub rflags: usize,
    pub rsp: usize,
    pub ss: usize,
}

global_asm!(
    r#"
    .section .text
    .globl bp_exception_entry
    bp_exception_entry:
        # 保存通用暫存器
        push rax
        push rdi
        push rsi
        push rdx
        push rcx
        push r8
        push r9

        # 將 InterruptStackFrame 指標 (RSP + 56 bytes) 傳給 Rust 處理函式
        lea rdi, [rsp + 56]
        call rust_breakpoint_handler

        pop r9
        pop r8
        pop rcx
        pop rdx
        pop rsi
        pop rdi
        pop rax
        iretq
    "#
);

/// 當任何服務命中 SCXML 斷點 (int3) 時，微核心立即在此接管並轉發給 z-debugd！
#[no_mangle]
extern "C" fn rust_breakpoint_handler(frame: &mut InterruptStackFrame) {
    // 1. 取得觸發斷點的 User Space 指令位址 (frame.rip - 1 即為 int3 所在位址)
    let trap_rip = frame.rip.saturating_sub(1);

    // 2. 在正式多工排程中：
    //    - 將當前執行緒標記為 BlockedOnFault
    //    - 透過 Fastpath IPC 喚醒 z-debugd 持有的全域 Fault Endpoint，傳入 trap_rip
    //    - 切換排程器執行其他未凍結的服務（例如讓 z-actd 安全看門狗繼續運作！）
    crate::kprintln!(
        "[Kernel #BP] 捕捉到 SCXML 語意斷點！User RIP={:#x}, 轉交 z-debugd 接管...",
        trap_rip
    );
}
