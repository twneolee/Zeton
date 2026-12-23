#![no_std]

use core::sync::atomic::{AtomicU64, Ordering};

pub const RING_MAGIC: u32 = 0x5A54_504C; // "ZTPL" (ZeroN Tensor Pool)

/// 單一張量槽位描述符（精確對齊 64 Bytes = 1 個 x86_64/ARM64 CPU Cache Line）
/// 可直接塞進微核心 Fastpath IPC 的 8 個 64-bit 暫存器中傳遞！
#[repr(C, align(64))]
#[derive(Clone, Copy, Debug, Default)]
pub struct TensorSlotDesc {
    pub slot_id: u32,        // 槽位編號
    pub dtype: u16,          // 資料型別 (0=U8, 1=INT8, 2=FP16, 3=BF16, 4=FP32)
    pub ndim: u16,           // 張量維度數 (1~4)
    pub byte_len: usize,     // 實際有效資料長度 (Bytes)
    pub data_offset: usize,  // 相對於共享記憶體基底的實體連續偏移量 (供 NPU DMA 直讀)
    pub shape: [u32; 4],     // 維度大小 [N, C, H, W]
    pub timestamp_ns: u64,   // 感測器採集硬體時間戳 (供 Deadline 排程仲裁)
    pub flags: u64,          // 旗標 (例如: 1 = 需觸發 SCXML EV_TENSOR_READY)
}

/// 獨立快取行對齊的原子游標，徹底消除多核 CPU 之間的「偽共享 (False Sharing)」
#[repr(C, align(64))]
pub struct CachePaddedAtomicU64 {
    pub value: AtomicU64,
}

/// 位於跨行程共享記憶體最前端的無鎖環形佇列控制區（SPSC: 單生產者對單消費者）
#[repr(C, align(64))]
pub struct TensorRingHeader {
    pub magic: u32,
    pub capacity: u32,       // 必須為 2 的冪次方 (例如 8, 16, 32)，可用位元遮罩取代除法
    pub slot_stride: usize,  // 每個資料緩衝區槽位的固定步長 (例如 4MB)
    pub arena_offset: usize, // 資料區相對於 Header 起始位址的偏移量
    _pad0: [u8; 40],

    /// 生產者寫入進度（僅 Producer 寫入，Consumer 唯讀）
    pub head: CachePaddedAtomicU64,

    /// 消費者釋放進度（僅 Consumer 寫入，Producer 唯讀）
    pub tail: CachePaddedAtomicU64,
}

/// 跨行程零拷貝張量環形佇列操作句柄
pub struct ZeroCopyTensorRing<'a> {
    header: &'a mut TensorRingHeader,
    descs: &'a mut [TensorSlotDesc],
    arena_base: *mut u8,
}

impl<'a> ZeroCopyTensorRing<'a> {
    /// 初始化一塊全新的共享記憶體作為 Tensor Ring（由 z-tensor-pool 服務在開機時呼叫一次）
    ///
    /// # Safety
    /// `shm_base` 必須指向已映射且實體連續的共享記憶體，且大小足以容納標頭與所有槽位。
    pub unsafe fn init_in_place(
        shm_base: *mut u8,
        capacity: u32,
        slot_stride: usize,
    ) -> Result<Self, &'static str> {
        if !capacity.is_power_of_two() || capacity == 0 {
            return Err("Capacity 必須為 2 的冪次方");
        }

        let header_size = core::mem::size_of::<TensorRingHeader>();
        let descs_size = (capacity as usize) * core::mem::size_of::<TensorSlotDesc>();
        // 將資料區起始位址對齊到 4KB 頁面邊界，方便 NPU 硬體 DMA 直接存取
        let raw_arena_off = header_size + descs_size;
        let arena_offset = (raw_arena_off + 4095) & !4095;

        let header = &mut *(shm_base as *mut TensorRingHeader);
        header.magic = RING_MAGIC;
        header.capacity = capacity;
        header.slot_stride = slot_stride;
        header.arena_offset = arena_offset;
        header.head.value = AtomicU64::new(0);
        header.tail.value = AtomicU64::new(0);

