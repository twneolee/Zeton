# NovaOS kernel → kernel.elf（ELF64，freestanding）
set(NOVA_KERNEL_TARGET ${NOVA_ARCH}-unknown-elf)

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
  arch/${NOVA_ARCH}/entry.S
  arch/${NOVA_ARCH}/arch.cpp)

add_library(nova_kernel_obj OBJECT ${KERNEL_CORE_SOURCES} ${KERNEL_ARCH_SOURCES})
target_include_directories(nova_kernel_obj PRIVATE
  ${CMAKE_SOURCE_DIR}/include
  ${CMAKE_SOURCE_DIR}/libs/scxml/include
  ${CMAKE_CURRENT_SOURCE_DIR}/include)
if(NOVA_ARCH STREQUAL "x86_64")
  set(NOVA_ARCH_FLAGS -mno-red-zone -mcmodel=small -mno-sse -mno-sse2 -mno-mmx -mno-80387)
  set(NOVA_ARCH_ASM_FLAGS "")
elseif(NOVA_ARCH STREQUAL "riscv64")
  # rv64im：不用 A / C 擴充，NovaOS 模擬器的 RV64 核心可直接執行；medany：可放在 0x8020_0000
  set(NOVA_ARCH_FLAGS -march=rv64im -mabi=lp64 -mcmodel=medany -mno-relax)
  set(NOVA_ARCH_ASM_FLAGS -march=rv64im -mabi=lp64 -mno-relax)
endif()

target_compile_options(nova_kernel_obj PRIVATE
  --target=${NOVA_KERNEL_TARGET}
  $<$<COMPILE_LANGUAGE:ASM>:${NOVA_ARCH_ASM_FLAGS}>
  $<$<COMPILE_LANGUAGE:CXX>:${NOVA_COMMON_FLAGS}>
  $<$<COMPILE_LANGUAGE:CXX>:-fno-pic -fno-threadsafe-statics ${NOVA_ARCH_FLAGS}>)

set(NOVA_KERNEL_LD ${CMAKE_CURRENT_SOURCE_DIR}/arch/${NOVA_ARCH}/linker.ld)
set(NOVA_KERNEL_ELF ${CMAKE_BINARY_DIR}/kernel.elf)
set(NOVA_KERNEL_ELF ${NOVA_KERNEL_ELF} PARENT_SCOPE)

add_custom_command(
  OUTPUT ${NOVA_KERNEL_ELF}
  COMMAND ${NOVA_LD_LLD} -nostdlib -static -z max-page-size=0x1000
          -T ${NOVA_KERNEL_LD} -o ${NOVA_KERNEL_ELF} $<TARGET_OBJECTS:nova_kernel_obj>
  DEPENDS nova_kernel_obj $<TARGET_OBJECTS:nova_kernel_obj> ${NOVA_KERNEL_LD}
  COMMAND_EXPAND_LISTS
  COMMENT "連結 kernel：kernel.elf")

# state ↔ 位址對照表（tools/statemap）
set(NOVA_KERNEL_STATEMAP ${CMAKE_BINARY_DIR}/kernel.statemap)
set(NOVA_KERNEL_STATEMAP ${NOVA_KERNEL_STATEMAP} PARENT_SCOPE)
add_custom_command(
  OUTPUT ${NOVA_KERNEL_STATEMAP} ${CMAKE_BINARY_DIR}/kernel.statemap.txt
  COMMAND $<TARGET_FILE:nova-statemap> ${NOVA_KERNEL_ELF} -o ${NOVA_KERNEL_STATEMAP}
          --txt ${CMAKE_BINARY_DIR}/kernel.statemap.txt
  DEPENDS ${NOVA_KERNEL_ELF} nova-statemap
  COMMENT "產生 kernel.statemap")

add_custom_target(nova_kernel DEPENDS ${NOVA_KERNEL_ELF} ${NOVA_KERNEL_STATEMAP})
