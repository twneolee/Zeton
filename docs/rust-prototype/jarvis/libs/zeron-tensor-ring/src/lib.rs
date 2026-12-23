#![no_std]
use core::sync::atomic::{AtomicU64, Ordering};

pub const RING_MAGIC: u32 = 0x5A54_504C;

#[repr(C, align(64))]
#[derive(Clone, Copy, Debug, Default)]
pub struct TensorSlotDesc {
    pub slot_id: u32,
    pub dtype: u16,
    pub ndim: u16,
    pub byte_len: usize,
    pub data_offset: usize,
    pub shape: [u32; 4],
    pub timestamp_ns: u64,
    pub flags: u64,
}

#[repr(C, align(64))]
pub struct CachePaddedAtomicU64 {
    pub value: AtomicU64,
}

#[repr(C, align(64))]
pub struct TensorRingHeader {
    pub magic: u32,
    pub capacity: u32,
    pub slot_stride: usize,
    pub arena_offset: usize,
    _pad0: [u8; 40],
    pub head: CachePaddedAtomicU64,
    pub tail: CachePaddedAtomicU64,
}

pub struct ZeroCopyTensorRing<'a> {
    header: &'a mut TensorRingHeader,
    descs: &'a mut [TensorSlotDesc],
    arena_base: *mut u8,
}

impl<'a> ZeroCopyTensorRing<'a> {
    pub unsafe fn init_in_place(
        shm_base: *mut u8,
        capacity: u32,
        slot_stride: usize,
    ) -> Result<Self, &'static str> {
        if !capacity.is_power_of_two() || capacity == 0 {
            return Err("Capacity must be power of two");
        }
        let header_size = core::mem::size_of::<TensorRingHeader>();
        let descs_size = (capacity as usize) * core::mem::size_of::<TensorSlotDesc>();
        let arena_offset = (header_size + descs_size + 4095) & !4095;

        let header = &mut *(shm_base as *mut TensorRingHeader);
        header.magic = RING_MAGIC;
        header.capacity = capacity;
        header.slot_stride = slot_stride;
        header.arena_offset = arena_offset;
        header.head.value = AtomicU64::new(0);
        header.tail.value = AtomicU64::new(0);

        let descs = core::slice::from_raw_parts_mut(
            shm_base.add(header_size) as *mut TensorSlotDesc,
            capacity as usize,
        );
        for (i, d) in descs.iter_mut().enumerate() {
            *d = TensorSlotDesc {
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

    pub fn try_acquire_write_slot(&mut self) -> Option<(&mut TensorSlotDesc, &mut [u8])> {
        let cap = self.header.capacity as u64;
        let head = self.header.head.value.load(Ordering::Relaxed);
        let tail = self.header.tail.value.load(Ordering::Acquire);
        if head.wrapping_sub(tail) >= cap {
            return None;
        }
        let idx = (head & (cap - 1)) as usize;
        let stride = self.header.slot_stride;
        let buf =
            unsafe { core::slice::from_raw_parts_mut(self.arena_base.add(idx * stride), stride) };
        Some((&mut self.descs[idx], buf))
    }

    pub fn commit_write_slot(&mut self) -> u32 {
        let cap = self.header.capacity as u64;
        let head = self.header.head.value.load(Ordering::Relaxed);
        let idx = (head & (cap - 1)) as u32;

        self.header
            .head
            .value
            .store(head.wrapping_add(1), Ordering::Release);
        idx
    }

    pub fn try_peek_read_slot(&self) -> Option<(&TensorSlotDesc, &[u8])> {
        let cap = self.header.capacity as u64;
        let tail = self.header.tail.value.load(Ordering::Relaxed);
        let head = self.header.head.value.load(Ordering::Acquire);
        if head == tail {
            return None;
        }
        let idx = (tail & (cap - 1)) as usize;
        let desc = &self.descs[idx];
        let buf = unsafe {
            core::slice::from_raw_parts(
                self.arena_base.add(idx * self.header.slot_stride),
                desc.byte_len.min(self.header.slot_stride),
            )
        };
        Some((desc, buf))
    }

    pub fn release_read_slot(&mut self) {
        let tail = self.header.tail.value.load(Ordering::Relaxed);

        self.header
            .tail
            .value
            .store(tail.wrapping_add(1), Ordering::Release);
    }
}
