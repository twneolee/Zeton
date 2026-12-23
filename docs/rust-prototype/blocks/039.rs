/// 執行特權級降級 (Ring 0 -> Ring 3)，正式啟動第一個 SCXML 服務 (z-init)！
pub unsafe fn enter_user_space_x86(user_entry_va: usize, user_stack_va: usize, boot_info_va: usize) -> ! {
    // GDT 選擇子：User Data = 0x20 | 3 (RPL=3) = 0x23; User Code = 0x18 | 3 = 0x1B
    asm!(
        "cli",
        "mov ax, 0x23",
        "mov ds, ax",
        "mov es, ax",
        "mov fs, ax",
        "mov gs, ax",
        "push 0x23",            // SS (User Data Segment)
        "push {stack}",         // RSP (User Stack Pointer)
        "push 0x202",           // RFLAGS (IF = 1 開啟中斷)
        "push 0x1B",            // CS (User Code Segment)
        "push {entry}",         // RIP (z-init 入口位址)
        "mov rdi, {boot_info}", // System V AMD64 ABI 第一個參數 RDI = boot_info_va
        "iretq",
        stack = in(reg) user_stack_va,
        entry = in(reg) user_entry_va,
        boot_info = in(reg) boot_info_va,
        options(noreturn)
    );
}
