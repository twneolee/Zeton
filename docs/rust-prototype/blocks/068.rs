#![no_std]

use core::ptr::write_volatile;

/// 精簡 8x8 ASCII 點陣字型表（涵蓋常用英數字與符號，完整版可擴充至 95 個可印字元）
const FONT_8X8_BASIC: [[u8; 8]; 128] = {
    let mut table = [[0u8; 8]; 128];
    // 範例字形：'[' , ']' , 'O' , 'K' , 'Z' , 'e' , 'r' , 'o' , 'N' (實務上可填入完整 8x8 點陣表)
    table[b'O' as usize] = [0x3C, 0x66, 0x66, 0x66, 0x66, 0x66, 0x3C, 0x00];
    table[b'K' as usize] = [0x66, 0x6C, 0x78, 0x70, 0x78, 0x6C, 0x66, 0x00];
    table[b'Z' as usize] = [0x7E, 0x06, 0x0C, 0x18, 0x30, 0x60, 0x7E, 0x00];
    table[b'N' as usize] = [0x66, 0x76, 0x7E, 0x7E, 0x6E, 0x66, 0x66, 0x00];
    table[b'[' as usize] = [0x3C, 0x30, 0x30, 0x30, 0x30, 0x30, 0x3C, 0x00];
    table[b']' as usize] = [0x3C, 0x0C, 0x0C, 0x0C, 0x0C, 0x0C, 0x3C, 0x00];
    table[b'-' as usize] = [0x00, 0x00, 0x00, 0x7E, 0x00, 0x00, 0x00, 0x00];
    table
};

/// 常用 UI 配色 (32-bit 0x00RRGGBB)
pub mod color {
    pub const BG_DARK: u32     = 0x000F_172A; // 深藍灰背景
    pub const PANEL_BG: u32    = 0x001E_293B; // 卡片底色
    pub const ACCENT_CYAN: u32 = 0x0038_BDF8; // 科技青標題
    pub const OK_GREEN: u32    = 0x0022_C55E; // 服務正常綠燈
    pub const WARN_AMBER: u32  = 0x00F5_9E0B; // 狀態切換/載入中黃燈
    pub const ERR_RED: u32     = 0x00EF_4444; // 異常/斷點暫停紅燈
    pub const TEXT_WHITE: u32  = 0x00F8_FAFC;
}

pub struct BootScreenConsole {
    fb_ptr: *mut u32,
    width: usize,
    height: usize,
    stride_pixels: usize,
}

impl BootScreenConsole {
    /// # Safety
    /// `vaddr` 必須是由微核心映射給 z-init 的有效 Framebuffer 虛擬位址
    pub unsafe fn new(vaddr: usize, width: u32, height: u32, pitch: u32) -> Self {
        Self {
            fb_ptr: vaddr as *mut u32,
            width: width as usize,
            height: height as usize,
            stride_pixels: (pitch as usize) / 4,
        }
    }

    /// 繪製實心矩形（用於清空背景、畫狀態卡片與開機進度條）
    pub fn fill_rect(&mut self, x: usize, y: usize, w: usize, h: usize, rgb: u32) {
        let max_x = (x + w).min(self.width);
        let max_y = (y + h).min(self.height);
        for py in y..max_y {
            let row_offset = py * self.stride_pixels;
            for px in x..max_x {
                unsafe {
                    write_volatile(self.fb_ptr.add(row_offset + px), rgb);
                }
            }
        }
    }

    /// 繪製單一 8x8 字元（支援 2 倍放大讓高解析度螢幕更清晰）
    pub fn draw_char(&mut self, x: usize, y: usize, ch: u8, fg: u32, bg: u32, scale: usize) {
        let glyph = FONT_8X8_BASIC[(ch & 0x7F) as usize];
        for (row, &bits) in glyph.iter().enumerate() {
            for col in 0..8 {
                let pixel_color = if (bits & (0x80 >> col)) != 0 { fg } else { bg };
                self.fill_rect(
                    x + col * scale,
                    y + row * scale,
                    scale,
                    scale,
                    pixel_color,
                );
            }
        }
    }

    /// 在指定座標印出字串
    pub fn draw_str(&mut self, mut x: usize, y: usize, text: &str, fg: u32, bg: u32, scale: usize) {
        for b in text.bytes() {
            if x + 8 * scale >= self.width {
                break;
            }
            self.draw_char(x, y, b, fg, bg, scale);
            x += 8 * scale;
        }
    }

    /// 初始化 ZeroN OS 開機視覺化看板
    pub fn init_dashboard(&mut self) {
        // 1. 填滿深色背景
        self.fill_rect(0, 0, self.width, self.height, color::BG_DARK);
        // 2. 畫出頂部標題列與進度條外框
        self.fill_rect(24, 20, self.width - 48, 56, color::PANEL_BG);
        self.draw_str(40, 38, "ZERON OS", color::ACCENT_CYAN, color::PANEL_BG, 2);
        // 進度條底槽
        self.fill_rect(24, 90, self.width - 48, 14, color::PANEL_BG);
    }

    /// 更新開機進度條 (0 ~ 100%)
    pub fn set_boot_progress(&mut self, percent: usize) {
        let bar_max = self.width - 48;
        let fill_w = (bar_max * percent.min(100)) / 100;
        self.fill_rect(24, 90, fill_w, 14, color::ACCENT_CYAN);
    }

    /// 更新單一服務的即時狀態列（每個服務佔用一列固定高度，可隨時局部刷新！）
    pub fn update_service_row(
        &mut self,
        row_index: usize,
        status_color: u32,
        service_name: &str,
        scxml_state_text: &str,
    ) {
        let y = 124 + row_index * 44;
        // 1. 繪製該服務的狀態卡片背景
        self.fill_rect(24, y, self.width - 48, 36, color::PANEL_BG);
        // 2. 左側狀態指示燈色塊 (綠=正常, 黃=切換中, 紅=斷點暫停/錯誤)
        self.fill_rect(32, y + 8, 12, 20, status_color);
        // 3. 印出服務名稱與它目前所在的 SCXML State
        self.draw_str(56, y + 10, service_name, color::TEXT_WHITE, color::PANEL_BG, 2);
        self.draw_str(320, y + 10, scxml_state_text, status_color, color::PANEL_BG, 2);
    }
}
