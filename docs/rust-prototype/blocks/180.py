from pathlib import Path
import zipfile

ROOT = Path("jarvis")
ZIP_NAME = Path("zeron-os-jarvis-final.zip")
EXCLUDE_DIRS = {"target", ".git"}

FILES_PART16 = {
    # 1. 新增 User Space 通用連結腳本（所有獨立服務皆連結於標準虛擬位址 0x400000，靠獨立 CR3 隔離實體記憶體！）
    "servers/user_x86_64.ld": r'''OUTPUT_FORMAT(elf64-x86-64)
ENTRY(_start)

SECTIONS
{
    . = 0x400000;

    .text : ALIGN(4K) {
        *(.text.entry)
        *(.text .text.*)
    }

    .rodata : ALIGN(4K) {
        *(.rodata .rodata.*)
    }

    .data : ALIGN(4K) {
        *(.data .data.*)
    }

    .bss : ALIGN(4K) {
        *(COMMON)
        *(.bss .bss.*)
    }
}
''',

    # 2. 獨立執行檔 #1：servers/z-init/src/main.rs (完全獨立的 ELF64 執行檔)
    "servers/z-init/src/main.rs": r'''#![no_std]
#![no_main]

use core::arch::asm;
use core::panic::PanicInfo;
use core::sync::atomic::{AtomicU16, AtomicU32, AtomicU64, Ordering};
use zeron_scxml::ScxmlRunner;

include!(concat!(env!("OUT_DIR"), "/scxml_gen.rs"));
static ZINIT_SCBIN: &[u8] = include_bytes!(concat!(env!("OUT_DIR"), "/service.scbin"));

const SHARED_TENSOR_VA: usize = 0x0000_6000_0000;
const TELEMETRY_VA: usize     = 0x0000_6000_1000;

#[repr(C)]
struct SharedTensorCell {
    seq: AtomicU64,
    sensor_tensor_i8x4: AtomicU32,
    npu_logits_i8x2: AtomicU32,
}

#[repr(C)]
struct TelemetryPage {
    last_states: [AtomicU16; 8],
}

#[inline(always)]
fn report_ipc(seq: usize, packed: usize) {
    unsafe {
        asm!(
            "syscall",
            in("rax") 0usize,
            in("rdi") 1usize, // Service ID 1 = z-init
            in("rsi") seq,
            in("rdx") packed,
            out("rcx") _,
            out("r11") _,
            options(nostack)
        );
    }
}

#[no_mangle]
#[link_section = ".text.entry"]
pub extern "C" fn _start(_arg: usize) -> ! {
    let telem = unsafe { &*(TELEMETRY_VA as *const TelemetryPage) };
    let mut fsm = ScxmlRunner::from_scbin(ZINIT_SCBIN, Some(&telem.last_states[0])).unwrap();
    fsm.dispatch(0, |_act, _st| {}); // ParseBootInfo -> SupervisorLoop

    let shm = unsafe { &*(SHARED_TENSOR_VA as *const SharedTensorCell) };
    let mut counter = 1u64;
    loop {
        if fsm.current_state == 1 {
            let tensor: [i8; 4] = if counter == 3 { [-40, 80, -30, 90] } else { [40, -10, 50, -20] };
            let packed_in = u32::from_le_bytes([tensor[0] as u8, tensor[1] as u8, tensor[2] as u8, tensor[3] as u8]);
            shm.sensor_tensor_i8x4.store(packed_in, Ordering::Relaxed);
            shm.seq.store(counter, Ordering::Release);
            report_ipc(counter as usize, packed_in as usize);
            counter += 1;
        }
        for _ in 0..2_500_000 { unsafe { asm!("pause"); } }
    }
}

#[panic_handler]
fn panic(_info: &PanicInfo) -> ! { loop { unsafe { asm!("pause"); } } }
''',

    # 3. 獨立執行檔 #2：servers/z-npud/src/main.rs (完全獨立的 ELF64 執行檔，執行真實 INT8 推論)
    "servers/z-npud/src/main.rs": r'''#![no_std]
#![no_main]

use core::arch::asm;
use core::panic::PanicInfo;
use core::sync::atomic::{AtomicU16, AtomicU32, AtomicU64, Ordering};
use zeron_scxml::ScxmlRunner;
use zeron_tiny_infer::TinyEdgeModel;

include!(concat!(env!("OUT_DIR"), "/scxml_gen.rs"));
static ZNPUD_SCBIN: &[u8] = include_bytes!(concat!(env!("OUT_DIR"), "/service.scbin"));

const SHARED_TENSOR_VA: usize = 0x0000_6000_0000;
const TELEMETRY_VA: usize     = 0x0000_6000_1000;

#[repr(C)]
struct SharedTensorCell {
    seq: AtomicU64,
    sensor_tensor_i8x4: AtomicU32,
    npu_logits_i8x2: AtomicU32,
}

#[repr(C)]
struct TelemetryPage {
    last_states: [AtomicU16; 8],
}

static NPU_W1_INT8: [i8; 16] = [
     64,  32, -16,   8,
    -32,  64,  16,  -8,
     16,  16,  64,  32,
    -64, -32,  16,  64,
];
static NPU_W2_INT8: [i8; 8] = [
     48, -32,  64, -16,
    -48,  64, -32,  64,
];
static TINY_NPU_MODEL: TinyEdgeModel = TinyEdgeModel {
    w1: &NPU_W1_INT8,
    w2: &NPU_W2_INT8,
    scale1_q16: 1024,
    scale2_q16: 1024,
};

#[inline(always)]
fn report_ipc(seq: usize, packed: usize) {
    unsafe {
        asm!(
            "syscall",
            in("rax") 0usize,
            in("rdi") 2usize, // Service ID 2 = z-npud
            in("rsi") seq,
            in("rdx") packed,
            out("rcx") _,
            out("r11") _,
            options(nostack)
        );
    }
}

#[no_mangle]
#[link_section = ".text.entry"]
pub extern "C" fn _start(_arg: usize) -> ! {
    let telem = unsafe { &*(TELEMETRY_VA as *const TelemetryPage) };
    let mut fsm = ScxmlRunner::from_scbin(ZNPUD_SCBIN, Some(&telem.last_states[1])).unwrap();
    let shm = unsafe { &*(SHARED_TENSOR_VA as *const SharedTensorCell) };
    let mut last_seen = 0u64;
    let mut latest_packed_out = 0u32;

    loop {
        let cur_seq = shm.seq.load(Ordering::Acquire);
        if cur_seq != last_seen && fsm.current_state == 0 {
            fsm.dispatch(0, |act_id, _st| {
                if act_id == 1 {
                    let raw = shm.sensor_tensor_i8x4.load(Ordering::Relaxed).to_le_bytes();
                    let input_i8 = [raw[0] as i8, raw[1] as i8, raw[2] as i8, raw[3] as i8];
                    let mut hidden = [0i8; 4];
                    let mut logits = [0i8; 2];
                    TINY_NPU_MODEL.forward(&input_i8, &mut hidden, &mut logits);
                    latest_packed_out = u32::from_le_bytes([logits[0] as u8, logits[1] as u8, 0, 0]);
                }
            });

            fsm.dispatch(1, |act_id, _st| {
                if act_id == 2 {
                    shm.npu_logits_i8x2.store(latest_packed_out, Ordering::Release);
                    report_ipc(cur_seq as usize, latest_packed_out as usize);
                }
            });

            fsm.dispatch(2, |_act, _st| {});
            last_seen = cur_seq;
        }
        for _ in 0..500_000 { unsafe { asm!("pause"); } }
    }
}

#[panic_handler]
fn panic(_info: &PanicInfo) -> ! { loop { unsafe { asm!("pause"); } } }
''',

    # 4. 獨立執行檔 #3：servers/z-agentd/src/main.rs (完全獨立的 ELF64 執行檔，測試 #PF 自癒重生)
    "servers/z-agentd/src/main.rs": r'''#![no_std]
#![no_main]

use core::arch::asm;
use core::panic::PanicInfo;
use core::ptr::write_volatile;
use core::sync::atomic::{AtomicU16, AtomicU32, AtomicU64, Ordering};
use zeron_scxml::ScxmlRunner;

include!(concat!(env!("OUT_DIR"), "/scxml_gen.rs"));
static ZAGENT_SCBIN: &[u8] = include_bytes!(concat!(env!("OUT_DIR"), "/service.scbin"));

const SHARED_TENSOR_VA: usize = 0x0000_6000_0000;
const TELEMETRY_VA: usize     = 0x0000_6000_1000;

#[repr(C)]
struct SharedTensorCell {
    seq: AtomicU64,
    sensor_tensor_i8x4: AtomicU32,
    npu_logits_i8x2: AtomicU32,
}

#[repr(C)]
struct TelemetryPage {
    last_states: [AtomicU16; 8],
}

#[inline(always)]
fn report_ipc(seq: usize, packed: usize) {
    unsafe {
        asm!(
            "syscall",
            in("rax") 0usize,
            in("rdi") 3usize, // Service ID 3 = z-agentd
            in("rsi") seq,
            in("rdx") packed,
            out("rcx") _,
            out("r11") _,
            options(nostack)
        );
    }
}

#[no_mangle]
#[link_section = ".text.entry"]
pub extern "C" fn _start(restart_gen: usize) -> ! {
    let telem = unsafe { &*(TELEMETRY_VA as *const TelemetryPage) };
    let mut fsm = ScxmlRunner::from_scbin(ZAGENT_SCBIN, Some(&telem.last_states[2])).unwrap();
    let shm = unsafe { &*(SHARED_TENSOR_VA as *const SharedTensorCell) };
    let mut last_decided = 0u64;

    loop {
        let cur_seq = shm.seq.load(Ordering::Acquire);
        if cur_seq != last_decided && fsm.current_state == 0 {
            let mut logits = 0u32;
            let mut is_safe = true;

            fsm.dispatch(0, |act_id, _st| {
                if act_id == 1 {
                    if restart_gen == 0 && cur_seq == 3 {
                        unsafe { write_volatile(SHARED_TENSOR_VA as *mut u32, 0xDEAD_BEEF); }
                    }
                    logits = shm.npu_logits_i8x2.load(Ordering::Acquire);
                    let safe_score = (logits & 0xFF) as u8 as i8;
                    let risk_score = ((logits >> 8) & 0xFF) as u8 as i8;
                    is_safe = safe_score >= risk_score;
                }
            });

            let decision_ev = if is_safe { 1 } else { 2 };
            fsm.dispatch(decision_ev, |_act_id, _st| {
                report_ipc(cur_seq as usize, logits as usize);
            });

            let ack_ev = if is_safe { 3 } else { 4 };
            fsm.dispatch(ack_ev, |_act, _st| {});
            last_decided = cur_seq;
        }
        for _ in 0..1_000_000 { unsafe { asm!("pause"); } }
    }
}

#[panic_handler]
fn panic(_info: &PanicInfo) -> ! { loop { unsafe { asm!("pause"); } } }
''',

    # 5. 新增 kernel/src/initrd_elf.rs：解析 Multiboot2 InitRD 模組並將三支獨立 ELF64 映射進各自的 CR3！
    "kernel/src/initrd_elf.rs": r'''use core::ptr::{copy_nonoverlapping, write_bytes};
use crate::arch::x86_64::vspace::{map_4k_in_pml4, PTE_P, PTE_U, PTE_W};

const ZIMG_MAGIC: u32 = 0x5A49_4D47;
const ELF64_MAGIC: [u8; 4] = [0x7F, b'E', b'L', b'F'];

#[repr(C)]
#[derive(Clone, Copy)]
struct ZimgHeader {
    magic: u32,
    version: u32,
    file_count: u32,
    total_size: u32,
}

#[repr(C)]
#[derive(Clone, Copy)]
struct ZimgEntry {
    name: [u8; 32],
    data_offset: u64,
    data_size: u64,
    flags: u64,
    _reserved: u64,
}

#[repr(C)]
#[derive(Clone, Copy)]
struct Elf64Header {
    e_ident: [u8; 16],
    e_type: u16,
    e_machine: u16,
    e_version: u32,
    e_entry: usize,
    e_phoff: usize,
    e_shoff: usize,
    e_flags: u32,
    e_ehsize: u16,
    e_phentsize: u16,
    e_phnum: u16,
    e_shentsize: u16,
    e_shnum: u16,
    e_shstrndx: u16,
}

#[repr(C)]
#[derive(Clone, Copy)]
struct Elf64Phdr {
    p_type: u32,
    p_flags: u32,
    p_offset: usize,
    p_vaddr: usize,
    p_paddr: usize,
    p_filesz: usize,
    p_memsz: usize,
    p_align: usize,
}

/// 掃描 Multiboot2 Info 結構尋找 Type = 3 (Boot Module / -initrd 映像實體起訖位址)
pub unsafe fn find_mb2_initrd(mb2_info_addr: usize) -> Option<(usize, usize)> {
    if mb2_info_addr == 0 {