        let descs_ptr = shm_base.add(header_size) as *mut TensorSlotDesc;
        let descs = core::slice::from_raw_parts_mut(descs_ptr, capacity as usize);
        for (i, desc) in descs.iter_mut().enumerate() {
            *desc = TensorSlotDesc {
                slot_id: i as u32,
                data_offset: arena_offset + i * slot_stride,
                ..Default::default()
            };
        }

        Ok(Self {
            header,
            descs,
            arena_base: shm_base.add(arena_offset),
        })
    }

    /// 掛載已初始化的共享記憶體（由 z-hald 生產者或 z-npud 消費者在啟動時呼叫）
    ///
    /// # Safety
    /// `shm_base` 必須已由 `init_in_place` 初始化並映射進當前行程頁表。
    pub unsafe fn attach(shm_base: *mut u8) -> Result<Self, &'static str> {
        let header = &mut *(shm_base as *mut TensorRingHeader);
        if header.magic != RING_MAGIC {
            return Err("無效的 TensorRing Magic Number");
        }

        let header_size = core::mem::size_of::<TensorRingHeader>();
        let descs_ptr = shm_base.add(header_size) as *mut TensorSlotDesc;
        let descs = core::slice::from_raw_parts_mut(descs_ptr, header.capacity as usize);

        Ok(Self {
            header,
            descs,
            arena_base: shm_base.add(header.arena_offset),
        })
    }

    /// 【生產者步驟 1】取得下一個空閒槽位的「零拷貝可寫入切片」
    /// 若佇列已滿（消費者來不及消化），回傳 None（不阻塞即時感測器！）
    pub fn try_acquire_write_slot(&mut self) -> Option<(&mut TensorSlotDesc, &mut [u8])> {
        let cap = self.header.capacity as u64;
        let head = self.header.head.value.load(Ordering::Relaxed);
        let tail = self.header.tail.value.load(Ordering::Acquire);

        if head.wrapping_sub(tail) >= cap {
            return None; // 環形佇列已滿
        }

        let idx = (head & (cap - 1)) as usize;
        let stride = self.header.slot_stride;
        let buf = unsafe {
            core::slice::from_raw_parts_mut(self.arena_base.add(idx * stride), stride)
        };

        Some((&mut self.descs[idx], buf))
    }

    /// 【生產者步驟 2】寫入完成後提交發布，並回傳已提交的槽位編號（供發送 Fastpath IPC 喚醒）
    pub fn commit_write_slot(&mut self) -> u32 {
        let cap = self.header.capacity as u64;
        let head = self.header.head.value.load(Ordering::Relaxed);
        let committed_idx = (head & (cap - 1)) as u32;

        // Release 記憶體屏障：保證張量資料與描述符在 head 更新前對其他 CPU 核心完全可見
        self.header.head.value.store(head.wrapping_add(1), Ordering::Release);
        committed_idx
    }

    /// 【消費者步驟 1】零拷貝讀取下一個就緒張量（不需任何 memcpy，直接回傳共享記憶體唯讀視圖）
    pub fn try_peek_read_slot(&self) -> Option<(&TensorSlotDesc, &[u8])> {
        let cap = self.header.capacity as u64;
        let tail = self.header.tail.value.load(Ordering::Relaxed);
        let head = self.header.head.value.load(Ordering::Acquire);

        if head == tail {
            return None; // 目前無新張量
        }

        let idx = (tail & (cap - 1)) as usize;
        let desc = &self.descs[idx];
        let valid_len = desc.byte_len.min(self.header.slot_stride);
        let buf = unsafe {
            core::slice::from_raw_parts(self.arena_base.add(idx * self.header.slot_stride), valid_len)
        };

        Some((desc, buf))
    }

    /// 【消費者步驟 2】NPU 推論完畢後歸還槽位，讓生產者可重複利用該實體頁框
    pub fn release_read_slot(&mut self) {
        let tail = self.header.tail.value.load(Ordering::Relaxed);
        self.header.tail.value.store(tail.wrapping_add(1), Ordering::Release);
    }
}
