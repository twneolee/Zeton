/// 擴充後的統一零拷貝緩衝區用途（涵蓋 2D 畫面、3D 渲染與 AI 張量）
#[repr(u16)]
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum BufferKind {
    AiTensor = 0,          // NPU 推論用多維張量 (INT8 / FP16 / FP32)
    DisplaySurface2D = 1,  // 2D 螢幕像素畫布 (BGRA8888)
    RenderTarget3D = 2,    // 3D GPU 顏色輸出緩衝區 (Color Attachment / Swapchain)
    DepthStencil3D = 3,    // 3D 深度與模板緩衝區 (Z-Buffer: D24S8 / D32F)
    VertexOrPoint3D = 4,   // 3D 頂點陣列 (VBO) 或 LiDAR / 3D Gaussian 點雲資料
}
