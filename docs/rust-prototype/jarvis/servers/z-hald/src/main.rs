#![no_std]
#![no_main]
use core::panic::PanicInfo;
use zeron_syscall::sys_ipc_send;
include!(concat!(env!("OUT_DIR"), "/scxml_gen.rs"));
static BUILTIN_SCBIN: &[u8] = include_bytes!(concat!(env!("OUT_DIR"), "/service.scbin"));

pub struct HalCtx {
    pub npud_cap: usize,
    pub slot: u32,
}
impl ScxmlActions for HalCtx {
    fn on_init_sensors(&mut self) {}
    fn on_start_dma_capture(&mut self) {
        self.slot = 0;
    }
    fn on_commit_and_notify(&mut self) {
        unsafe {
            let _ = sys_ipc_send(self.npud_cap, &[self.slot as usize, 0, 0, 0, 0, 0, 0]);
        }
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
