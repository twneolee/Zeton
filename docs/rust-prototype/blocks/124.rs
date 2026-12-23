use std::sync::atomic::{AtomicU64, AtomicU8, Ordering};
use std::time::Instant;

// ============================================================================
// 1. 零拷貝無鎖環形佇列 (對齊 libs/zeron-tensor-ring 核心邏輯)
// ============================================================================
const RING_MAGIC: u32 = 0x5A54_504C; // "ZTPL"

#[repr(C, align(64))]
#[derive(Clone, Copy, Debug, Default)]
struct TensorSlotDesc {
    slot_id: u32,
    dtype: u16,
    ndim: u16,
    byte_len: usize,
    data_offset: usize,
    shape: [u32; 4],
    timestamp_ns: u64,
    flags: u64,
}

#[repr(C, align(64))]
struct CachePaddedAtomicU64 {
    value: AtomicU64,
}

#[repr(C, align(64))]
struct TensorRingHeader {
    magic: u32,
    capacity: u32,
    slot_stride: usize,
    arena_offset: usize,
    _pad0: [u8; 40],
    head: CachePaddedAtomicU64,
    tail: CachePaddedAtomicU64,
}

struct ZeroCopyTensorRing<'a> {
    header: &'a mut TensorRingHeader,
    descs: &'a mut [TensorSlotDesc],
    arena_base: *mut u8,
}

