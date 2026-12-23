#!/usr/bin/env python3
"""把 build/x86_64/image 做成一個 multiboot 檔，讓 GRUB（BIOS）直接開 Zeton，不經過 UEFI loader。只給 scripts/test-bochs.sh 用。

Bochs 沒有現成的 UEFI 韌體，所以這裡代替 loader：所有東西照實體位址排好，連頁表和 BootInfo 都先算好，開機碼只要進長模式再跳過去。
BootInfo 的位置要和 include/zeton/boot_info.h 一致。
  mkmultiboot.py <image 目錄> <輸出> <RAM MB> <TSC Hz>
"""
import json, os, struct, subprocess, sys, tempfile

image, out, ram, hz = sys.argv[1], sys.argv[2], int(sys.argv[3]) << 20, int(sys.argv[4])
BASE, PT = 0x100000, 0x101000
page = lambda v: (v + 4095) & ~4095
mem = bytearray()
def put(pa, data):
    end = pa - BASE + len(data)
    if len(mem) < end: mem.extend(bytes(end - len(mem)))
    mem[pa - BASE:end] = data

read = lambda n: open(os.path.join(image, n), 'rb').read()
man = json.loads(read('manifest.json'))
elf = read(man['kernel'])
entry, phoff, phnum = struct.unpack_from('<Q', elf, 24)[0], struct.unpack_from('<Q', elf, 32)[0], struct.unpack_from('<H', elf, 56)[0]
lo, hi = 1 << 62, 0
for i in range(phnum):
    t, _, off, _, pa, fsz, msz, _ = struct.unpack_from('<IIQQQQQQ', elf, phoff + 56 * i)
    if t != 1 or not msz: continue
    put(pa, elf[off:off + fsz] + bytes(msz - fsz))
    lo, hi = min(lo, pa), max(hi, pa + msz)
info = page(hi); cur = page(info + 10392); mods = []
for path, name in [(m, m.removeprefix('modules/')) for m in man['modules']] + [(man['statemap'], 'kernel.statemap')]:
    b = read(path); put(cur, b); mods.append((cur, len(b), name.encode())); cur = page(cur + max(len(b), 1))

regions = [(0, BASE, 1), (BASE, lo - BASE, 5), (lo, page(hi) - lo, 6), (info, cur - info, 7), (cur, ram - cur, 0), (0xFEC00000, 4096, 4), (0xFEE00000, 4096, 4)]
bi = bytearray(10392)
struct.pack_into('<QII', bi, 0, 0x5A45544F4E4F5331, 2, 0)
struct.pack_into('<II', bi, 56, len(regions), len(mods))
for i, (b, n, t) in enumerate(regions): struct.pack_into('<QQI', bi, 64 + 24 * i, b, n // 4096, t)
for i, (b, n, name) in enumerate(mods): struct.pack_into('<QQ48s', bi, 6208 + 64 * i, b, n, name)
struct.pack_into('<QQ', bi, 10304, 0, lo)
struct.pack_into('<IIQQQQQIIII', bi, 10328, 1, 1, 0x3F8, 0xFEE00000, 0xFEC00000, 0, hz, 0, 4, 0, 0)
put(info, bytes(bi))
# 低 4 GB 恆等對映，2 MB 頁
put(PT, struct.pack('<Q', PT + 0x1000 | 3)); put(PT + 0x1000, b''.join(struct.pack('<Q', PT + 0x2000 + i * 0x1000 | 3) for i in range(4)))
put(PT + 0x2000, b''.join(struct.pack('<Q', i << 21 | 0x83) for i in range(2048)))
if lo < PT + 0x6000: sys.exit('kernel 的位址太低，和開機碼重疊')

asm = f'''
    .code32
    .org 0
    .long 0x1BADB002, 0x10000, -(0x1BADB002 + 0x10000), {BASE}, {BASE}, {BASE + len(mem)}, 0, {BASE + 0x40}
    .org 0x40
    cli
    mov ${PT}, %eax
    mov %eax, %cr3
    mov $0xA0, %eax
    mov %eax, %cr4
    mov $0xC0000080, %ecx
    rdmsr
    or $0x100, %eax
    wrmsr
    mov $0x80010033, %eax
    mov %eax, %cr0
    lgdt {BASE + 0x118}
    ljmp $8, ${BASE + 0xC0}
    .org 0xC0
    .code64
    mov $16, %eax
    mov %eax, %ds
    mov %eax, %es
    mov %eax, %ss
    movabs ${info}, %rdi
    movabs ${entry}, %rax
    jmp *%rax
    .org 0x100
    .quad 0, 0x00AF9A000000FFFF, 0x00CF92000000FFFF
    .word 23
    .quad {BASE + 0x100}
'''
with tempfile.TemporaryDirectory() as d:
    open(d + '/a.S', 'w').write(asm)
    subprocess.run(['clang', '--target=x86_64-unknown-none-elf', '-c', d + '/a.S', '-o', d + '/a.o'], check=True)
    subprocess.run(['llvm-objcopy' if subprocess.run(['which', 'llvm-objcopy'], capture_output=True).returncode == 0 else 'objcopy', '-O', 'binary', '-j', '.text', d + '/a.o', d + '/a.bin'], check=True)
    put(BASE, open(d + '/a.bin', 'rb').read())
open(out, 'wb').write(mem)
