#![no_std]

use crate::hal::{ArchConsole, ArchVSpace, CurrentArch};
use crate::mm::{alloc_phys_frame, frame_allocator_stats, free_phys_frame, PAGE_SIZE};
use crate::sched::{
    respawn_service_tcb, ThreadState, CURRENT_TID, MAX_THREADS, UNIFIED_TCB_POOL, USER_MMAP_BASE,
};
use crate::{kprintln, TELEMETRY_PAGE, ZAGENT_STATE_NAMES, ZINIT_STATE_NAMES, ZNPUD_STATE_NAMES};
use core::ptr::write_volatile;
use core::sync::atomic::Ordering;

pub unsafe fn push_key_to_ring(mut ch: u8) {
    if ch == b'\r' {
        ch = b'\n';
    }
    if ch == 0x7F {
        ch = 0x08;
    }
    let head = TELEMETRY_PAGE.kbd_head.load(Ordering::Relaxed) as usize;
    let next = (head + 1) % 64;
    if next != (TELEMETRY_PAGE.kbd_tail.load(Ordering::Acquire) as usize) {
        let buf_ptr = &raw const TELEMETRY_PAGE.kbd_ring as *mut u8;
        write_volatile(buf_ptr.add(head), ch);
        TELEMETRY_PAGE
            .kbd_head
            .store(next as u32, Ordering::Release);
    }
}

