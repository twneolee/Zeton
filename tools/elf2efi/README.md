# zeton-elf2efi

把 PIE ELF64 轉成 UEFI 應用程式（PE32+）。Zeton 的 riscv64 UEFI loader（`BOOTRISCV64.EFI`）用它，
因為 lld-link 不支援 RISC-V 的 PE/COFF。

```
zeton-elf2efi <in.elf> -o <out.efi> [--subsystem 10]
```

- 輸入：ld.lld `-pie --no-dynamic-linker` 連結、沒有外部符號；每個 PT_LOAD 從 4 KiB 邊界開始、位址 ≥ 0x1000
  （見 `os/boot/uefi/efi-riscv64.ld`）；動態重定位只能是 `R_*_RELATIVE`（x86_64、aarch64、riscv64 都認得）
- 輸出：ImageBase 0、SectionAlignment 0x1000、FileAlignment 0x200；每個 PT_LOAD 一個 section，
  RELATIVE 重定位的值（addend）寫進映像、位址列成 `.reloc` 的 DIR64，韌體載入時加上實際位址
- 由 `os/CMakeLists.txt` 引入（主機編譯器），也可單獨建置：`cmake -S tools/elf2efi -B build/elf2efi && cmake --build build/elf2efi`

驗證：`emulator/tests/zeton-uefi.test.mjs` 在模擬器的 RISC-V 核心上載入轉出來的 PE、套用重定位、跑到 kernel。
