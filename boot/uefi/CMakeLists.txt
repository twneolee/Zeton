# Wuji UEFI Loader → BOOTX64.EFI / BOOTAA64.EFI / BOOTRISCV64.EFI（PE32+，EFI application）
#
#   x86_64、aarch64：clang --target=<arch>-unknown-windows 編譯，lld-link 直接連結成 PE32+
#   riscv64：lld-link 不支援 RISC-V → clang --target=riscv64-unknown-elf -fpie 編譯、ld.lld -pie 連結成 ELF，
#            再用 tools/elf2efi（wuji-elf2efi）轉成 PE32+
#
# 開機流程的狀態圖 boot/scxml/loader.scxml 在設定時轉成 C 陣列內嵌（改了會自動重新設定）。

set(WUJI_LOADER_SCXML ${CMAKE_SOURCE_DIR}/boot/scxml/loader.scxml)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${WUJI_LOADER_SCXML})
file(READ ${WUJI_LOADER_SCXML} _hex HEX)
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," _hex "${_hex}")
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/loader_scxml.inc
  "// 由 boot/scxml/loader.scxml 產生（boot/uefi/CMakeLists.txt），請勿手改\nstatic const unsigned char kEmbeddedLoaderScxml[] = {${_hex}0x00};\n")

set(WUJI_LOADER_SOURCES
  main.cpp console.cpp splash.cpp rt.cpp
  ${CMAKE_SOURCE_DIR}/libs/scxml/src/xml.cpp
  ${CMAKE_SOURCE_DIR}/libs/scxml/src/chart.cpp)

if(WUJI_ARCH STREQUAL "x86_64")
  set(_target x86_64-unknown-windows)
  set(_efi_name BOOTX64.EFI)
  list(APPEND WUJI_LOADER_SOURCES arch_x86_64.cpp)
  set(_flags -mno-red-zone -mno-stack-arg-probe -fno-pic)
  set(_asm_flags "")
elseif(WUJI_ARCH STREQUAL "aarch64")
  set(_target aarch64-unknown-windows)
  set(_efi_name BOOTAA64.EFI)
  list(APPEND WUJI_LOADER_SOURCES arch_aarch64.S)
  set(_flags -mno-stack-arg-probe -fno-pic -mgeneral-regs-only)
  set(_asm_flags "")
else()
  set(_target riscv64-unknown-elf)
  set(_efi_name BOOTRISCV64.EFI)
  list(APPEND WUJI_LOADER_SOURCES arch_riscv64.S)
  # rv64im：和 kernel 一樣不用 A／C（Wuji 模擬器的 RV64 核心也能跑）；PIE、hidden：只產生 RELATIVE 重定位
  set(_flags -march=rv64im -mabi=lp64 -mcmodel=medany -mno-relax -fpie -fvisibility=hidden)
  set(_asm_flags -march=rv64im -mabi=lp64 -mno-relax)
endif()

add_library(wuji_loader_obj OBJECT ${WUJI_LOADER_SOURCES})
target_include_directories(wuji_loader_obj PRIVATE
  ${CMAKE_SOURCE_DIR}/include
  ${CMAKE_SOURCE_DIR}/libs/scxml/include
  ${CMAKE_CURRENT_SOURCE_DIR}
  ${CMAKE_CURRENT_BINARY_DIR})
target_compile_options(wuji_loader_obj PRIVATE
  --target=${_target}
  $<$<COMPILE_LANGUAGE:CXX>:${WUJI_COMMON_FLAGS} -fshort-wchar -fno-threadsafe-statics ${_flags}>
  $<$<COMPILE_LANGUAGE:ASM>:${_asm_flags}>)

set(WUJI_LOADER_EFI ${CMAKE_BINARY_DIR}/${_efi_name})
set(WUJI_LOADER_EFI ${WUJI_LOADER_EFI} PARENT_SCOPE)
set(WUJI_LOADER_EFI_NAME ${_efi_name} PARENT_SCOPE)

if(WUJI_ARCH STREQUAL "riscv64")
  set(_elf ${CMAKE_BINARY_DIR}/BOOTRISCV64.elf)
  set(_ld ${CMAKE_CURRENT_SOURCE_DIR}/efi-riscv64.ld)
  add_custom_command(
    OUTPUT ${WUJI_LOADER_EFI}
    COMMAND ${WUJI_LD_LLD} -pie --no-dynamic-linker --hash-style=sysv -nostdlib -z norelro -z max-page-size=0x1000 --no-relax
            -T ${_ld} -o ${_elf} $<TARGET_OBJECTS:wuji_loader_obj>
    COMMAND wuji-elf2efi ${_elf} -o ${WUJI_LOADER_EFI}
    DEPENDS wuji_loader_obj $<TARGET_OBJECTS:wuji_loader_obj> ${_ld} wuji-elf2efi
    COMMAND_EXPAND_LISTS
    COMMENT "連結 UEFI loader：${_efi_name}（ld.lld → wuji-elf2efi）")
else()
  if(WUJI_ARCH STREQUAL "x86_64")
    set(_machine x64)
  else()
    set(_machine arm64)
  endif()
  add_custom_command(
    OUTPUT ${WUJI_LOADER_EFI}
    COMMAND ${WUJI_LLD_LINK}
            /nologo /entry:efi_main /subsystem:efi_application /nodefaultlib /machine:${_machine}
            /out:${WUJI_LOADER_EFI} $<TARGET_OBJECTS:wuji_loader_obj>
    DEPENDS wuji_loader_obj $<TARGET_OBJECTS:wuji_loader_obj>
    COMMAND_EXPAND_LISTS
    COMMENT "連結 UEFI loader：${_efi_name}")
endif()

add_custom_target(wuji_loader DEPENDS ${WUJI_LOADER_EFI})
