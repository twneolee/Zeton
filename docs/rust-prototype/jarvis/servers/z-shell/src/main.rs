#![no_std]
#![no_main]

use core::arch::asm;
use core::panic::PanicInfo;
use core::ptr::{read_volatile, write_volatile};
use core::sync::atomic::{AtomicU16, AtomicU32, AtomicU64, Ordering};
use zeron_syscall::sys_call3;

const TELEMETRY_VA: usize = 0x0000_6000_1000;
const USER_HEAP_BASE: usize = 0x0000_1000_0000;

#[repr(C)]
struct TelemetryPage {
    last_states: [AtomicU16; 8],
    fault_pending: AtomicU32,
    fault_tid: AtomicU32,
    fault_state: AtomicU32,
    active_primary_tid: AtomicU32,
    primary_heartbeat: AtomicU64,
    next_boot_role_is_watcher: AtomicU32,
    kernel_live_updated: AtomicU32,
    quiet_logs: AtomicU32,
    inject_agent_fault: AtomicU32,
    kbd_head: AtomicU32,
    kbd_tail: AtomicU32,
    kbd_ring: [u8; 64],
}

fn print_str(s: &str) {
    for &b in s.as_bytes() {
        unsafe {
            let _ = sys_call3(3, b as usize, 0, 0);
        }
    }
}

fn pop_key(telem: &TelemetryPage) -> Option<u8> {
    unsafe {
        let _ = sys_call3(3, 0, 0, 0);
    }
    let tail = telem.kbd_tail.load(Ordering::Relaxed) as usize;
    let head = telem.kbd_head.load(Ordering::Acquire) as usize;
    if tail == head {
        return None;
    }
    let ch = unsafe { read_volatile((&raw const telem.kbd_ring as *const u8).add(tail)) };
    telem
        .kbd_tail
        .store(((tail + 1) % 64) as u32, Ordering::Release);
    Some(ch)
}

/// 執行完整動態記憶體配置 (sys_brk + sys_mmap)、跨頁寫入驗證與頁框回收 (sys_munmap + brk 收縮) 實測
fn run_dynamic_memory_test() {
    print_str("[memtest] 1. 測試透過 sys_brk 擴展 64KB (16 個 4KB 頁框) 動態堆積...\n");
    let target_brk = USER_HEAP_BASE + 64 * 1024;
    let new_brk = unsafe { sys_call3(5, target_brk, 0, 0) };
    if new_brk != target_brk {
        print_str("[memtest] 失敗: sys_brk 擴展未達預期位址！\n");
        return;
    }

    // 在新擴展的第 1 頁與第 16 頁寫入資料並讀回驗證 MMU 映射已生效
    unsafe {
        write_volatile(USER_HEAP_BASE as *mut u64, 0x1122_3344_5566_7788);
        write_volatile((target_brk - 8) as *mut u64, 0xCAFE_BABE_DEAD_BEEF);
        let v1 = read_volatile(USER_HEAP_BASE as *const u64);
        let v2 = read_volatile((target_brk - 8) as *const u64);
        if v1 != 0x1122_3344_5566_7788 || v2 != 0xCAFE_BABE_DEAD_BEEF {
            print_str("[memtest] 失敗: 動態堆積讀寫校驗錯誤！\n");
            return;
        }
    }
    print_str("[memtest] 2. 64KB 動態堆積寫入/讀回驗證通過！配置 32KB 匿名 mmap 區...\n");
    let map_va = unsafe { sys_call3(6, 0x0000_2000_0000, 32 * 1024, 1) };
    unsafe {
        write_volatile(map_va as *mut u32, 0xABCD_1234);
    }
    unsafe {
        let _ = sys_call3(8, 0, 0, 0);
    } // 印出配置高峰期記憶體統計

    print_str("[memtest] 3. 執行 sys_munmap 與 sys_brk 收縮，將全部 24 個實體頁框歸還回收池...\n");
    let freed_mmap = unsafe { sys_call3(7, map_va, 32 * 1024, 0) };
    let shrunk_brk = unsafe { sys_call3(5, USER_HEAP_BASE, 0, 0) };
    if freed_mmap == 8 && shrunk_brk == USER_HEAP_BASE {
        print_str("[memtest] ✅ 全部 96KB (24 頁) 實體記憶體已成功解除映射並零洩漏回收！\n");
    }
    unsafe {
        let _ = sys_call3(8, 0, 0, 0);
    } // 印出回收後記憶體統計
}

