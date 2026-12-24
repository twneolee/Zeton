// Zeton kernel — 執行 kernel.scxml（class kernel，kernel.cpp），到了 idle 就交給 bdm，不會回來
#pragma once
#include <zeton/boot_info.h>

[[noreturn]] void kernel_run(const zeton::BootInfo& boot);
