# Zeton kernel → kernel.elf（ELF64，freestanding）
set(ZETON_KERNEL_TARGET ${ZETON_ARCH}-unknown-elf)

set(KERNEL_CORE_SOURCES
  core/kmain.cpp
  core/kernel.cpp
  core/early.cpp
  core/mm.cpp
  core/cap.cpp
  core/cap_boot.cpp
  core/objects.cpp
  core/aspace.cpp
  core/thread.cpp
  core/syscall.cpp
  core/init.cpp
  core/selftest.cpp
  core/klog.cpp
  core/framebuffer.cpp
  core/ipc.cpp
  core/irq.cpp
  core/charts.cpp
  core/statemap.cpp
  core/kheap.cpp
  core/trap.cpp
  core/cxxrt.cpp
  ${CMAKE_SOURCE_DIR}/libs/scxml/src/xml.cpp
  ${CMAKE_SOURCE_DIR}/libs/scxml/src/chart.cpp)

# 開發版才有 bdm、trace 裝置和它的命令信箱。出貨版的圖從同一份拿掉 <invoke>
if(ZETON_RELEASE)
  set(ZETON_KERNEL_SCXML ${CMAKE_BINARY_DIR}/kernel.scxml)
  add_custom_command(OUTPUT ${ZETON_KERNEL_SCXML}
    COMMAND ${CMAKE_COMMAND} -DIN=${CMAKE_CURRENT_SOURCE_DIR}/kernel.scxml -DOUT=${ZETON_KERNEL_SCXML} -P ${CMAKE_SOURCE_DIR}/cmake/release-chart.cmake
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/kernel.scxml ${CMAKE_SOURCE_DIR}/cmake/release-chart.cmake
    COMMENT "產生出貨版的 kernel.scxml")
  add_custom_target(zeton_kernel_scxml DEPENDS ${ZETON_KERNEL_SCXML})
else()
  set(ZETON_KERNEL_SCXML ${CMAKE_CURRENT_SOURCE_DIR}/kernel.scxml)
  add_custom_target(zeton_kernel_scxml)
  list(APPEND KERNEL_CORE_SOURCES core/bdm.cpp core/trace.cpp)
endif()
set(ZETON_KERNEL_SCXML ${ZETON_KERNEL_SCXML} PARENT_SCOPE)
get_filename_component(_chart_dir ${ZETON_KERNEL_SCXML} DIRECTORY)

set_source_files_properties(core/bdm.cpp PROPERTIES COMPILE_DEFINITIONS "ZT_CHART_DIR=\"${CMAKE_CURRENT_SOURCE_DIR}\"" OBJECT_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/bdm.scxml)
set_source_files_properties(core/kernel.cpp PROPERTIES COMPILE_DEFINITIONS "ZT_CHART_DIR=\"${_chart_dir}\"" OBJECT_DEPENDS ${ZETON_KERNEL_SCXML})

set(KERNEL_ARCH_SOURCES
  arch/${ZETON_ARCH}/entry.S
  arch/${ZETON_ARCH}/arch.cpp
  arch/${ZETON_ARCH}/irq.cpp)

add_library(zeton_kernel_obj OBJECT ${KERNEL_CORE_SOURCES} ${KERNEL_ARCH_SOURCES})
add_dependencies(zeton_kernel_obj zeton_kernel_scxml)
target_include_directories(zeton_kernel_obj PRIVATE
  ${CMAKE_SOURCE_DIR}/include
  ${CMAKE_SOURCE_DIR}/libs/scxml/include
  ${CMAKE_CURRENT_SOURCE_DIR}/include
  ${CMAKE_CURRENT_SOURCE_DIR}/arch/${ZETON_ARCH}/include)
if(ZETON_ARCH STREQUAL "x86_64")
  set(ZETON_ARCH_FLAGS -mno-red-zone -mcmodel=kernel -mno-sse -mno-sse2 -mno-mmx -mno-80387)
  set(ZETON_ARCH_ASM_FLAGS "")
