#![no_std]

pub fn q8_matmul_q16(weights: &[i8], input: &[i8], scale_q16: i32, output: &mut [i8]) {
    let in_dim = input.len();
    for (row, out_val) in output.iter_mut().enumerate() {
        let w_row = &weights[row * in_dim..(row + 1) * in_dim];
        let mut acc: i32 = 0;
        for i in 0..in_dim { acc += (w_row[i] as i32) * (input[i] as i32); }
        *out_val = (((acc as i64 * scale_q16 as i64) >> 16) as i32).clamp(-128, 127) as i8;
    }
}

#[inline]
pub fn relu_inplace_i8(x: &mut [i8]) {
    for v in x.iter_mut() { if *v < 0 { *v = 0; } }
}

pub struct TinyEdgeModel<'a> {
    pub w1: &'a [i8],
    pub w2: &'a [i8],
    pub scale1_q16: i32,
    pub scale2_q16: i32,
}

impl<'a> TinyEdgeModel<'a> {
    pub fn forward(&self, input: &[i8], scratch_hidden: &mut [i8], output: &mut [i8]) {
        q8_matmul_q16(self.w1, input, self.scale1_q16, scratch_hidden);
        relu_inplace_i8(scratch_hidden);
        q8_matmul_q16(self.w2, scratch_hidden, self.scale2_q16, output);
    }
}
