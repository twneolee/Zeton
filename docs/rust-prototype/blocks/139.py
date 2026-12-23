from pathlib import Path
import zipfile

ROOT = Path("jarvis")
ZIP_NAME = Path("zeron-os-jarvis.zip")

DIRS = [
    "kernel/src/arch/x86_64",
    "kernel/src/arch/aarch64",
    "kernel/src/arch/riscv64",
    "libs/zeron-syscall/src",
    "libs/zeron-scxml/src",
    "libs/zeron-tensor-ring/src",
    "libs/zeron-tiny-infer/src",
    "servers/z-init/src",
    "servers/z-hald/src",
    "servers/z-npud/src",
    "servers/z-agentd/src",
    "servers/z-actd/src",
    "servers/z-debugd/src",
    "compat/z-linux-shim/src",
    "tools/zeron-scxmlc/src",
    "tools/zeron-scdb/src",
    "tools/zeron-scxml-editor",
    "tests/e2e_simulation/src",
    ".github/workflows",
]

FILES = {
    "Cargo.toml": """[workspace]
resolver = "2"
members = [
    "kernel",
    "libs/zeron-syscall",
    "libs/zeron-scxml",
    "libs/zeron-tensor-ring",
    "libs/zeron-tiny-infer",
    "servers/z-init",
    "servers/z-hald",
    "servers/z-npud",
    "servers/z-agentd",
    "servers/z-actd",
    "compat/z-linux-shim",
    "tools/zeron-scxmlc",
    "tools/zeron-scdb",
    "tests/e2e_simulation",
]

[profile.dev]
panic = "abort"

[profile.release]
panic = "abort"
opt-level = 2
lto = true
""",
    "libs/zeron-syscall/Cargo.toml": '[package]\nname = "zeron-syscall"\nversion = "0.1.0"\nedition = "2021"\n',
    "libs/zeron-scxml/Cargo.toml": '[package]\nname = "zeron-scxml"\nversion = "0.1.0"\nedition = "2021"\n',
    "libs/zeron-tensor-ring/Cargo.toml": '[package]\nname = "zeron-tensor-ring"\nversion = "0.1.0"\nedition = "2021"\n',
    "libs/zeron-tiny-infer/Cargo.toml": '[package]\nname = "zeron-tiny-infer"\nversion = "0.1.0"\nedition = "2021"\n',
    "kernel/Cargo.toml": '[package]\nname = "zeron-kernel"\nversion = "0.1.0"\nedition = "2021"\n',
    "tests/e2e_simulation/Cargo.toml": """[package]
name = "zeron-e2e-sim"
version = "0.1.0"
edition = "2021"

[profile.dev]
panic = "unwind"

[profile.release]
panic = "unwind"
""",
    "libs/zeron-syscall/src/lib.rs": """#![no_std]
use core::arch::asm;

#[inline(always)]
pub unsafe fn sys_ipc_send(endpoint_cap: usize, payload: &[usize; 7]) -> usize {
    #[cfg(target_arch = "x86_64")]
    {
        let ret: usize;
        asm!(
            "syscall",
            inlateout("rax") 0usize => ret,
            in("rdi") endpoint_cap,
            in("rsi") payload[0],
            in("rdx") payload[1],
            in("r10") payload[2],
            in("r8")  payload[3],
            in("r9")  payload[4],
            in("r12") payload[5],
            in("r13") payload[6],
            out("rcx") _,
            out("r11") _,
            options(nostack, preserves_flags)
        );
        return ret;
    }
    #[cfg(not(target_arch = "x86_64"))]
    {
        let _ = (endpoint_cap, payload);
        0
    }
}
""",
    "libs/zeron-tiny-infer/src/lib.rs": """#![no_std]

pub fn q8_matmul_q16(weights: &[i8], input: &[i8], scale_q16: i32, output: &mut [i8]) {
    let in_dim = input.len();
    for (row, out_val) in output.iter_mut().enumerate() {
        let w_row = &weights[row * in_dim..(row + 1) * in_dim];
        let mut acc: i32 = 0;
        for i in 0..in_dim {
            acc += (w_row[i] as i32) * (input[i] as i32);
        }
        *out_val = (((acc as i64 * scale_q16 as i64) >> 16) as i32).clamp(-128, 127) as i8;
    }
}
""",
    "tools/pack_initrd.py": """#!/usr/bin/env python3
import struct, sys

ZIMG_MAGIC = 0x5A494D47

def align_4k(val):
    return (val + 4095) & ~4095

def pack_zimg(out_path, files):
    header_size, entry_size = 16, 64
    cur_offset = align_4k(header_size + len(files) * entry_size)
    entries_bin = bytearray()
    payload_bin = bytearray(cur_offset - (header_size + len(files) * entry_size))

    for name, filepath in files:
        with open(filepath, "rb") as f:
            data = f.read()
        name_bytes = name.encode("utf-8")[:31].ljust(32, b"\\x00")
        entries_bin += struct.pack("<32sQQQQ", name_bytes, cur_offset, len(data), 0, 0)
        padded_len = align_4k(len(data))
        payload_bin += data + b"\\x00" * (padded_len - len(data))
        cur_offset += padded_len

    header = struct.pack("<IIII", ZIMG_MAGIC, 1, len(files), cur_offset)
    with open(out_path, "wb") as out:
        out.write(header + entries_bin + payload_bin)
    print(f"[OK] Packed InitRD: {out_path} ({cur_offset} bytes)")

if __name__ == "__main__":
    items = [arg.split(":", 1) for arg in sys.argv[2:]]
    pack_zimg(sys.argv[1], items)
""",
}

for srv in ["z-init", "z-hald", "z-npud", "z-agentd", "z-actd"]:
    FILES[f"servers/{srv}/Cargo.toml"] = f"""[package]
name = "{srv}"
version = "0.1.0"
edition = "2021"

[dependencies]
zeron-syscall = {{ path = "../../libs/zeron-syscall" }}
zeron-scxml = {{ path = "../../libs/zeron-scxml" }}
zeron-tensor-ring = {{ path = "../../libs/zeron-tensor-ring" }}
zeron-tiny-infer = {{ path = "../../libs/zeron-tiny-infer" }}
"""

FILES["compat/z-linux-shim/Cargo.toml"] = """[package]
name = "z-linux-shim"
version = "0.1.0"
edition = "2021"

[dependencies]
zeron-syscall = { path = "../../libs/zeron-syscall" }
zeron-scxml = { path = "../../libs/zeron-scxml" }
zeron-tensor-ring = { path = "../../libs/zeron-tensor-ring" }
"""

for tool in ["zeron-scxmlc", "zeron-scdb"]:
    FILES[f"tools/{tool}/Cargo.toml"] = f"""[package]
name = "{tool}"
version = "0.1.0"
edition = "2021"

[profile.dev]
panic = "unwind"

[profile.release]
panic = "unwind"
"""

def main():
    for d in DIRS:
        (ROOT / d).mkdir(parents=True, exist_ok=True)
    for rel, content in FILES.items():
        p = ROOT / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(content, encoding="utf-8")

    with zipfile.ZipFile(ZIP_NAME, "w", compression=zipfile.ZIP_DEFLATED) as zf:
        for p in ROOT.rglob("*"):
            if p.is_file():
                zf.write(p, p.as_posix())

    print(f"Done: {ROOT}/ and {ZIP_NAME}")

if __name__ == "__main__":
    main()
