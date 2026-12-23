use crate::syscall_dispatch::unified_syscall_handler;
use core::arch::{asm, global_asm};

#[repr(C, align(64))]
#[derive(Clone, Copy)]
pub struct PerCpuSyscallBlock {
    pub kernel_rsp: usize,
    pub user_rsp_scratch: usize,
    pub cpu_id: usize,
    _pad: [usize; 5],
}

#[repr(C, align(4096))]
struct Stack16K([u8; 16384]);

static mut PER_CPU_BLOCKS: [PerCpuSyscallBlock; 16] = [PerCpuSyscallBlock {
    kernel_rsp: 0,
    user_rsp_scratch: 0,
    cpu_id: 0,
    _pad: [0; 5],
}; 16];
static mut PER_CPU_STACKS: [Stack16K; 16] = [Stack16K([0; 16384]); 16];

unsafe fn rdmsr(m: u32) -> u64 {
    let (l, h): (u32, u32);
    asm!("rdmsr", in("ecx") m, out("eax") l, out("edx") h);
    ((h as u64) << 32) | (l as u64)
}
unsafe fn wrmsr(m: u32, v: u64) {
    asm!("wrmsr", in("ecx") m, in("eax") v as u32, in("edx") (v >> 32) as u32);
}

pub unsafe fn init_syscall_for_cpu(cpu_id: usize) {
    let sp = (&raw const PER_CPU_STACKS[cpu_id] as usize) + 16384;
    PER_CPU_BLOCKS[cpu_id] = PerCpuSyscallBlock {
        kernel_rsp: sp,
        user_rsp_scratch: 0,
        cpu_id,
        _pad: [0; 5],
    };
    wrmsr(0xC000_0080, rdmsr(0xC000_0080) | 1);
    wrmsr(0xC000_0081, (0x0010u64 << 48) | (0x0008u64 << 32));
    wrmsr(0xC000_0082, syscall_entry as usize as u64);
    wrmsr(0xC000_0084, 1 << 9);
    wrmsr(0xC000_0102, &raw const PER_CPU_BLOCKS[cpu_id] as u64);
}

extern "C" {
    fn syscall_entry();
}

global_asm!(
    r#"
.section .text
.globl syscall_entry
syscall_entry:
    swapgs
    mov gs:[8], rsp
    mov rsp, gs:[0]
push gs:[8]; push r11; push rcx; push rdi; push rsi; push rdx
mov r8, gs:[16]
mov rcx, rdx; mov rdx, rsi; mov rsi, rdi; mov rdi, rax
    call rust_on_syscall
pop rdx; pop rsi; pop rdi; pop rcx; pop r11; pop rsp
    swapgs
    sysretq
"#
);

#[no_mangle]
extern "C" fn rust_on_syscall(id: usize, a0: usize, a1: usize, a2: usize, cpu: usize) -> usize {
    unified_syscall_handler(id, a0, a1, a2, cpu)
}

pub unsafe fn enter_ring3_process(entry: usize, stack: usize, arg: usize) -> ! {
    asm!(
    "cli", "mov ax, 0x1B", "mov ds, ax", "mov es, ax", "mov fs, ax", "mov gs, ax",
    "push 0x1B", "push {s}", "push 0x202", "push 0x23", "push {e}", "mov rdi, {a}", "iretq",
    s = in(reg) stack, e = in(reg) entry, a = in(reg) arg, options(noreturn)
            );
}
