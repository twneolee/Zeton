# Zeton init → z-init.elf（使用者空間的第一支程式）
set(ZETON_USER_INCLUDES ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/libs/sys/include)
# 和 kernel 一樣只用整數：核心還不替執行緒保存浮點暫存器
if(ZETON_ARCH STREQUAL "x86_64")
  set(_flags -mno-sse -mno-sse2 -mno-mmx -mno-80387)
  set(_asm_flags "")
elseif(ZETON_ARCH STREQUAL "aarch64")
  set(_flags -mcpu=cortex-a53 -mgeneral-regs-only)
  set(_asm_flags -mcpu=cortex-a53)
else()
  set(_flags -march=rv64im -mabi=lp64 -mcmodel=medany -mno-relax)
  set(_asm_flags -march=rv64im -mabi=lp64 -mno-relax)
endif()

add_library(zeton_init_obj OBJECT ${CMAKE_SOURCE_DIR}/libs/sys/start.S init.cpp)
target_include_directories(zeton_init_obj PRIVATE ${ZETON_USER_INCLUDES})
target_compile_options(zeton_init_obj PRIVATE
  --target=${ZETON_ARCH}-unknown-elf
  $<$<COMPILE_LANGUAGE:ASM>:${_asm_flags}>
  $<$<COMPILE_LANGUAGE:CXX>:${ZETON_COMMON_FLAGS}>
  $<$<COMPILE_LANGUAGE:CXX>:-fno-pic -fno-threadsafe-statics ${_flags}>)

set(ZETON_INIT_ELF ${CMAKE_BINARY_DIR}/z-init.elf)
set(ZETON_INIT_ELF ${ZETON_INIT_ELF} PARENT_SCOPE)
add_custom_command(
  OUTPUT ${ZETON_INIT_ELF}
  COMMAND ${ZETON_LD_LLD} -nostdlib -static -z max-page-size=0x1000 -z noexecstack
          -T ${CMAKE_SOURCE_DIR}/libs/sys/user.ld -o ${ZETON_INIT_ELF} $<TARGET_OBJECTS:zeton_init_obj>
  DEPENDS zeton_init_obj $<TARGET_OBJECTS:zeton_init_obj> ${CMAKE_SOURCE_DIR}/libs/sys/user.ld
  COMMAND_EXPAND_LISTS
  COMMENT "連結 z-init.elf")
add_custom_target(zeton_init DEPENDS ${ZETON_INIT_ELF})
