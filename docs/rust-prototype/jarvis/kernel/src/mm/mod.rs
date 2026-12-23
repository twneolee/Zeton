#![no_std]

use core::ptr::write_bytes;
use core::sync::atomic::{AtomicBool, Ordering};

pub const PAGE_SIZE: usize = 4096;
/// 管理 64 MB 動態實體記憶體池 (16,384 個 4KB 頁框，對應 256 個 u64 位圖)
pub const MAX_MANAGED_FRAMES: usize = 16384;
const BITMAP_WORDS: usize = MAX_MANAGED_FRAMES / 64;

pub struct BitmapFrameAllocator {
    base_pa: usize,
    total_frames: usize,
    allocated_frames: usize,
    bitmap: [u64; BITMAP_WORDS],
}

impl BitmapFrameAllocator {
    pub const fn empty() -> Self {
        Self {
            base_pa: 0,
            total_frames: MAX_MANAGED_FRAMES,
            allocated_frames: 0,
            bitmap: [0; BITMAP_WORDS],
        }
    }

    pub fn init(&mut self, start_pa: usize) {
        self.base_pa = (start_pa + PAGE_SIZE - 1) & !(PAGE_SIZE - 1);
        self.allocated_frames = 0;
        self.bitmap = [0; BITMAP_WORDS];
    }

    /// 配置一個 4KB 實體頁框並清零，回傳實體位址 (PhysAddr)
    pub fn alloc_frame(&mut self) -> Option<usize> {
        for (word_idx, word) in self.bitmap.iter_mut().enumerate() {
            if *word != u64::MAX {
                let bit = (!*word).trailing_zeros() as usize;
                *word |= 1u64 << bit;
                self.allocated_frames += 1;
                let frame_idx = word_idx * 64 + bit;
                let pa = self.base_pa + frame_idx * PAGE_SIZE;
                unsafe { write_bytes(pa as *mut u8, 0, PAGE_SIZE); }
                return Some(pa);
            }
        }
        None
    }

    /// 回收並釋放指定的 4KB 實體頁框，使其可被後續配置重複利用
    pub fn free_frame(&mut self, pa: usize) -> bool {
        if pa < self.base_pa || (pa & (PAGE_SIZE - 1)) != 0 {
            return false;
        }
        let frame_idx = (pa - self.base_pa) / PAGE_SIZE;
        if frame_idx >= self.total_frames {
            return false;
        }
        let word_idx = frame_idx / 64;
        let bit = frame_idx % 64;
        let mask = 1u64 << bit;
        if (self.bitmap[word_idx] & mask) != 0 {
            self.bitmap[word_idx] &= !mask;
            self.allocated_frames -= 1;
            true
        } else {
            false
        }
    }

    pub fn stats(&self) -> (usize, usize, usize) {
        let free = self.total_frames - self.allocated_frames;
        (self.total_frames, self.allocated_frames, free)
    }
}

static FRAME_ALLOC_LOCK: AtomicBool = AtomicBool::new(false);
static mut GLOBAL_FRAME_ALLOC: BitmapFrameAllocator = BitmapFrameAllocator::empty();

fn with_frame_alloc<F, R>(f: F) -> R
where
    F: FnOnce(&mut BitmapFrameAllocator) -> R,
{
    while FRAME_ALLOC_LOCK
        .compare_exchange(false, true, Ordering::Acquire, Ordering::Relaxed)
        .is_err()
    {
        core::hint::spin_loop();
    }
    let res = unsafe { f(&mut *(&raw mut GLOBAL_FRAME_ALLOC)) };
    FRAME_ALLOC_LOCK.store(false, Ordering::Release);
    res
}

pub fn init_global_frame_allocator(start_pa: usize) {
    with_frame_alloc(|a| a.init(start_pa));
}

pub fn alloc_phys_frame() -> Option<usize> {
    with_frame_alloc(|a| a.alloc_frame())
}

pub fn free_phys_frame(pa: usize) -> bool {
    with_frame_alloc(|a| a.free_frame(pa))
}

pub fn frame_allocator_stats() -> (usize, usize, usize) {
    with_frame_alloc(|a| a.stats())
}
