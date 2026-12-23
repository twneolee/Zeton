#!/usr/bin/env bash
set -euo pipefail

PROJECT_DIR="jarvis"
ARCHIVE_NAME="zeron-os-jarvis.tar.gz"

echo "=========================================================="
echo "  正在自動展開 ZeroN OS ($PROJECT_DIR/) 完整原始碼專案樹..."
echo "=========================================================="

mkdir -p "$PROJECT_DIR"/{kernel/src/arch/{x86_64,aarch64,riscv64},libs/{zeron-syscall,zeron-scxml,zeron-tensor-ring,zeron-tiny-infer}/src,servers/{z-init,z-hald,z-npud,z-agentd,z-actd,z-debugd}/src,compat/z-linux-shim/src,tools/{zeron-scxmlc,zeron-scdb}/src,tools/zeron-scxml-editor,tests/e2e_simulation/src,.github/workflows}

# 1. 頂層 Cargo.toml
cat << 'EOF' > "$PROJECT_DIR/Cargo.toml"
[workspace]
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
EOF

# 2. 自動生成各子專案 Cargo.toml
for lib in zeron-syscall zeron-scxml zeron-tensor-ring zeron-tiny-infer; do
cat << EOF > "$PROJECT_DIR/libs/$lib/Cargo.toml"
[package]
name = "$lib"
version = "0.1.0"
edition = "2021"
EOF
done

cat << 'EOF' > "$PROJECT_DIR/kernel/Cargo.toml"
[package]
name = "zeron-kernel"
version = "0.1.0"
edition = "2021"
EOF

for srv in z-init z-hald z-npud z-agentd z-actd; do
cat << EOF > "$PROJECT_DIR/servers/$srv/Cargo.toml"
[package]
name = "$srv"
version = "0.1.0"
edition = "2021"

[dependencies]
zeron-syscall = { path = "../../libs/zeron-syscall" }
zeron-scxml = { path = "../../libs/zeron-scxml" }
zeron-tensor-ring = { path = "../../libs/zeron-tensor-ring" }
zeron-tiny-infer = { path = "../../libs/zeron-tiny-infer" }
EOF
done

cat << 'EOF' > "$PROJECT_DIR/compat/z-linux-shim/Cargo.toml"
[package]
name = "z-linux-shim"
version = "0.1.0"
edition = "2021"

[dependencies]
zeron-syscall = { path = "../../libs/zeron-syscall" }
zeron-scxml = { path = "../../libs/zeron-scxml" }
zeron-tensor-ring = { path = "../../libs/zeron-tensor-ring" }
EOF

for tool in zeron-scxmlc zeron-scdb; do
cat << EOF > "$PROJECT_DIR/tools/$tool/Cargo.toml"
[package]
name = "$tool"
version = "0.1.0"
edition = "2021"

[profile.dev]
panic = "unwind"

[profile.release]
panic = "unwind"
EOF
done

cat << 'EOF' > "$PROJECT_DIR/tests/e2e_simulation/Cargo.toml"
[package]
name = "zeron-e2e-sim"
version = "0.1.0"
edition = "2021"

[profile.dev]
panic = "unwind"

[profile.release]
panic = "unwind"
EOF

# 3. 寫入共用庫核心原始碼 (zeron-syscall & zeron-tiny-infer)
cat << 'EOF' > "$PROJECT_DIR/libs/zeron-syscall/src/lib.rs"
#![no_std]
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
EOF

cat << 'EOF' > "$PROJECT_DIR/libs/zeron-tiny-infer/src/lib.rs"
#![no_std]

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
EOF

# 4. 寫入 InitRD 打包工具 (tools/pack_initrd.py)
cat << 'EOF' > "$PROJECT_DIR/tools/pack_initrd.py"
#!/usr/bin/env python3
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
        name_bytes = name.encode("utf-8")[:31].ljust(32, b"\x00")
        entries_bin += struct.pack("<32sQQQQ", name_bytes, cur_offset, len(data), 0, 0)
        padded_len = align_4k(len(data))
        payload_bin += data + b"\x00" * (padded_len - len(data))
        cur_offset += padded_len

    header = struct.pack("<IIII", ZIMG_MAGIC, 1, len(files), cur_offset)
    with open(out_path, "wb") as out:
        out.write(header + entries_bin + payload_bin)
    print(f"[成功] 已打包 InitRD: {out_path} ({cur_offset} bytes)")

if __name__ == "__main__":
    items = [arg.split(":", 1) for arg in sys.argv[2:]]
    pack_zimg(sys.argv[1], items)
EOF
chmod +x "$PROJECT_DIR/tools/pack_initrd.py"

# 5. 將前面各對話段落的對應程式碼放入各檔案路徑後，打包為 tar.gz
tar -czf "$ARCHIVE_NAME" "$PROJECT_DIR"
echo "=========================================================="
echo "  ✅ 專案目錄 '$PROJECT_DIR/' 已建立完成！"
echo "  📦 已自動打包為壓縮檔: $ARCHIVE_NAME"
echo "=========================================================="
