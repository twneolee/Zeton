# Zeton — 頂層建置
#
# 需求：LLVM/clang（含 lld）、CMake ≥ 3.20、Ninja（建議）
# 設定：cmake -S . -B build/x86_64 -G Ninja -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_ASM_COMPILER=clang -DZETON_ARCH=x86_64
# 建置：cmake --build build/x86_64
#   每個架構 → build/<arch>/esp/：EFI/BOOT/BOOT{X64,AA64,RISCV64}.EFI + Zeton/，直接給 QEMU 當作 FAT 開機碟（UEFI）
#   每個架構 → build/<arch>/image/：kernel.elf + kernel.statemap + z-init.elf + modules/*.scxml + manifest.json，
#             給 Zeton 模擬器（J.A.R.V.I.S 的 emulator/，「載入 Zeton」）直接開機（riscv64、ARM64 virt 與 PC x86_64 平台）
# （scripts/build.ps1 -Arch <arch> 會用 build/<arch>）
#
# 編譯交給 CMake（object library），連結用 add_custom_command 直接呼叫 lld，
# 避免主機平台（Windows / Linux）的預設連結旗標混進 freestanding 映像。

cmake_minimum_required(VERSION 3.20)
project(Zeton VERSION 0.1.0 LANGUAGES C CXX ASM)

set(ZETON_ARCH "x86_64" CACHE STRING "目標架構：x86_64 | aarch64 | riscv64")
set_property(CACHE ZETON_ARCH PROPERTY STRINGS x86_64 aarch64 riscv64)

if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  message(FATAL_ERROR "Zeton 需要 clang/clang++（目前：${CMAKE_CXX_COMPILER_ID}）")
endif()

if(NOT ZETON_ARCH MATCHES "^(x86_64|aarch64|riscv64)$")
  message(FATAL_ERROR "ZETON_ARCH=${ZETON_ARCH} 不支援：x86_64、aarch64、riscv64")
endif()

# lld 的兩種前端：PE/COFF（UEFI）與 ELF（kernel）
find_program(ZETON_LLD_LINK NAMES lld-link REQUIRED)
find_program(ZETON_LD_LLD NAMES ld.lld REQUIRED)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(ZETON_COMMON_FLAGS
  -ffreestanding -fno-exceptions -fno-rtti -fno-stack-protector
  -fno-builtin -Wall -Wextra -O2 -g0)

# 出貨版：核心裡沒有 bdm、trace、命令信箱，程式頁不給人改（沒有中斷點、不能換狀態圖）；兩隻 z-init 都死就重開機
option(ZETON_RELEASE "出貨版" OFF)
if(ZETON_RELEASE)
  list(APPEND ZETON_COMMON_FLAGS -DZETON_RELEASE)
endif()

set(ZETON_ESP_DIR "${CMAKE_BINARY_DIR}/esp")

# 主機端工具（tools/）：用主機預設目標編譯，不套用 freestanding 旗標
set(ZETON_TOOLS_DIR ${CMAKE_SOURCE_DIR}/tools CACHE PATH "主機端工具的目錄")
set(ZETON_OS_INCLUDE_DIR ${CMAKE_SOURCE_DIR}/include)
add_subdirectory(${ZETON_TOOLS_DIR}/statemap ${CMAKE_BINARY_DIR}/tools/statemap)
add_subdirectory(${ZETON_TOOLS_DIR}/elf2efi ${CMAKE_BINARY_DIR}/tools/elf2efi)  # riscv64 loader：ELF → PE32+

add_subdirectory(${ZETON_TOOLS_DIR}/states ${CMAKE_BINARY_DIR}/tools/states)    # 螢幕上的 state 清單
add_subdirectory(${ZETON_TOOLS_DIR}/charts ${CMAKE_BINARY_DIR}/tools/charts)    # 螢幕上的流程圖
add_subdirectory(${ZETON_TOOLS_DIR}/scxml-check ${CMAKE_BINARY_DIR}/tools/scxml-check) # 圖和動作對不對得上

