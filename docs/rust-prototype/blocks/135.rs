#![no_std]

/// 1. INT8 對稱量化矩陣向量乘法 (Quantized MatMul: y = W_int8 * x_int8 * scale)
///    - `weights`: 量化權重矩陣 [out_dim * in_dim] (可直接指向 Flash XIP 唯讀區)
///    - `input`: 量化輸入特徵向量 [in_dim] (直接來自 z-tensor-pool 共享記憶體)
///    - `scale`: 權重與輸入的聯合反量化縮放因子 (定點數 Q16.16 格式: 1.0 = 65536)
///    - `output`: 輸出潛在特徵向量 [out_dim] (直接寫入 z-tensor-pool 輸出槽位)
pub fn q8_matmul_q16(
    weights: &[i8],
    input: &[i8],
    scale_q16: i32,
    output: &mut [i8],
) {
    let in_dim = input.len();
    let out_dim = output.len();
    debug_assert!(weights.len() >= out_dim * in_dim);

    for row in 0..out_dim {
        let w_row = &weights[row * in_dim..(row + 1) * in_dim];
        let mut acc: i32 = 0;

        // 4 路迴圈展開 (Loop Unrolling) 提升現代 CPU 管線與 SIMD 自動向量化效率
        let chunks = in_dim / 4;
        let mut i = 0;
        for _ in 0..chunks {
            acc += (w_row[i] as i32) * (input[i] as i32)
                 + (w_row[i + 1] as i32) * (input[i + 1] as i32)
                 + (w_row[i + 2] as i32) * (input[i + 2] as i32)
                 + (w_row[i + 3] as i32) * (input[i + 3] as i32);
            i += 4;
        }
        while i < in_dim {
            acc += (w_row[i] as i32) * (input[i] as i32);
            i += 1;
        }

        // Q16.16 定點數反量化與飽和截斷 (Clamp to [-128, 127])
        let scaled = ((acc as i64 * scale_q16 as i64) >> 16) as i32;
        output[row] = scaled.clamp(-128, 127) as i8;
    }
}

/// 2. 整數快速平方根 (Newton-Raphson 迭代法，完全免除浮點單元依賴)
#[inline]
pub fn isqrt_u64(n: u64) -> u64 {
    if n < 2 {
        return n;
    }
    let mut x = n;
    let mut y = (x + 1) >> 1;
    while y < x {
        x = y;
        y = (x + n / x) >> 1;
    }
    x
}

/// 3. 純整數 RMSNorm 均方根層歸一化 (現代 LLM / JEPA 核心標準組件)
pub fn rms_norm_i8(x: &mut [i8], gain_q16: &[i32]) {
    let n = x.len() as u64;
    if n == 0 {
        return;
    }

    let mut sum_sq: u64 = 0;
    for &v in x.iter() {
        let vi = v as i64;
        sum_sq += (vi * vi) as u64;
    }

    let mean_sq = (sum_sq / n).max(1);
    let rms = isqrt_u64(mean_sq).max(1) as i64;

    for (i, v) in x.iter_mut().enumerate() {
        let g = gain_q16.get(i).copied().unwrap_or(65536) as i64;
        let normed = ((*v as i64 * g) / rms) >> 16;
        *v = normed.clamp(-128, 127) as i8;
    }
}

/// 4. 原地 ReLU 激活函數 (極速非線性過濾)
#[inline]
pub fn relu_inplace_i8(x: &mut [i8]) {
    for v in x.iter_mut() {
        if *v < 0 {
            *v = 0;
        }
    }
}

/// 5. 雙層輕量感知決策神經網路 (TinyMLP / JEPA Predictor Head)
///    直接將感測器特徵張量映射為語意動作潛在向量，零動態記憶體配置！
pub struct TinyEdgeModel<'a> {
    pub w1: &'a [i8],       // [hidden_dim * in_dim]
    pub w2: &'a [i8],       // [out_dim * hidden_dim]
    pub scale1_q16: i32,
    pub scale2_q16: i32,
}

impl<'a> TinyEdgeModel<'a> {
    /// 執行前向推論 (Forward Pass)
    /// `scratch_hidden` 為呼叫端提供的固定大小堆疊緩衝區 [hidden_dim]
    pub fn forward(
        &self,
        input: &[i8],
        scratch_hidden: &mut [i8],
        output: &mut [i8],
    ) {
        // Layer 1: 線性投影 + ReLU
        q8_matmul_q16(self.w1, input, self.scale1_q16, scratch_hidden);
        relu_inplace_i8(scratch_hidden);

        // Layer 2: 輸出潛在特徵向量 (Latent Embedding)
        q8_matmul_q16(self.w2, scratch_hidden, self.scale2_q16, output);
    }
}
