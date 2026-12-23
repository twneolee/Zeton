use zeron_tiny_infer::TinyEdgeModel;

// 範例：內建於 Flash XIP 唯讀區的 INT8 量化模型權重 (In=4, Hidden=4, Out=2)
static MODEL_W1: [i8; 16] = [
     64,  32, -16,   8,
    -32,  64,  16,  -8,
     16,  16,  64,  32,
    -64, -32,  16,  64,
];
static MODEL_W2: [i8; 8] = [
     48, -32,  64, -16, // 維度 0：安全通路信心分數
    -48,  64, -32,  64, // 維度 1：障礙物風險分數
];

static EDGE_MODEL: TinyEdgeModel = TinyEdgeModel {
    w1: &MODEL_W1,
    w2: &MODEL_W2,
    scale1_q16: 1024, // 縮放因子 1/64
    scale2_q16: 1024,
};

/// 在 z-npud 的 SCXML <state id="Inferencing"> 中執行真實量化推論！
pub fn run_real_quantized_inference(in_bytes: &[u8], out_bytes: &mut [u8]) {
    // 1. 將輸入槽位的原始位元組零拷貝轉換為 &[i8] 張量視圖
    let in_i8 = unsafe {
        core::slice::from_raw_parts(in_bytes.as_ptr() as *const i8, 4.min(in_bytes.len()))
    };
    let out_i8 = unsafe {
        core::slice::from_raw_parts_mut(out_bytes.as_mut_ptr() as *mut i8, 2.min(out_bytes.len()))
    };

    // 2. 在 CPU 堆疊上分配極小的隱藏層緩衝區 (零堆積分配)
    let mut hidden_buf = [0i8; 4];

    // 3. 執行 INT8 量化神經網路前向推論！
    EDGE_MODEL.forward(in_i8, &mut hidden_buf, out_i8);
}