impl<'a> ZeroCopyTensorRing<'a> {
    unsafe fn init_in_place(shm_base: *mut u8, capacity: u32, slot_stride: usize) -> Self {
        let header_size = std::mem::size_of::<TensorRingHeader>();
        let descs_size = (capacity as usize) * std::mem::size_of::<TensorSlotDesc>();
        let arena_offset = (header_size + descs_size + 4095) & !4095;

        let header = &mut *(shm_base as *mut TensorRingHeader);
        header.magic = RING_MAGIC;
        header.capacity = capacity;
        header.slot_stride = slot_stride;
        header.arena_offset = arena_offset;
        header.head.value = AtomicU64::new(0);
        header.tail.value = AtomicU64::new(0);

        let descs = std::slice::from_raw_parts_mut(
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

        Self {
            header,
            descs,
            arena_base: shm_base.add(arena_offset),
        }
    }

    fn try_acquire_write(&mut self) -> Option<(&mut TensorSlotDesc, &mut [u8])> {
        let cap = self.header.capacity as u64;
        let head = self.header.head.value.load(Ordering::Relaxed);
        let tail = self.header.tail.value.load(Ordering::Acquire);
        if head.wrapping_sub(tail) >= cap {
            return None;
        }
        let idx = (head & (cap - 1)) as usize;
        let stride = self.header.slot_stride;
        let buf = unsafe { std::slice::from_raw_parts_mut(self.arena_base.add(idx * stride), stride) };
        Some((&mut self.descs[idx], buf))
    }

    fn commit_write(&mut self) -> u32 {
        let cap = self.header.capacity as u64;
        let head = self.header.head.value.load(Ordering::Relaxed);
        let slot = (head & (cap - 1)) as u32;
        self.header.head.value.store(head.wrapping_add(1), Ordering::Release);
        slot
    }

    fn try_peek_read(&self) -> Option<(&TensorSlotDesc, &[u8])> {
        let cap = self.header.capacity as u64;
        let tail = self.header.tail.value.load(Ordering::Relaxed);
        let head = self.header.head.value.load(Ordering::Acquire);
        if head == tail {
            return None;
        }
        let idx = (tail & (cap - 1)) as usize;
        let desc = &self.descs[idx];
        let buf = unsafe {
            std::slice::from_raw_parts(
                self.arena_base.add(idx * self.header.slot_stride),
                desc.byte_len.min(self.header.slot_stride),
            )
        };
        Some((desc, buf))
    }

    fn release_read(&mut self) {
        let tail = self.header.tail.value.load(Ordering::Relaxed);
        self.header.tail.value.store(tail.wrapping_add(1), Ordering::Release);
    }
}

// ============================================================================
// 2. SCXML 雙模狀態機與語意斷點模擬器 (對齊 libs/zeron-scxml & z-debugd)
// ============================================================================
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
enum ScxmlPhase {
    OnEventReceive,
    OnExit,
    OnTransition,
    OnEntry,
}

struct DebugHook {
    break_on_state: Option<&'static str>,
    break_on_phase: Option<ScxmlPhase>,
    trap_logs: Vec<String>,
}

impl DebugHook {
    fn check(&mut self, service: &str, state: &str, phase: ScxmlPhase, event: &str, has_xml_brk: bool) {
        let dynamic_hit = self.break_on_state == Some(state) && self.break_on_phase == Some(phase);
        if has_xml_brk || dynamic_hit {
            let reason = if has_xml_brk { "<z:brk/> 標籤" } else { "z-debugd 動態斷點" };
            let msg = format!(
                "  [🔴 TRAP 命中 | {}] 服務='{}' | State='{}' | Phase={:?} | Event='{}'",
                reason, service, state, phase, event
            );
            println!("{}", msg);
            self.trap_logs.push(msg);
        }
    }
}

// ============================================================================
// 3. 端到端閉環測試執行器 (HAL -> NPU -> Agent -> Actd)
// ============================================================================
fn run_pipeline_frame(
    frame_idx: u64,
    sensor_pixel_val: u8,
    hal_to_npu: &mut ZeroCopyTensorRing,
    npu_to_agent: &mut ZeroCopyTensorRing,
    dbg: &mut DebugHook,
) -> (String, i32) {
    // --- [階段 1: z-hald 採集感測器資料並零拷貝寫入共享記憶體] ---
    let (in_desc, in_buf) = hal_to_npu.try_acquire_write().expect("HAL->NPU 環形佇列不應已滿");
    in_desc.dtype = 0; // U8 影像感測資料
    in_desc.byte_len = 1024;
    in_desc.shape =;
    in_desc.timestamp_ns = frame_idx * 16_666_666; // 模擬 60 FPS 時間戳
    in_buf[0] = sensor_pixel_val;
    let in_slot = hal_to_npu.commit_write();
    let in_ptr = in_buf.as_ptr() as usize;

    // --- [階段 2: z-npud 狀態機流轉 (Idle -> Inferencing -> Publishing -> Idle)] ---
    dbg.check("z-npud", "Idle", ScxmlPhase::OnEventReceive, "EV_TENSOR_READY", false);
    dbg.check("z-npud", "Idle", ScxmlPhase::OnExit, "EV_TENSOR_READY", false);
    dbg.check("z-npud", "Inferencing", ScxmlPhase::OnTransition, "EV_TENSOR_READY", false);
    // npud.scxml 在 Inferencing 的 onEntry 內建了 <z:brk id="bp_npu_before_kick"/>
    dbg.check("z-npud", "Inferencing", ScxmlPhase::OnEntry, "EV_TENSOR_READY", true);

    let (peek_desc, peek_buf) = hal_to_npu.try_peek_read().expect("NPU 應立即看到已提交槽位");
    assert_eq!(peek_desc.slot_id, in_slot);
    // 驗證零拷貝：NPU 讀到的記憶體指標與 HAL 寫入時的實體/虛擬指標完全一致！
    assert_eq!(peek_buf.as_ptr() as usize, in_ptr, "必須為 100% 零拷貝同一記憶體位址！");

    // 模擬 NPU 推論：將感測特徵轉換為 Embedding 寫入輸出環
    let (out_desc, out_buf) = npu_to_agent.try_acquire_write().unwrap();
    out_desc.dtype = 2; // FP16 Embedding
    out_desc.byte_len = 64;
    out_buf[0] = if peek_buf[0] < 0x80 { 0x42 } else { 0xFF }; // 0x42=安全路徑, 0xFF=前方障礙物
    let out_slot = npu_to_agent.commit_write();
    hal_to_npu.release_read();

    dbg.check("z-npud", "Publishing", ScxmlPhase::OnEntry, "EV_NPU_IRQ_DONE", false);

    // --- [階段 3: z-agentd 狀態機決策與安全護欄 (Observing -> Reasoning -> Acting/SafeHold)] ---
    dbg.check("z-agentd", "Reasoning", ScxmlPhase::OnEntry, "EV_INFERENCE_DONE", false);
    let (emb_desc, emb_buf) = npu_to_agent.try_peek_read().unwrap();
    assert_eq!(emb_desc.slot_id, out_slot);

    let (agent_final_state, velocity_cmd) = if emb_buf[0] == 0x42 {
        dbg.check("z-agentd", "Acting", ScxmlPhase::OnEntry, "EV_ACTION_APPROVED", false);
        ("Acting".to_string(), 120)
    } else {
        dbg.check("z-agentd", "SafeHold", ScxmlPhase::OnEntry, "EV_SAFETY_VETO", false);
        ("SafeHold".to_string(), 0)
    };
    npu_to_agent.release_read();

    (agent_final_state, velocity_cmd)
}

fn main() {
    println!("=========================================================================");
    println!("  ZeroN OS — 端到端 AI 神經反射弧與 SCXML 語意除錯整合測試 (Host Sim)");
    println!("=========================================================================");

    // 1. 配置模擬的實體連續記憶體池 (CMA 1MB 空間，64-Byte 對齊)
    let mut cma_arena_1 = vec![0u8; 512 * 1024];
    let mut cma_arena_2 = vec![0u8; 512 * 1024];

    let mut hal_to_npu = unsafe { ZeroCopyTensorRing::init_in_place(cma_arena_1.as_mut_ptr(), 8, 4096) };
    let mut npu_to_agent = unsafe { ZeroCopyTensorRing::init_in_place(cma_arena_2.as_mut_ptr(), 8, 4096) };

    // 2. 初始化 z-debugd 語意除錯器（額外在 z-agentd 的 SafeHold::onEntry 設下動態斷點）
    let mut dbg = DebugHook {
        break_on_state: Some("SafeHold"),
        break_on_phase: Some(ScxmlPhase::OnEntry),
        trap_logs: Vec::new(),
    };

    let start_time = Instant::now();

    // --- 測試案例 1：正常巡航場景 (感測值 0x20 -> NPU 特徵 0x42 -> Agent 批准移動) ---
    println!("\n▶ [測試案例 1] 正常感測輸入 (0x20) ➔ 預期進入 Acting 並輸出速度 120 cm/s");
    let (st1, vel1) = run_pipeline_frame(1, 0x20, &mut hal_to_npu, &mut npu_to_agent, &mut dbg);
    assert_eq!(st1, "Acting");
    assert_eq!(vel1, 120);
    println!("  [結果] z-agentd 最終狀態='{}' | z-actd 收到指令: velocity={} cm/s (PASS)", st1, vel1);

    // --- 測試案例 2：突發障礙物場景 (感測值 0xE5 -> NPU 特徵 0xFF -> 安全護欄否決 -> 觸發動態斷點) ---
    println!("\n▶ [測試案例 2] 危險障礙物輸入 (0xE5) ➔ 預期安全護欄否決並觸發 SafeHold 動態斷點");
    let (st2, vel2) = run_pipeline_frame(2, 0xE5, &mut hal_to_npu, &mut npu_to_agent, &mut dbg);
    assert_eq!(st2, "SafeHold");
    assert_eq!(vel2, 0);
    println!("  [結果] z-agentd 最終狀態='{}' | z-actd 緊急煞車: velocity={} cm/s (PASS)", st2, vel2);

    // --- 測試案例 3：連續 10,000 幀零拷貝高吞吐壓力測試 (關閉斷點日誌) ---
    dbg.break_on_state = None;
    let bench_start = Instant::now();
    // 僅測試純吞吐，清空斷點列表以模擬 Release 模式
    struct SilentHook;
    let total_frames = 10_000u64;
    for f in 0..total_frames {
        let (d, b) = hal_to_npu.try_acquire_write().unwrap();
        d.byte_len = 64;
        b[0] = (f & 0x7F) as u8;
        hal_to_npu.commit_write();
        let _ = hal_to_npu.try_peek_read().unwrap();
        hal_to_npu.release_read();
    }
    let bench_elapsed = bench_start.elapsed();
