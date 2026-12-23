#![no_std]
#![no_main]
use core::panic::PanicInfo;
include!(concat!(env!("OUT_DIR"), "/scxml_gen.rs"));
static BUILTIN_SCBIN: &[u8] = include_bytes!(concat!(env!("OUT_DIR"), "/service.scbin"));

pub struct ActdCtx {
    pub pwm_duty: u32,
}
impl ScxmlActions for ActdCtx {
    fn on_arm_watchdog(&mut self) {}
    fn on_execute_actuation(&mut self) {
        self.pwm_duty = 120;
    }
}

#[no_mangle]
pub extern "C" fn _start() -> ! {
    let _ = BUILTIN_SCBIN.len();
    loop {
        unsafe {
            core::arch::asm!("pause");
        }
    }
}

#[panic_handler]
fn panic(_info: &PanicInfo) -> ! {
    loop {
        unsafe {
            core::arch::asm!("pause");
        }
    }
}
