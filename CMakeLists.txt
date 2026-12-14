# Wuji — 頂層建置
#
# 需求：LLVM/clang（含 lld）、CMake ≥ 3.20、Ninja（建議）
# 設定：cmake -S . -B build/x86_64 -G Ninja -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_ASM_COMPILER=clang -DWUJI_ARCH=x86_64
# 建置：cmake --build build/x86_64
#   每個架構 → build/<arch>/esp/：EFI/BOOT/BOOT{X64,AA64,RISCV64}.EFI + Wuji/，直接給 QEMU 當作 FAT 開機碟（UEFI）
#   每個架構 → build/<arch>/image/：kernel.elf + kernel.statemap + modules/*.scxml + manifest.json，
#             給 Wuji 模擬器（emulator/，「載入 Wuji」）直接開機（riscv64、ARM64 virt 與 PC x86_64 平台）
# （scripts/build.ps1 -Arch <arch> 會用 build/<arch>）
#
# 編譯交給 CMake（object library），連結用 add_custom_command 直接呼叫 lld，
# 避免主機平台（Windows / Linux）的預設連結旗標混進 freestanding 映像。

cmake_minimum_required(VERSION 3.20)
project(Wuji VERSION 0.1.0 LANGUAGES C CXX ASM)

set(WUJI_ARCH "x86_64" CACHE STRING "目標架構：x86_64 | aarch64 | riscv64")
set_property(CACHE WUJI_ARCH PROPERTY STRINGS x86_64 aarch64 riscv64)

if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  message(FATAL_ERROR "Wuji 需要 clang/clang++（目前：${CMAKE_CXX_COMPILER_ID}）")
endif()

if(NOT WUJI_ARCH MATCHES "^(x86_64|aarch64|riscv64)$")
  message(FATAL_ERROR "WUJI_ARCH=${WUJI_ARCH} 不支援：x86_64、aarch64、riscv64")
endif()

# lld 的兩種前端：PE/COFF（UEFI）與 ELF（kernel）
find_program(WUJI_LLD_LINK NAMES lld-link REQUIRED)
find_program(WUJI_LD_LLD NAMES ld.lld REQUIRED)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(WUJI_COMMON_FLAGS
  -ffreestanding -fno-exceptions -fno-rtti -fno-stack-protector
  -fno-builtin -Wall -Wextra -O2 -g0)

set(WUJI_ESP_DIR "${CMAKE_BINARY_DIR}/esp")

# 主機端工具（J.A.R.V.I.S/tools）：用主機預設目標編譯，不套用 freestanding 旗標
set(WUJI_TOOLS_DIR ${CMAKE_SOURCE_DIR}/../tools CACHE PATH "J.A.R.V.I.S/tools 目錄")
set(WUJI_OS_INCLUDE_DIR ${CMAKE_SOURCE_DIR}/include)
add_subdirectory(${WUJI_TOOLS_DIR}/statemap ${CMAKE_BINARY_DIR}/tools/statemap)
add_subdirectory(${WUJI_TOOLS_DIR}/elf2efi ${CMAKE_BINARY_DIR}/tools/elf2efi)  # riscv64 loader：ELF → PE32+

add_subdirectory(boot/uefi)   # BOOTX64.EFI / BOOTAA64.EFI / BOOTRISCV64.EFI
add_subdirectory(kernel)

set(WUJI_SCXML_MODULES
  ${CMAKE_SOURCE_DIR}/kernel/kernel.scxml
  ${CMAKE_SOURCE_DIR}/services/gfx/gfx.scxml
  ${CMAKE_SOURCE_DIR}/services/net/net.scxml
  ${CMAKE_SOURCE_DIR}/ai/yang/yang.scxml
  ${CMAKE_SOURCE_DIR}/ai/yin/yin.scxml
  ${CMAKE_SOURCE_DIR}/ai/taiji/taiji.scxml)

# ---- ESP 目錄（QEMU: -drive format=raw,file=fat:rw:build/<arch>/esp；scripts/run-qemu.*）----
add_custom_target(esp ALL
  COMMAND ${CMAKE_COMMAND} -E make_directory ${WUJI_ESP_DIR}/EFI/BOOT ${WUJI_ESP_DIR}/EFI/Wuji ${WUJI_ESP_DIR}/Wuji/modules
  COMMAND ${CMAKE_COMMAND} -E copy ${WUJI_LOADER_EFI} ${WUJI_ESP_DIR}/EFI/BOOT/${WUJI_LOADER_EFI_NAME}
  COMMAND ${CMAKE_COMMAND} -E copy ${WUJI_BOOTMGR_EFI} ${WUJI_ESP_DIR}/EFI/Wuji/bootmgr.efi
  COMMAND ${CMAKE_COMMAND} -E copy ${WUJI_KERNEL_ELF} ${WUJI_ESP_DIR}/Wuji/kernel.elf
  COMMAND ${CMAKE_COMMAND} -E copy ${WUJI_KERNEL_STATEMAP} ${WUJI_ESP_DIR}/Wuji/kernel.statemap
  COMMAND ${CMAKE_COMMAND} -E copy ${WUJI_SCXML_MODULES} ${WUJI_ESP_DIR}/Wuji/modules/
  DEPENDS wuji_loader wuji_bootmgr wuji_kernel ${WUJI_SCXML_MODULES}
  COMMENT "組裝 ESP：${WUJI_ESP_DIR}")

# ---- 開機映像目錄（Wuji 模擬器；x86_64 也有，模擬器的 PC x86_64 平台直接載入）----
set(WUJI_IMAGE_DIR "${CMAKE_BINARY_DIR}/image")
set(_names "")
set(_sources "")
foreach(m ${WUJI_SCXML_MODULES})
  get_filename_component(_n ${m} NAME)
  get_filename_component(_we ${m} NAME_WE)
  list(APPEND _names "\"modules/${_n}\"")
  # 原始檔位置：模擬器「存回原始檔」只會寫入這裡列出的路徑
  list(APPEND _sources "\"${_we}\": \"${m}\"")
endforeach()
list(JOIN _names ", " _names)
list(JOIN _sources ",\n    " _sources)
file(GENERATE OUTPUT ${CMAKE_BINARY_DIR}/manifest.json CONTENT
"{\n  \"arch\": \"${WUJI_ARCH}\",\n  \"kernel\": \"kernel.elf\",\n  \"statemap\": \"kernel.statemap\",\n  \"modules\": [${_names}],\n  \"sources\": {\n    ${_sources}\n  }\n}\n")
add_custom_target(image ALL
  COMMAND ${CMAKE_COMMAND} -E make_directory ${WUJI_IMAGE_DIR}/modules
  COMMAND ${CMAKE_COMMAND} -E copy ${WUJI_KERNEL_ELF} ${WUJI_KERNEL_STATEMAP} ${CMAKE_BINARY_DIR}/manifest.json ${WUJI_IMAGE_DIR}/
  COMMAND ${CMAKE_COMMAND} -E copy ${WUJI_SCXML_MODULES} ${WUJI_IMAGE_DIR}/modules/
  DEPENDS wuji_kernel ${WUJI_SCXML_MODULES}
  COMMENT "組裝開機映像：${WUJI_IMAGE_DIR}")
