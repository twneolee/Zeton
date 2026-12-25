// Zeton UEFI Loader — 看著韌體的 ExitBootServices（watch_x86_64.cpp）
#pragma once
#include "loader.h"

namespace uefi::watch {
constexpr EFI_STATUS kStopped = ~0ull;                     // 韌體沒有回來（卡住或出錯），被打斷了
void prepare(EFI_BOOT_SERVICES* bs, uint64_t clock_hz);    // 記下韌體有哪些模組；要在拿記憶體地圖以前
EFI_STATUS exit_boot_services(EFI_BOOT_SERVICES* bs, EFI_HANDLE image, UINTN key, uint64_t hpet);
void note(const char* text);                               // 離開韌體以後在畫面上寫一行
} // namespace uefi::watch
