// 在 kernel/src/main.rs 頂部加入模組宣告
pub mod initrd;
pub mod loader;

// 在 kernel_common_main(...) 準備完成後直接執行交棒：
// unsafe {
//     loader::bootstrap_zinit_and_handoff(
//         initrd_paddr,
//         initrd_size,
//         0x0200_0000, // 32MB 處起為可用實體記憶體池
//         0x2000_0000, // 512MB 實體記憶體上限
//     );
// }
