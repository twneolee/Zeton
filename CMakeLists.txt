# NovaOS — 頂層建置
#
# 需求：LLVM/clang（含 lld）、CMake ≥ 3.20、Ninja（建議）
# 設定：cmake -S . -B build/x86_64 -G Ninja -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_ASM_COMPILER=clang -DNOVA_ARCH=x86_64
# 建置：cmake --build build/x86_64
#   x86_64  → build/x86_64/esp/：直接給 QEMU 當作 FAT 開機碟（UEFI）
#   每個架構 → build/<arch>/image/：kernel.elf + kernel.statemap + modules/*.scxml + manifest.json，
#             給 NovaOS 模擬器（emulator/，「載入 NovaOS」）直接開機（riscv64 與 PC x86_64 平台）
# （scripts/build.ps1 -Arch <arch> 會用 build/<arch>）
#
# 編譯交給 CMake（object library），連結用 add_custom_command 直接呼叫 lld，
# 避免主機平台（Windows / Linux）的預設連結旗標混進 freestanding 映像。

cmake_minimum_required(VERSION 3.20)
project(NovaOS VERSION 0.1.0 LANGUAGES C CXX ASM)

set(NOVA_ARCH "x86_64" CACHE STRING "目標架構：x86_64 | aarch64 | riscv64")
set_property(CACHE NOVA_ARCH PROPERTY STRINGS x86_64 aarch64 riscv64)

if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  message(FATAL_ERROR "NovaOS 需要 clang/clang++（目前：${CMAKE_CXX_COMPILER_ID}）")
endif()

if(NOT NOVA_ARCH MATCHES "^(x86_64|riscv64)$")
  message(FATAL_ERROR "NOVA_ARCH=${NOVA_ARCH} 尚未實作，目前有 x86_64、riscv64。見 kernel/arch/${NOVA_ARCH}/README.md")
endif()

# lld 的兩種前端：PE/COFF（UEFI）與 ELF（kernel）
find_program(NOVA_LLD_LINK NAMES lld-link REQUIRED)
find_program(NOVA_LD_LLD NAMES ld.lld REQUIRED)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(NOVA_COMMON_FLAGS
  -ffreestanding -fno-exceptions -fno-rtti -fno-stack-protector
  -fno-builtin -Wall -Wextra -O2 -g0)

set(NOVA_ESP_DIR "${CMAKE_BINARY_DIR}/esp")

# 主機端工具（J.A.R.V.I.S/tools）：用主機預設目標編譯，不套用 freestanding 旗標
set(NOVA_TOOLS_DIR ${CMAKE_SOURCE_DIR}/../tools CACHE PATH "J.A.R.V.I.S/tools 目錄")
set(NOVA_OS_INCLUDE_DIR ${CMAKE_SOURCE_DIR}/include)
add_subdirectory(${NOVA_TOOLS_DIR}/statemap ${CMAKE_BINARY_DIR}/tools/statemap)

if(NOVA_ARCH STREQUAL "x86_64")
  add_subdirectory(boot/uefi)  # riscv64 目前由模擬器 / OpenSBI 直接載入 kernel，沒有 UEFI loader
endif()
add_subdirectory(kernel)

set(NOVA_SCXML_MODULES
  ${CMAKE_SOURCE_DIR}/kernel/kernel.scxml
  ${CMAKE_SOURCE_DIR}/services/gfx/gfx.scxml
  ${CMAKE_SOURCE_DIR}/services/net/net.scxml
  ${CMAKE_SOURCE_DIR}/ai/monitor-a/monitor-a.scxml
  ${CMAKE_SOURCE_DIR}/ai/monitor-b/monitor-b.scxml
  ${CMAKE_SOURCE_DIR}/ai/balancer/balancer.scxml)

if(NOVA_ARCH STREQUAL "x86_64")
# ---- ESP 目錄（QEMU: -drive format=raw,file=fat:rw:build/x86_64/esp）----
add_custom_target(esp ALL
  COMMAND ${CMAKE_COMMAND} -E make_directory ${NOVA_ESP_DIR}/EFI/BOOT ${NOVA_ESP_DIR}/NovaOS/modules
  COMMAND ${CMAKE_COMMAND} -E copy ${NOVA_LOADER_EFI} ${NOVA_ESP_DIR}/EFI/BOOT/BOOTX64.EFI
  COMMAND ${CMAKE_COMMAND} -E copy ${NOVA_KERNEL_ELF} ${NOVA_ESP_DIR}/NovaOS/kernel.elf
  COMMAND ${CMAKE_COMMAND} -E copy ${NOVA_KERNEL_STATEMAP} ${NOVA_ESP_DIR}/NovaOS/kernel.statemap
  COMMAND ${CMAKE_COMMAND} -E copy ${NOVA_SCXML_MODULES} ${NOVA_ESP_DIR}/NovaOS/modules/
  DEPENDS nova_loader nova_kernel ${NOVA_SCXML_MODULES}
  COMMENT "組裝 ESP：${NOVA_ESP_DIR}")
endif()

# ---- 開機映像目錄（NovaOS 模擬器；x86_64 也有，模擬器的 PC x86_64 平台直接載入）----
set(NOVA_IMAGE_DIR "${CMAKE_BINARY_DIR}/image")
set(_names "")
set(_sources "")
foreach(m ${NOVA_SCXML_MODULES})
  get_filename_component(_n ${m} NAME)
  get_filename_component(_we ${m} NAME_WE)
  list(APPEND _names "\"modules/${_n}\"")
  # 原始檔位置：模擬器「存回原始檔」只會寫入這裡列出的路徑
  list(APPEND _sources "\"${_we}\": \"${m}\"")
endforeach()
list(JOIN _names ", " _names)
list(JOIN _sources ",\n    " _sources)
file(GENERATE OUTPUT ${CMAKE_BINARY_DIR}/manifest.json CONTENT
"{\n  \"arch\": \"${NOVA_ARCH}\",\n  \"kernel\": \"kernel.elf\",\n  \"statemap\": \"kernel.statemap\",\n  \"modules\": [${_names}],\n  \"sources\": {\n    ${_sources}\n  }\n}\n")
add_custom_target(image ALL
  COMMAND ${CMAKE_COMMAND} -E make_directory ${NOVA_IMAGE_DIR}/modules
  COMMAND ${CMAKE_COMMAND} -E copy ${NOVA_KERNEL_ELF} ${NOVA_KERNEL_STATEMAP} ${CMAKE_BINARY_DIR}/manifest.json ${NOVA_IMAGE_DIR}/
  COMMAND ${CMAKE_COMMAND} -E copy ${NOVA_SCXML_MODULES} ${NOVA_IMAGE_DIR}/modules/
  DEPENDS nova_kernel ${NOVA_SCXML_MODULES}
  COMMENT "組裝開機映像：${NOVA_IMAGE_DIR}")