elseif(ZETON_ARCH STREQUAL "aarch64")
  # 不用 FP/SIMD（kernel 不保存 FP 狀態）；MMU 關閉時記憶體是 Device 型別 → 不能非對齊存取
  set(ZETON_ARCH_FLAGS -mcpu=cortex-a53 -mgeneral-regs-only -mstrict-align -mcmodel=small)
  set(ZETON_ARCH_ASM_FLAGS -mcpu=cortex-a53)
elseif(ZETON_ARCH STREQUAL "riscv64")
  # rv64im：不用 A / C 擴充，Zeton 模擬器的 RV64 核心可直接執行；medany：可放在 0x8020_0000
  set(ZETON_ARCH_FLAGS -march=rv64im -mabi=lp64 -mcmodel=medany -mno-relax)
  set(ZETON_ARCH_ASM_FLAGS -march=rv64im -mabi=lp64 -mno-relax)
endif()

target_compile_options(zeton_kernel_obj PRIVATE
  --target=${ZETON_KERNEL_TARGET}
  $<$<COMPILE_LANGUAGE:ASM>:${ZETON_ARCH_ASM_FLAGS}>
  $<$<COMPILE_LANGUAGE:CXX>:${ZETON_COMMON_FLAGS}>
  $<$<COMPILE_LANGUAGE:CXX>:-fno-pic -fno-threadsafe-statics ${ZETON_ARCH_FLAGS}>)

# early.cpp 在開分頁前的實體位址執行：只能用 PC 相對定址（說明在檔案開頭）
set(_early_flags "-fpie;-fvisibility=hidden;-fno-jump-tables")
if(ZETON_ARCH STREQUAL "x86_64")
  list(APPEND _early_flags -mcmodel=small)
endif()
set_source_files_properties(core/early.cpp PROPERTIES COMPILE_OPTIONS "${_early_flags}")

set(ZETON_KERNEL_LD ${CMAKE_CURRENT_SOURCE_DIR}/arch/${ZETON_ARCH}/linker.ld)
set(ZETON_KERNEL_ELF ${CMAKE_BINARY_DIR}/kernel.elf)
set(ZETON_KERNEL_ELF ${ZETON_KERNEL_ELF} PARENT_SCOPE)

add_custom_command(
  OUTPUT ${ZETON_KERNEL_ELF}
  COMMAND ${ZETON_LD_LLD} -nostdlib -static -z max-page-size=0x1000
          -T ${ZETON_KERNEL_LD} -o ${ZETON_KERNEL_ELF} $<TARGET_OBJECTS:zeton_kernel_obj>
  DEPENDS zeton_kernel_obj $<TARGET_OBJECTS:zeton_kernel_obj> ${ZETON_KERNEL_LD}
  COMMAND_EXPAND_LISTS
  COMMENT "連結 kernel：kernel.elf")

# state ↔ 位址對照表（tools/statemap）
set(ZETON_KERNEL_STATEMAP ${CMAKE_BINARY_DIR}/kernel.statemap)
set(ZETON_KERNEL_STATEMAP ${ZETON_KERNEL_STATEMAP} PARENT_SCOPE)
add_custom_command(
  OUTPUT ${ZETON_KERNEL_STATEMAP} ${CMAKE_BINARY_DIR}/kernel.statemap.txt
  COMMAND $<TARGET_FILE:zeton-scxml-check> --elf ${ZETON_KERNEL_ELF}
  COMMAND $<TARGET_FILE:zeton-statemap> ${ZETON_KERNEL_ELF} -o ${ZETON_KERNEL_STATEMAP}
          --txt ${CMAKE_BINARY_DIR}/kernel.statemap.txt
  DEPENDS ${ZETON_KERNEL_ELF} zeton-statemap zeton-scxml-check
  COMMENT "產生 kernel.statemap")

add_custom_target(zeton_kernel DEPENDS ${ZETON_KERNEL_ELF} ${ZETON_KERNEL_STATEMAP})
