/// 共享槽位資料類型標籤
#[repr(u16)]
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum BufferKind {
    AiTensor = 0,       // NPU / CPU 推論用多維張量 (INT8 / FP16 / FP32)
    DisplaySurface = 1, // 螢幕顯示用 2D 像素畫布 (BGRA8888 / RGB565)
    TelemetryLog = 2,   // z-debugd / SCXML 狀態遙測快照
}

/// 擴充後的統一零拷貝描述符（依然精確對齊 64 Bytes = 1 Cache Line！）
#[repr(C, align(64))]
#[derive(Clone, Copy, Debug, Default)]
pub struct UnifiedBufferDesc {
    pub slot_id: u32,        // 槽位編號
    pub kind: u16,           // BufferKind (0=AiTensor, 1=DisplaySurface, 2=Telemetry)
    pub format: u16,         // 像素格式 (如 BGRA8888) 或張量精度 (INT8/FP16)
    pub byte_len: usize,     // 總位元組長度
    pub data_offset: usize,  // 相對於共享記憶體基底的實體連續偏移量
    pub dim_0: u32,          // 張量 Batch 或 螢幕寬度 (Width)
    pub dim_1: u32,          // 張量 Channel 或 螢幕高度 (Height)
    pub dim_2: u32,          // 張量 Height 或 螢幕每行步長 (Pitch/Stride)
    pub dim_3: u32,          // 張量 Width 或 髒矩形更新區域 (Dirty Rect)
    pub timestamp_ns: u64,   // 硬體時間戳
    pub producer_id: u32,    // 來源服務 ID (例如 z-init, z-hald, z-npud)
    pub flags: u32,          // 旗標 (例如: 1 = 立即觸發螢幕翻頁 VSync)
}