#[no_mangle]
#[link_section = ".text.entry"]
pub extern "C" fn _start(_arg: usize) -> ! {
    let telem = unsafe { &*(TELEMETRY_VA as *const TelemetryPage) };
    telem.last_states[4].store(0, Ordering::Release);
    telem.quiet_logs.store(1, Ordering::Release);

    print_str("\n==========================================================\n");
    print_str("  ZeroN OS Interactive Shell (Dynamic VMM + Frame GC)\n");
    print_str("  輸入 'help' 查看指令 (新增: free, memtest)\n");
    print_str("==========================================================\n");
    print_str("zeron> ");

    let mut cmd_buf = [0u8; 32];
    let mut cmd_len = 0usize;

    loop {
        if let Some(ch) = pop_key(telem) {
            if ch == b'\n' {
                print_str("\r\n");
                let cmd = &cmd_buf[..cmd_len];
                if cmd == b"help" {
                    print_str("可用系統操控指令:\n");
                    print_str("  ps       - 查看所有進程狀態與各自動態堆積大小 (KB)\n");
                    print_str("  free     - 查看全域 64MB 位圖實體頁框配置與回收統計\n");
                    print_str(
                        "  memtest  - 實測 sys_brk / sys_mmap 動態擴展與實體頁框零洩漏回收\n",
                    );
                    print_str("  fault    - 向 z-agentd 注入越界故障，實測隔離與熱重啟\n");
                    print_str("  upgrade  - 觸發微核心原地熱更新 (v0.1.0 -> v0.2.0-LiveUpdated)\n");
                    print_str("  logs     - 切換開啟/關閉背景 AI 推論流水日誌\n");
                } else if cmd == b"ps" {
                    unsafe {
                        let _ = sys_call3(4, 0, 0, 0);
                    }
                } else if cmd == b"free" {
                    unsafe {
                        let _ = sys_call3(8, 0, 0, 0);
                    }
                } else if cmd == b"memtest" {
                    run_dynamic_memory_test();
                } else if cmd == b"fault" {
                    print_str("[z-shell] 已排程向 z-agentd 注入唯讀頁越界故障...\n");
                    telem.inject_agent_fault.store(1, Ordering::Release);
                } else if cmd == b"upgrade" {
                    unsafe {
                        let _ = sys_call3(2, 2, 0, 0);
                    }
                } else if cmd == b"logs" {
                    let next = if telem.quiet_logs.load(Ordering::Acquire) == 0 {
                        1
                    } else {
                        0
                    };
                    telem.quiet_logs.store(next, Ordering::Release);
                    print_str(if next == 0 {
                        "[z-shell] 已開啟背景日誌\n"
                    } else {
                        "[z-shell] 已切回安靜模式\n"
                    });
                } else if !cmd.is_empty() {
                    print_str("未知指令 (請輸入 'help' 查看可用指令)\n");
                }
                cmd_len = 0;
                print_str("zeron> ");
            } else if ch == 0x08 {
                if cmd_len > 0 {
                    cmd_len -= 1;
                    print_str("\x08 \x08");
                }
            } else if ch >= 0x20 && ch <= 0x7E && cmd_len < cmd_buf.len() {
                cmd_buf[cmd_len] = ch;
                cmd_len += 1;
                unsafe {
                    let _ = sys_call3(3, ch as usize, 0, 0);
                }
            }
        }
        for _ in 0..50_000 {
            unsafe {
                asm!("pause");
            }
        }
    }
}

#[panic_handler]
fn panic(_info: &PanicInfo) -> ! {
    loop {
        unsafe {
            asm!("pause");
        }
    }
}