pub fn unified_syscall_handler(id: usize, a0: usize, a1: usize, a2: usize, cpu_id: usize) -> usize {
    match id {
        0 => {
            if unsafe { TELEMETRY_PAGE.quiet_logs.load(Ordering::Acquire) } == 0 {
                match a0 {
                    1 | 4 => {
                        let tag = if a0 == 1 { "z-init#A" } else { "z-init#B (接管主權)" };
                        let b = (a2 as u32).to_le_bytes();
                        kprintln!(
                            "[Core #{} | ZeroCopy] {:<18} | Seq=#{:<3} | INT8 張量={:?}",
                            cpu_id, tag, a1, [b[0] as i8, b[1] as i8, b[2] as i8, b[3] as i8]
                        );
                    }
                    2 => kprintln!("[Core #{} | ZeroCopy] z-npud  (TinyML R/W)| Seq=#{:<3} | 推論: Safe={:4}, Risk={:4}", cpu_id, a1, (a2 & 0xFF) as u8 as i8, ((a2 >> 8) & 0xFF) as u8 as i8),
                    3 => {
                        let (s, r) = ((a2 & 0xFF) as u8 as i8, ((a2 >> 8) & 0xFF) as u8 as i8);
                        kprintln!("[Core #{} | ZeroCopy] z-agentd(Policy R/O)| Seq=#{:<3} | 決策 (Safe={}, Risk={}) -> {}", cpu_id, a1, s, r, if s >= r { "CRUISE" } else { "SAFE_HOLD" });
                    }
                    _ => {}
                }
            }
            0
        }
        1 => {
            let caller = unsafe { CURRENT_TID };
            if caller == 0 || caller == 3 {
                kprintln!("[監督決策] 核准重啟 TID={} 并回收動態實體頁框！", a0);
                unsafe {
                    respawn_service_tcb(a0, a1);
                    #[cfg(target_arch = "x86_64")]
                    crate::arch::x86_64::sched::supervisor_respawn_tcb(a0, a1);
                    #[cfg(target_arch = "aarch64")]
                    crate::arch::aarch64::exception::reset_saved_frame(a0);
                    #[cfg(target_arch = "riscv64")]
                    crate::arch::riscv64::trap::reset_saved_frame(a0);
                }
                0
            } else {
                usize::MAX
            }
        }
        2 => {
            let caller = unsafe { CURRENT_TID };
            if caller == 0 || caller == 3 || caller == 4 {
                kprintln!("\n[舊核心 v0.1.0 交接] 正在執行跨架構靜默交棒至 v0.2.0-LiveUpdated...");
                unsafe {
                    TELEMETRY_PAGE
                        .kernel_live_updated
                        .store(1, Ordering::Release);
                    #[cfg(target_arch = "x86_64")]
                    {
                        let mut vga = crate::arch::x86_64::vga::VgaText::new(0x0B);
                        vga.clear();
                        vga.write_str("ZeroN OS v0.2.0-LiveUpdated — Hot-Swap Complete!\n");
                    }
                }
                kprintln!(
                    "[新核心 v0.2.0 接管] 熱升級完成！保留 {} 隻運行中進程！\n",
                    MAX_THREADS
                );
                0
            } else {
                usize::MAX
            }
        }
        3 => {
            if let Some(rx) = CurrentArch::try_getchar() {
                unsafe {
                    push_key_to_ring(rx);
                }
            }
            if a0 != 0 {
                CurrentArch::putchar(a0 as u8);
            }
            0
        }
        4 => {
            let ver = if unsafe { TELEMETRY_PAGE.kernel_live_updated.load(Ordering::Acquire) } == 1
            {
                "v0.2.0-LiveUpdated"
            } else {
                "v0.1.0"
            };
            kprintln!("\n=== ZeroN OS 跨平台系統進程表 (Kernel: {}) ===", ver);
            kprintln!("TID | 服務名稱   | 綁定核心 | 運行狀態 | 動態堆積 (KB) | 重啟次數");
            kprintln!("----+------------+----------+----------+---------------+---------");
            for tid in 0..MAX_THREADS {
                let tcb = unsafe { UNIFIED_TCB_POOL[tid] };
                let name = match tid {
                    0 => "z-init#A",
                    1 => "z-npud",
                    2 => "z-agentd",
                    3 => "z-init#B",
                    4 => "z-shell",
                    _ => "Unknown",
                };
                let run_st = if tcb.state == ThreadState::Ready {
                    "Ready"
                } else {
                    "Faulted"
                };
                let heap_kb = (tcb.heap_brk.saturating_sub(tcb.heap_base)) / 1024;
                kprintln!(
                    " {:<2} | {:<10} | Core #{:<2} | {:<8} | {:<13} | {}",
                    tid,
                    name,
                    tcb.pinned_cpu,
                    run_st,
                    heap_kb,
                    tcb.restart_count
                );
            }
            kprintln!("==============================================================\n");
            0
        }
        5 => {
            // Syscall 5: sys_brk(new_brk) — 動態擴展或收縮當前進程堆積並即時配置/回收 4KB 頁框
            let tid = unsafe { CURRENT_TID };
            let tcb = unsafe { &mut UNIFIED_TCB_POOL[tid] };
            let new_brk = a0;

            if new_brk == 0 || new_brk < tcb.heap_base || new_brk > USER_MMAP_BASE {
                return tcb.heap_brk;
            }

            let old_page_end = (tcb.heap_brk + PAGE_SIZE - 1) & !(PAGE_SIZE - 1);
            let new_page_end = (new_brk + PAGE_SIZE - 1) & !(PAGE_SIZE - 1);

            if new_page_end > old_page_end {
                let mut va = old_page_end;
                while va < new_page_end {
                    let Some(pa) = alloc_phys_frame() else {
                        return tcb.heap_brk; // 實體記憶體不足，維持原 brk
                    };
                    unsafe {
                        CurrentArch::map_user_page(tcb.vspace_root, va, pa, true);
                    }
                    va += PAGE_SIZE;
                }
            } else if new_page_end < old_page_end {
                let mut va = new_page_end;
                while va < old_page_end {
                    if let Some(old_pa) =
                        unsafe { CurrentArch::unmap_user_page(tcb.vspace_root, va) }
                    {
                        free_phys_frame(old_pa);
                    }
                    va += PAGE_SIZE;
                }
            }

            tcb.heap_brk = new_brk;
            new_brk
        }
        6 => {
            // Syscall 6: sys_mmap(va_hint, len, writable) — 動態匿名分頁映射
            let tid = unsafe { CURRENT_TID };
            let root = unsafe { UNIFIED_TCB_POOL[tid].vspace_root };
            let start_va = if a0 == 0 {
                USER_MMAP_BASE
            } else {
                a0 & !(PAGE_SIZE - 1)
            };
            let pages = (a1 + PAGE_SIZE - 1) / PAGE_SIZE;
            let writable = a2 != 0;

            for i in 0..pages {
                let Some(pa) = alloc_phys_frame() else {
                    return usize::MAX;
                };
                unsafe {
                    CurrentArch::map_user_page(root, start_va + i * PAGE_SIZE, pa, writable);
                }
            }
            start_va
        }
        7 => {
            // Syscall 7: sys_munmap(va, len) — 解除映射並將實體頁框歸還全域位圖池
            let tid = unsafe { CURRENT_TID };
            let root = unsafe { UNIFIED_TCB_POOL[tid].vspace_root };
            let start_va = a0 & !(PAGE_SIZE - 1);
            let pages = (a1 + PAGE_SIZE - 1) / PAGE_SIZE;
            let mut freed = 0usize;

            for i in 0..pages {
                if let Some(pa) =
                    unsafe { CurrentArch::unmap_user_page(root, start_va + i * PAGE_SIZE) }
                {
                    if free_phys_frame(pa) {
                        freed += 1;
                    }
                }
            }
            freed
        }
        8 => {
            // Syscall 8: 查詢全域實體頁框分配與回收統計
            let (total, used, free) = frame_allocator_stats();
            kprintln!(
"\n[實體記憶體統計] 總容量: {} MB ({} 頁) | 已配置: {} 頁 ({} KB) | 可用: {} 頁 ({} KB)\n",
(total * 4) / 1024, total, used, used * 4, free, free * 4
        );
            0
        }
        _ => usize::MAX,
    }
}