# 服務之間的 event 帶什麼（include/zeton/msg/*.proto）→ generated/zeton/messages.h
add_subdirectory(${ZETON_TOOLS_DIR}/messages ${CMAKE_BINARY_DIR}/tools/messages)
set(ZETON_MSG_DIR ${CMAKE_SOURCE_DIR}/include/zeton/msg)
file(GLOB ZETON_MSG_FILES CONFIGURE_DEPENDS ${ZETON_MSG_DIR}/*.proto)
set(ZETON_GENERATED ${CMAKE_BINARY_DIR}/generated)
file(MAKE_DIRECTORY ${ZETON_GENERATED}/zeton)
add_custom_command(OUTPUT ${ZETON_GENERATED}/zeton/messages.h
  COMMAND $<TARGET_FILE:zeton-messages> ${ZETON_MSG_DIR} --lock ${CMAKE_SOURCE_DIR}/include/zeton/messages.lock -o ${ZETON_GENERATED}/zeton/messages.h
  DEPENDS zeton-messages ${ZETON_MSG_FILES} ${CMAKE_SOURCE_DIR}/include/zeton/messages.lock
  COMMENT "產生 zeton/messages.h")
# 請求和回覆（include/zeton/rpc/*.proto，Call 用的）→ generated/zeton/rpc.h
file(GLOB ZETON_RPC_FILES CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/include/zeton/rpc/*.proto)
add_custom_command(OUTPUT ${ZETON_GENERATED}/zeton/rpc.h
  COMMAND $<TARGET_FILE:zeton-messages> --rpc ${CMAKE_SOURCE_DIR}/include/zeton/rpc --lock ${CMAKE_SOURCE_DIR}/include/zeton/rpc.lock -o ${ZETON_GENERATED}/zeton/rpc.h
  DEPENDS zeton-messages ${ZETON_RPC_FILES} ${CMAKE_SOURCE_DIR}/include/zeton/rpc.lock
  COMMENT "產生 zeton/rpc.h")
add_custom_target(zeton_messages_h DEPENDS ${ZETON_GENERATED}/zeton/messages.h ${ZETON_GENERATED}/zeton/rpc.h)

add_subdirectory(boot/uefi)   # BOOTX64.EFI / BOOTAA64.EFI / BOOTRISCV64.EFI
add_subdirectory(kernel)

include(cmake/user.cmake)
add_subdirectory(services/init)
file(MAKE_DIRECTORY ${CMAKE_BINARY_DIR}/services)
set(ZETON_SERVICES_XML ${CMAKE_SOURCE_DIR}/services/services.xml)
zeton_service(z-debugd DIR services/debugd SOURCES debugd.cpp gdb.cpp target.cpp mailbox.cpp serial.cpp flights.cpp CHARTS z-debugd.scxml z-gdb.scxml z-target.scxml z-mailbox.scxml SESSIONS 8)
zeton_service(z-devd DIR services/devd SOURCES devd.cpp probe.cpp tree.cpp CHARTS z-devd.scxml)
zeton_service(z-blkd DIR services/blkd SOURCES blkd.cpp ../../libs/virtio/virtio.cpp CHARTS z-blkd.scxml)
zeton_service(z-fsd DIR services/fsd SOURCES fsd.cpp disk.cpp volume.cpp ../../libs/fat/fat.cpp CHARTS z-fsd.scxml z-disk.scxml z-volume.scxml SESSIONS 9)
zeton_service(z-gfx DIR services/gfx SOURCES gfx.cpp canvas.cpp ../../libs/text/text.cpp CHARTS z-gfx.scxml)
zeton_service(z-chart DIR services/chart SOURCES chart.cpp CHARTS z-chart.scxml)
zeton_service(z-inputd DIR services/inputd SOURCES inputd.cpp keys.cpp virtio.cpp ps2.cpp ../../libs/virtio/virtio.cpp CHARTS z-inputd.scxml z-keys.scxml SESSIONS 3)
zeton_service(z-shell DIR services/shell SOURCES shell.cpp session.cpp files.cpp pane.cpp ../../libs/text/text.cpp CHARTS z-shell.scxml z-session.scxml SESSIONS 4)
zeton_service(z-taiji DIR services/taiji SOURCES taiji.cpp CHARTS z-taiji.scxml)
zeton_service(z-yang DIR services/agent SOURCES agent.cpp CHARTS z-agent.scxml)
zeton_service(z-yin DIR services/agent SOURCES agent.cpp CHARTS z-agent.scxml)
zeton_service(z-demo DIR services/demo SOURCES demo.cpp disktest.cpp ../../libs/fat/fat.cpp CHARTS z-demo.scxml z-demo-steps.scxml)
zeton_service(z-echo DIR services/echo SOURCES echo.cpp CHARTS z-echo.scxml)
zeton_service(z-peer DIR services/peer SOURCES peer.cpp CHARTS z-peer.scxml MESSAGES services/peer/newer) # 測試用：event 的定義比別人新
zeton_service(z-old DIR services/old SOURCES old.cpp CHARTS z-old.scxml INTERPRETER 999)  # 測試用：z-init 要拒絕它
zeton_service(z-extra DIR services/extra SOURCES extra.cpp CHARTS z-extra.scxml MANIFEST manifest.xml MESSAGES services/extra/newer)  # 測試用：不在清單裡，執行中才加入（add、remove）
zeton_state_table()

set(ZETON_SCXML_MODULES ${ZETON_KERNEL_SCXML})   # 出貨版拿掉了 <invoke>，見 kernel/CMakeLists.txt

# ---- ESP 目錄（QEMU: -drive format=raw,file=fat:rw:build/<arch>/esp；scripts/run-qemu.*）----
add_custom_target(esp ALL
  COMMAND ${CMAKE_COMMAND} -E rm -rf ${ZETON_ESP_DIR}/Zeton   # 拿掉的檔案不能留著：核心會照樣載入
  COMMAND ${CMAKE_COMMAND} -E make_directory ${ZETON_ESP_DIR}/EFI/BOOT ${ZETON_ESP_DIR}/EFI/Zeton ${ZETON_ESP_DIR}/Zeton/modules ${ZETON_ESP_DIR}/Zeton/services
  COMMAND ${CMAKE_COMMAND} -E copy ${ZETON_LOADER_EFI} ${ZETON_ESP_DIR}/EFI/BOOT/${ZETON_LOADER_EFI_NAME}
  COMMAND ${CMAKE_COMMAND} -E copy ${ZETON_BOOTMGR_EFI} ${ZETON_ESP_DIR}/EFI/Zeton/bootmgr.efi
  COMMAND ${CMAKE_COMMAND} -E copy ${ZETON_KERNEL_ELF} ${ZETON_ESP_DIR}/Zeton/kernel.elf
  COMMAND ${CMAKE_COMMAND} -E copy ${ZETON_KERNEL_STATEMAP} ${ZETON_ESP_DIR}/Zeton/kernel.statemap
  COMMAND ${CMAKE_COMMAND} -E copy ${ZETON_INIT_ELF} ${ZETON_ESP_DIR}/Zeton/z-init.elf
  COMMAND ${CMAKE_COMMAND} -E copy ${ZETON_SERVICES_XML} ${ZETON_ESP_DIR}/Zeton/services.xml
  COMMAND ${CMAKE_COMMAND} -E copy ${ZETON_SCXML_MODULES} ${ZETON_ESP_DIR}/Zeton/modules/
  COMMAND ${CMAKE_COMMAND} -E copy ${ZETON_SERVICE_FILES} ${ZETON_ESP_DIR}/Zeton/services/
  DEPENDS zeton_loader zeton_bootmgr zeton_kernel zeton_init ${ZETON_SERVICE_TARGETS} ${ZETON_SERVICES_XML} ${ZETON_SCXML_MODULES}
  COMMENT "組裝 ESP：${ZETON_ESP_DIR}")

# ---- 開機映像目錄（Zeton 模擬器；x86_64 也有，模擬器的 PC x86_64 平台直接載入）----
set(ZETON_IMAGE_DIR "${CMAKE_BINARY_DIR}/image")
set(_names "")
set(_sources "")
foreach(m ${ZETON_SCXML_MODULES})
  get_filename_component(_n ${m} NAME)
  get_filename_component(_we ${m} NAME_WE)
  list(APPEND _names "\"modules/${_n}\"")
  # 原始檔位置：模擬器「存回原始檔」只會寫入這裡列出的路徑
  list(APPEND _sources "\"${_we}\": \"${m}\"")
endforeach()
foreach(c ${ZETON_STATE_CHARTS})   # 服務的主圖：<服務>=<檔案>
  string(REPLACE "=" ";" _c ${c})
  list(GET _c 0 _n)
  list(GET _c 1 _f)
  list(APPEND _sources "\"${_n}\": \"${_f}\"")
endforeach()
list(APPEND _names "\"z-init.elf\"" "\"services.xml\"")   # 也是開機檔，只是不是狀態圖
foreach(f ${ZETON_SERVICE_FILES})
  get_filename_component(_n ${f} NAME)
  list(APPEND _names "\"services/${_n}\"")            # 交給 kernel 的名稱要帶著 services/
endforeach()
list(JOIN _names ", " _names)
list(JOIN _sources ",\n    " _sources)
file(GENERATE OUTPUT ${CMAKE_BINARY_DIR}/manifest.json CONTENT
"{\n  \"arch\": \"${ZETON_ARCH}\",\n  \"kernel\": \"kernel.elf\",\n  \"statemap\": \"kernel.statemap\",\n  \"modules\": [${_names}],\n  \"sources\": {\n    ${_sources}\n  }\n}\n")
add_custom_target(image ALL
  COMMAND ${CMAKE_COMMAND} -E rm -rf ${ZETON_IMAGE_DIR}
  COMMAND ${CMAKE_COMMAND} -E make_directory ${ZETON_IMAGE_DIR}/modules ${ZETON_IMAGE_DIR}/services
  COMMAND ${CMAKE_COMMAND} -E copy ${ZETON_KERNEL_ELF} ${ZETON_KERNEL_STATEMAP} ${ZETON_INIT_ELF} ${ZETON_SERVICES_XML} ${CMAKE_BINARY_DIR}/manifest.json ${ZETON_IMAGE_DIR}/
  COMMAND ${CMAKE_COMMAND} -E copy ${ZETON_SERVICE_FILES} ${ZETON_IMAGE_DIR}/services/
  COMMAND ${CMAKE_COMMAND} -E copy ${ZETON_SCXML_MODULES} ${ZETON_IMAGE_DIR}/modules/
  DEPENDS zeton_kernel zeton_init ${ZETON_SERVICE_TARGETS} ${ZETON_SERVICES_XML} ${ZETON_SCXML_MODULES}
  COMMENT "組裝開機映像：${ZETON_IMAGE_DIR}")
