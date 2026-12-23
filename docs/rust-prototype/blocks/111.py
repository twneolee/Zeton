#!/usr/bin/env python3
import struct, sys, os

ZIMG_MAGIC = 0x5A494D47

def align_4k(val):
    return (val + 4095) & ~4095

def pack_zimg(out_path, files):
    header_size = 16
    entry_size = 64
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
    print(f"[成功] 已打包 InitRD: {out_path} ({cur_offset} bytes, 共 {len(files)} 個服務)")

if __name__ == "__main__":
    # 用法: python3 tools/pack_initrd.py target/initrd.zimg z-init:target/.../z-init
    items = [arg.split(":", 1) for arg in sys.argv[2:]]
    pack_zimg(sys.argv[1], items)
