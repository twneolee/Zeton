# tools/statemap — zeton-statemap

從 `kernel.elf` 的 section 表產生 `kernel.statemap`：每個 SCXML state 的程式 / 資料位址範圍。
kernel 用它把例外時的 PC 或存取位址對回「哪個模組的哪個 state」，給 AI supervisor 做故障定位。

```
zeton-statemap build/kernel.elf -o build/kernel.statemap --txt build/kernel.statemap.txt
```

`os` 的 CMake 建置會自動編譯並在連結 kernel 後執行它，結果放進 `build/esp/Zeton/kernel.statemap`。

section 命名慣例與巨集見 `os/include/zeton/state_section.h`，檔案格式見 `os/include/zeton/statemap.h`。
