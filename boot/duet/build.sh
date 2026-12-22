#!/bin/sh
# 重新組譯 Zeton DUET 的開機磁區（需要 nasm；macOS：brew install nasm）。產物 *.bin 進 git，平常建置不需要 nasm。
set -e
cd "$(dirname "$0")"
nasm -f bin -o boot0.bin boot0.asm             # 440 bytes：MBR 開機程式
nasm -f bin -o boot1f32.bin boot1f32.asm       # 512 bytes：FAT32 開機磁區
nasm -f bin -o stage-test.bin stage-test.asm   # 第三段的測試程式
ls -l boot0.bin boot1f32.bin stage-test.bin
