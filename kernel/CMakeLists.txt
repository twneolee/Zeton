# Wuji kernel → kernel.elf（ELF64，freestanding）
set(WUJI_KERNEL_TARGET ${WUJI_ARCH}-unknown-elf)

set(KERNEL_CORE_SOURCES
  core/kmain.cpp
  core/klog.cpp
  core/framebuffer.cpp
  core/ipc.cpp
  core/module_manager.cpp
  core/statemap.cpp
  core/kheap.cpp
  core/trace.cpp
  core/supervisor.cpp
  core/cxxrt.cpp
  ${CMAKE_SOURCE_DIR}/libs/scxml/src/xml.cpp
  ${CMAKE_SOURCE_DIR}/libs/scxml/src/chart.cpp)

set(KERNEL_ARCH_SOURCES
  arch/${WUJI_ARCH}/entry.S
  arch/${WUJI_ARCH}/arch.cpp)

add_library(wuji_kernel_obj OBJECT ${KERNEL_CORE_SOURCES} ${KERNEL_ARCH_SOURCES})
target_include_directories(wuji_kernel_obj PRIVATE
  ${CMAKE_SOURCE_DIR}/include
  ${CMAKE_SOURCE_DIR}/libs/scxml/include
  ${CMAKE_CURRENT_SOURCE_DIR}/include)
if(WUJI_ARCH STREQUAL "x86_64")
  set(WUJI_ARCH_FLAGS -mno-red-zone -mcmodel=small -mno-sse -mno-sse2 -mno-mmx -mno-80387)
  set(WUJI_ARCH_ASM_FLAGS "")
elseif(WUJI_ARCH STREQUAL "aarch64")
  # 不用 FP/SIMD（kernel 不保存 FP 狀態）；MMU 關閉時記憶體是 Device 型別 → 不能非對齊存取
  set(WUJI_ARCH_FLAGS -mcpu=cortex-a53 -mgeneral-regs-only -mstrict-align -mcmodel=small)
  set(WUJI_ARCH_ASM_FLAGS -mcpu=cortex-a53)
elseif(WUJI_ARCH STREQUAL "riscv64")
  # rv64im：不用 A / C 擴充，Wuji 模擬器的 RV64 核心可直接執行；medany：可放在 0x8020_0000
  set(WUJI_ARCH_FLAGS -march=rv64im -mabi=lp64 -mcmodel=medany -mno-relax)
  set(WUJI_ARCH_ASM_FLAGS -march=rv64im -mabi=lp64 -mno-relax)
endif()

target_compile_options(wuji_kernel_obj PRIVATE
  --target=${WUJI_KERNEL_TARGET}
  $<$<COMPILE_LANGUAGE:ASM>:${WUJI_ARCH_ASM_FLAGS}>
  $<$<COMPILE_LANGUAGE:CXX>:${WUJI_COMMON_FLAGS}>
  $<$<COMPILE_LANGUAGE:CXX>:-fno-pic -fno-threadsafe-statics ${WUJI_ARCH_FLAGS}>)

set(WUJI_KERNEL_LD ${CMAKE_CURRENT_SOURCE_DIR}/arch/${WUJI_ARCH}/linker.ld)
set(WUJI_KERNEL_ELF ${CMAKE_BINARY_DIR}/kernel.elf)
set(WUJI_KERNEL_ELF ${WUJI_KERNEL_ELF} PARENT_SCOPE)

add_custom_command(
  OUTPUT ${WUJI_KERNEL_ELF}
  COMMAND ${WUJI_LD_LLD} -nostdlib -static -z max-page-size=0x1000
          -T ${WUJI_KERNEL_LD} -o ${WUJI_KERNEL_ELF} $<TARGET_OBJECTS:wuji_kernel_obj>
  DEPENDS wuji_kernel_obj $<TARGET_OBJECTS:wuji_kernel_obj> ${WUJI_KERNEL_LD}
  COMMAND_EXPAND_LISTS
  COMMENT "連結 kernel：kernel.elf")

# state ↔ 位址對照表（tools/statemap）
set(WUJI_KERNEL_STATEMAP ${CMAKE_BINARY_DIR}/kernel.statemap)
set(WUJI_KERNEL_STATEMAP ${WUJI_KERNEL_STATEMAP} PARENT_SCOPE)
add_custom_command(
  OUTPUT ${WUJI_KERNEL_STATEMAP} ${CMAKE_BINARY_DIR}/kernel.statemap.txt
  COMMAND $<TARGET_FILE:wuji-statemap> ${WUJI_KERNEL_ELF} -o ${WUJI_KERNEL_STATEMAP}
          --txt ${CMAKE_BINARY_DIR}/kernel.statemap.txt
  DEPENDS ${WUJI_KERNEL_ELF} wuji-statemap
  COMMENT "產生 kernel.statemap")

add_custom_target(wuji_kernel DEPENDS ${WUJI_KERNEL_ELF} ${WUJI_KERNEL_STATEMAP})
