#![no_std]

use crate::fb_console::BootScreenConsole;

/// 256 步定點數正弦表 (比例縮放 256: sin(theta) * 256)
const SIN_LUT: [i32; 64] = [
    0, 25, 50, 74, 98, 121, 142, 162, 180, 197, 212, 225, 236, 244, 250, 254,
    256, 254, 250, 244, 236, 225, 212, 197, 180, 162, 142, 121, 98, 74, 50, 25,
    0, -25, -50, -74, -98, -121, -142, -162, -180, -197, -212, -225, -236, -244, -250, -254,
    -256, -254, -250, -244, -236, -225, -212, -197, -180, -162, -142, -121, -98, -74, -50, -25,
];

#[inline]
fn sin_fp(angle: usize) -> i32 {
    SIN_LUT[angle & 63]
}

#[inline]
fn cos_fp(angle: usize) -> i32 {
    SIN_LUT[(angle + 16) & 63]
}

/// 3D 立方體 8 個頂點座標
const CUBE_VERTS: [[i32; 3]; 8] = [
    [-60, -60, -60], [ 60, -60, -60], [ 60,  60, -60], [-60,  60, -60],
    [-60, -60,  60], [ 60, -60,  60], [ 60,  60,  60], [-60,  60,  60],
];

/// 立方體 12 條邊線連接索引
const CUBE_EDGES: [(usize, usize); 12] = [
    (0, 1), (1, 2), (2, 3), (3, 0), // 背面
    (4, 5), (5, 6), (6, 7), (7, 4), // 正面
    (0, 4), (1, 5), (2, 6), (3, 7), // 連接前後邊
];

/// 在指定畫面視口 (Viewport) 中渲染一幀 3D 旋轉線框立方體
pub fn render_3d_cube_frame(
    console: &mut BootScreenConsole,
    vp_x: usize,
    vp_y: usize,
    vp_w: usize,
    vp_h: usize,
    angle: usize,
) {
    // 1. 清空右側 3D 視口背景 (深色底板)
    console.fill_rect(vp_x, vp_y, vp_w, vp_h, 0x000B_1120);
    console.draw_str(vp_x + 16, vp_y + 14, "z-tensor-pool [3D Viewport]", 0x0038_BDF8, 0x000B_1120, 1);

    let cx = (vp_x + vp_w / 2) as i32;
    let cy = (vp_y + vp_h / 2 + 12) as i32;

    let sin_a = sin_fp(angle);
    let cos_a = cos_fp(angle);
    let sin_b = sin_fp(angle / 2);
    let cos_b = cos_fp(angle / 2);

    // 2. 3D 旋轉矩陣變換 + 透視投影 (Perspective Projection)
    let mut projected = [(0i32, 0i32); 8];
    for (i, &[x, y, z]) in CUBE_VERTS.iter().enumerate() {
        // 繞 Y 軸旋轉
        let x1 = (x * cos_a - z * sin_a) >> 8;
        let z1 = (x * sin_a + z * cos_a) >> 8;
        // 繞 X 軸旋轉
        let y2 = (y * cos_b - z1 * sin_b) >> 8;
        let z2 = (y * sin_b + z1 * cos_b) >> 8;

        // 透視除法 (鏡頭距離 = 260)
        let depth = (z2 + 260).max(60);
        let sx = cx + (x1 * 240) / depth;
        let sy = cy + (y2 * 240) / depth;
        projected[i] = (sx, sy);
    }

    // 3. 繪製 12 條 3D 線框邊緣 (青色與亮綠漸層感)
    for (edge_idx, &(a, b)) in CUBE_EDGES.iter().enumerate() {
        let color = if edge_idx < 4 { 0x0002_84C7 } else if edge_idx < 8 { 0x0022_C55E } else { 0x0038_BDF8 };
        draw_line(console, projected[a].0, projected[a].1, projected[b].0, projected[b].1, color);
    }
}

/// Bresenham 整數直線光柵化演算法
fn draw_line(console: &mut BootScreenConsole, mut x0: i32, mut y0: i32, x1: i32, y1: i32, color: u32) {
    let dx = (x1 - x0).abs();
    let sx = if x0 < x1 { 1 } else { -1 };
    let dy = -(y1 - y0).abs();
    let sy = if y0 < y1 { 1 } else { -1 };
    let mut err = dx + dy;

    loop {
        if x0 >= 0 && y0 >= 0 {
            console.fill_rect(x0 as usize, y0 as usize, 2, 2, color);
        }
        if x0 == x1 && y0 == y1 {
            break;
        }
        let e2 = 2 * err;
        if e2 >= dy {
            err += dy;
            x0 += sx;
        }
        if e2 <= dx {
            err += dx;
            y0 += sy;
        }
    }
}
