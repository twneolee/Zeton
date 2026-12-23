#[repr(C)]
#[derive(Clone, Copy)]
pub struct FramebufferInfo {
    pub vaddr: usize,   // 微核心已為 z-init 映射好的虛擬位址
    pub width: u32,     // 螢幕寬度 (例如 1024)
    pub height: u32,    // 螢幕高度 (例如 768)
    pub pitch: u32,     // 每行位元組數 (Bytes per scanline)
    pub bpp: u8,        // 每像素位元數 (通常為 32-bit ARGB/BGRA)
}
