#![no_std]
#![no_main]

use core::panic::PanicInfo;
use core::ptr::write_volatile;

include!(concat!(env!("OUT_DIR"), "/scxml_gen.rs"));
static BUILTIN_SCBIN: &[u8] = include_bytes!(concat!(env!("OUT_DIR"), "/actd.scbin"));

/// 物理硬體安全邊界常數（絕不可被上層 AI Agent 覆寫）
const MAX_SAFE_VELOCITY_CMS: i32 = 250; // 最大允許速度上限: 250 cm/s
const MAX_STEERING_DEG: i32 = 35;       // 最大允許轉向角: ±35 度
const EXPECTED_HEARTBEAT_MAGIC: usize = 0xCAFE_BABE;

#[derive(Clone, Copy, Default)]
pub struct ActuationCommand {
    pub cmd_type: usize, // 0 = STOP, 1 = MOVE
    pub velocity: i32,
    pub steering: i32,
    pub heartbeat_token: usize,
}

pub struct ActdServiceCtx {
    pub pwm_mmio_base: usize,      // 僅授權存取馬達 PWM / CAN 控制器暫存器
    pub watchdog_mmio_base: usize, // 硬體看門狗暫存器
    pub incoming_cmd: ActuationCommand,
    pub is_failsafe_locked: bool,
    pub pending_event: Option<u16>,
}

impl ScxmlActions for ActdServiceCtx {
    fn on_arm_watchdog(&mut self) {
        // 刷新硬體看門狗倒數計時器（若 50ms 內無有效心跳則硬體自動斷電煞車）
        if self.watchdog_mmio_base != 0 {
            unsafe {
                write_volatile(self.watchdog_mmio_base as *mut u32, 0x1ACCE551);
            }
        }
    }

    fn on_execute_actuation(&mut self) {
        let cmd = self.incoming_cmd;

        // 1. 驗證來自 z-agentd 的安全心跳簽章
        if cmd.heartbeat_token != EXPECTED_HEARTBEAT_MAGIC {
            self.pending_event = Some(event_id::EV_OUT_OF_BOUNDS);
            return;
        }

        // 2. 物理安全護欄：檢查 AI 是否產生超出物理極限的幻覺控制指令
        if cmd.velocity.abs() > MAX_SAFE_VELOCITY_CMS || cmd.steering.abs() > MAX_STEERING_DEG {
            self.pending_event = Some(event_id::EV_OUT_OF_BOUNDS);
            return;
        }

        // 3. 安全通過！將佔空比寫入實體馬達 PWM MMIO 暫存器
        let pwm_duty = if cmd.cmd_type == 0 { 0 } else { cmd.velocity as u32 };
        if self.pwm_mmio_base != 0 {
            unsafe {
                write_volatile((self.pwm_mmio_base + 0x00) as *mut u32, pwm_duty);
                write_volatile((self.pwm_mmio_base + 0x04) as *mut i32, cmd.steering);
            }
        }

        self.pending_event = Some(event_id::EV_CMD_APPLIED);
    }

    fn on_enter_failsafe(&mut self) {
        // 立即將所有致動器輸出歸零並鎖定安全煞車！
        self.is_failsafe_locked = true;
        if self.pwm_mmio_base != 0 {
            unsafe {
                write_volatile((self.pwm_mmio_base + 0x00) as *mut u32, 0);
                write_volatile((self.pwm_mmio_base + 0x04) as *mut i32, 0);
            }
        }
    }
}

#[panic_handler]
fn panic(_info: &PanicInfo) -> ! {
    loop {
        unsafe { core::arch::asm!("pause"); }
    }
}
