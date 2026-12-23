from pathlib import Path

ROOT = Path("jarvis")

DIRS = [
    ".cargo",
    "kernel/src/arch/x86_64",
    "kernel/src/arch/aarch64",
    "kernel/src/arch/riscv64",
    "libs/zeron-syscall/src",
    "libs/zeron-scxml/src",
    "libs/zeron-tiny-infer/src",
    "servers/z-init/src",
    "servers/z-npud/src",
    "servers/z-agentd/src",
    "tools",
    "tests/e2e_simulation/src",
]

FILES_PART_A = {
    "Cargo.toml": '''[workspace]
resolver = "2"
members = [
    "kernel",
    "libs/zeron-syscall",
    "libs/zeron-scxml",
    "libs/zeron-tiny-infer",
    "servers/z-init",
    "servers/z-npud",
    "servers/z-agentd",
    "tests/e2e_simulation",
]

[profile.dev]
panic = "abort"

[profile.release]
panic = "abort"
opt-level = 2
lto = true
''',

    ".cargo/config.toml": '''[target.aarch64-unknown-none]
rustflags = ["-C", "link-arg=-Tkernel/src/arch/aarch64/linker_aarch64.ld"]

[target.riscv64gc-unknown-none-elf]
rustflags = ["-C", "link-arg=-Tkernel/src/linker.ld"]
''',

    "libs/zeron-syscall/Cargo.toml": '[package]\nname = "zeron-syscall"\nversion = "0.1.0"\nedition = "2021"\n',
    "libs/zeron-scxml/Cargo.toml": '[package]\nname = "zeron-scxml"\nversion = "0.1.0"\nedition = "2021"\n',
    "libs/zeron-tiny-infer/Cargo.toml": '[package]\nname = "zeron-tiny-infer"\nversion = "0.1.0"\nedition = "2021"\n',

    "kernel/Cargo.toml": '''[package]
name = "zeron-kernel"
version = "0.1.0"
edition = "2021"

[dependencies]
zeron-scxml = { path = "../libs/zeron-scxml" }
zeron-tiny-infer = { path = "../libs/zeron-tiny-infer" }
''',

    # --- 共用庫 1: zeron-syscall ---
    "libs/zeron-syscall/src/lib.rs": '''#![no_std]
use core::arch::asm;

#[inline(always)]
pub unsafe fn sys_call3(id: usize, a0: usize, a1: usize, a2: usize) -> usize {
    #[cfg(target_arch = "x86_64")]
    {
        let ret: usize;
        asm!(
            "syscall",
            inlateout("rax") id => ret,
            in("rdi") a0,
            in("rsi") a1,
            in("rdx") a2,
            out("rcx") _,
            out("r11") _,
            options(nostack)
        );
        return ret;
    }
    #[cfg(not(target_arch = "x86_64"))]
    {
        let _ = (id, a0, a1, a2);
        0
    }
}
''',

    # --- 共用庫 2: zeron-scxml (支援原子遙測狀態槽位) ---
    "libs/zeron-scxml/src/lib.rs": '''#![no_std]
use core::sync::atomic::{AtomicU16, Ordering};

pub const SCBIN_MAGIC: u32 = 0x5A4E_534D;
pub const ACTION_NONE: u16 = 0xFFFF;
pub const ACTION_BRK: u16  = 0xFFFE;

#[repr(C, packed)]
#[derive(Clone, Copy)]
pub struct TransitionRule {
    pub from_state: u16,
    pub event_id: u16,
    pub to_state: u16,
    pub on_exit_action: u16,
    pub on_trans_action: u16,
    pub on_entry_action: u16,
}

pub struct ScxmlRunner<'a> {
    pub current_state: u16,
    rules: &'a [TransitionRule],
    telemetry_slot: Option<&'a AtomicU16>,
}

impl<'a> ScxmlRunner<'a> {
    pub fn from_scbin(scbin: &'a [u8], telemetry_slot: Option<&'a AtomicU16>) -> Result<Self, &'static str> {
        if scbin.len() < 12 { return Err("SCBIN header too short"); }
        let magic = u32::from_le_bytes([scbin[0], scbin[1], scbin[2], scbin[3]]);
        if magic != SCBIN_MAGIC { return Err("Invalid SCBIN magic"); }
        let initial_state = u16::from_le_bytes([scbin[6], scbin[7]]);
        let rule_count    = u16::from_le_bytes([scbin[10], scbin[11]]) as usize;
        let rules_bytes   = &scbin[12..];
        if rules_bytes.len() < rule_count * core::mem::size_of::<TransitionRule>() {
            return Err("SCBIN truncated");
        }
        let rules = unsafe {
            core::slice::from_raw_parts(rules_bytes.as_ptr() as *const TransitionRule, rule_count)
        };
        if let Some(slot) = telemetry_slot { slot.store(initial_state, Ordering::Release); }
        Ok(Self { current_state: initial_state, rules, telemetry_slot })
    }

    pub fn dispatch<F>(&mut self, event: u16, mut exec_action: F) -> bool
    where F: FnMut(u16, u16) {
        for rule in self.rules {
            let from = unsafe { core::ptr::read_unaligned(&raw const rule.from_state) };
            let ev   = unsafe { core::ptr::read_unaligned(&raw const rule.event_id) };
            if from == self.current_state && ev == event {
                let to     = unsafe { core::ptr::read_unaligned(&raw const rule.to_state) };
                let exit_a = unsafe { core::ptr::read_unaligned(&raw const rule.on_exit_action) };
                let tran_a = unsafe { core::ptr::read_unaligned(&raw const rule.on_trans_action) };
                let entr_a = unsafe { core::ptr::read_unaligned(&raw const rule.on_entry_action) };

                if exit_a < ACTION_BRK { exec_action(exit_a, self.current_state); }
                if tran_a < ACTION_BRK { exec_action(tran_a, to); }
                self.current_state = to;
                if let Some(slot) = self.telemetry_slot { slot.store(to, Ordering::Release); }
                if entr_a < ACTION_BRK { exec_action(entr_a, to); }
                return true;
            }
        }
        false
    }
}
''',

    # --- 共用庫 3: zeron-tiny-infer (純 no_std INT8 量化神經網路引擎) ---
    "libs/zeron-tiny-infer/src/lib.rs": '''#![no_std]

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
''',

    # --- 微核心建置與三架構連結腳本 ---
    "kernel/build.rs": '''use std::collections::HashMap;
use std::env;
use std::fs;
use std::path::Path;

const SCBIN_MAGIC: u32 = 0x5A4E_534D;
const ACTION_NONE: u16 = 0xFFFF;

fn compile_names(xml_path: &str) -> Vec<String> {
    println!("cargo:rerun-if-changed={}", xml_path);
    let xml = fs::read_to_string(xml_path).unwrap_or_default();
    let mut names = Vec::new();
    let mut pos = 0;
    while let Some(s) = xml[pos..].find("<state ") {
        let abs = pos + s;
        let end = xml[abs..].find('>').unwrap() + abs;
        let tag = &xml[abs..=end];
        if let Some(p) = tag.find("id=\\"") {
            let st = p + 4;
            let ed = tag[st..].find('"').unwrap() + st;
            names.push(tag[st..ed].to_string());
        }
        pos = end + 1;
    }
    let _ = (SCBIN_MAGIC, ACTION_NONE, HashMap::<String, u16>::new());
    names
}

fn format_arr(name: &str, items: &[String]) -> String {
    let inner: Vec<String> = items.iter().map(|s| format!("\\"{}\\"", s)).collect();
    format!("pub const {}: &[&str] = &[{}];\\n", name, inner.join(", "))
}

fn main() {
    let out = env::var("OUT_DIR").unwrap();
    let mut code = String::new();
    code.push_str(&format_arr("ZINIT_STATE_NAMES", &compile_names("../servers/z-init/z_init.scxml")));
    code.push_str(&format_arr("ZNPUD_STATE_NAMES", &compile_names("../servers/z-npud/z_npud.scxml")));
    code.push_str(&format_arr("ZAGENT_STATE_NAMES", &compile_names("../servers/z-agentd/z_agentd.scxml")));
    fs::write(Path::new(&out).join("scxml_state_names.rs"), code).unwrap();
}
''',

    "kernel/src/linker_x86_64.ld": '''OUTPUT_FORMAT(elf64-x86-64)
ENTRY(_start)
SECTIONS {
    . = 1M;
    .multiboot2 : ALIGN(8) { KEEP(*(.multiboot2)) }
    .text : ALIGN(4K) { *(.text .text.*) }
    .rodata : ALIGN(4K) { *(.rodata .rodata.*) }
    .data : ALIGN(4K) { *(.data .data.*) }
    .bss : ALIGN(4K) { sbss = .; *(COMMON) *(.bss .bss.*) ebss = .; }
}
''',
    "kernel/src/arch/aarch64/linker_aarch64.ld": '''OUTPUT_ARCH(aarch64)
ENTRY(_start)
SECTIONS {
    . = 0x40080000;
    .text : ALIGN(4K) { KEEP(*(.text.boot)) *(.text .text.*) }
    .rodata : ALIGN(4K) { *(.rodata .rodata.*) }
    .data : ALIGN(4K) { *(.data .data.*) }
    .bss : ALIGN(4K) { sbss = .; *(COMMON) *(.bss .bss.*) ebss = .; }
}
''',
    "kernel/src/linker.ld": '''OUTPUT_ARCH(riscv)
ENTRY(_start)
SECTIONS {
    . = 0x80200000;
    .text : ALIGN(4K) { *(.text.entry) *(.text .text.*) }
    .rodata : ALIGN(4K) { *(.rodata .rodata.*) }
    .data : ALIGN(4K) { *(.data .data.*) }
    .bss : ALIGN(4K) { sbss = .; *(.bss .bss.*) ebss = .; }
}
''',

    "kernel/src/arch/mod.rs": '''#![no_std]
#[cfg(target_arch = "x86_64")] pub mod x86_64;
#[cfg(target_arch = "aarch64")] pub mod aarch64;
#[cfg(target_arch = "riscv64")] pub mod riscv64;
''',

    "kernel/src/arch/aarch64/mod.rs": "pub mod uart;\n",
    "kernel/src/arch/aarch64/boot.S": '''.section .text.boot
.globl _start
_start:
    mov x19, x0
    mrs x0, mpidr_el1
    and x0, x0, #0xFF
    cbnz x0, 2f
    msr daifset, #0xF
    ldr x0, =boot_stack_top
    mov sp, x0
    mov x0, x19
    bl init_kernel
2:  wfe
    b 2b
.section .bss.stack
.align 12
.space 65536
boot_stack_top:
''',
    "kernel/src/arch/aarch64/uart.rs": '''use core::fmt::{self, Write};
use core::ptr::{read_volatile, write_volatile};
const PL011: usize = 0x0900_0000;
pub struct EarlyPl011;
impl Write for EarlyPl011 {
    fn write_str(&mut self, s: &str) -> fmt::Result {
        for b in s.bytes() {
            unsafe {
                while (read_volatile((PL011 + 0x18) as *const u32) & (1 << 5)) != 0 {}
                write_volatile(PL011 as *mut u32, b as u32);
            }
        }
        Ok(())
    }
}
''',

    "kernel/src/arch/riscv64/mod.rs": "pub mod uart;\n",
