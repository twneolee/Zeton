# Zeton UEFI 程式（PE32+，EFI application），每個架構兩個：
#   loader   → BOOTX64.EFI／BOOTAA64.EFI／BOOTRISCV64.EFI（loader.cpp，boot/scxml/loader.scxml）
#   bootmgr  → bootmgr.efi（bootmgr.cpp，boot/scxml/bootmgr.scxml）：選單，開 Zeton／Windows／Linux
#
#   x86_64、aarch64：clang --target=<arch>-unknown-windows 編譯，lld-link 直接連結成 PE32+
#   riscv64：lld-link 不支援 RISC-V → clang --target=riscv64-unknown-elf -fpie 編譯、ld.lld -pie 連結成 ELF，
#            再用 tools/elf2efi（zeton-elf2efi）轉成 PE32+
#
# 流程的狀態圖在設定時轉成 C 陣列內嵌（改了會自動重新設定）。

function(zeton_embed_scxml scxml var out)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${scxml})
  file(READ ${scxml} _hex HEX)
  string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," _hex "${_hex}")
  file(WRITE ${out} "// 由 ${scxml} 產生（boot/uefi/CMakeLists.txt），請勿手改\nstatic const unsigned char ${var}[] = {${_hex}0x00};\n")
endfunction()
zeton_embed_scxml(${CMAKE_SOURCE_DIR}/boot/scxml/loader.scxml kEmbeddedLoaderScxml ${CMAKE_CURRENT_BINARY_DIR}/loader_scxml.inc)
zeton_embed_scxml(${CMAKE_SOURCE_DIR}/boot/scxml/bootmgr.scxml kEmbeddedBootmgrScxml ${CMAKE_CURRENT_BINARY_DIR}/bootmgr_scxml.inc)

set(ZETON_UEFI_COMMON
  console.cpp splash.cpp rt.cpp
  ${CMAKE_SOURCE_DIR}/libs/scxml/src/xml.cpp
  ${CMAKE_SOURCE_DIR}/libs/scxml/src/chart.cpp)

if(ZETON_ARCH STREQUAL "x86_64")
  set(_target x86_64-unknown-windows)
  set(_efi_name BOOTX64.EFI)
  set(_arch_src arch_x86_64.cpp watch_x86_64.cpp)
  set(_flags -mno-red-zone -mno-stack-arg-probe -fno-pic)
  set(_asm_flags "")
  set(_machine x64)
elseif(ZETON_ARCH STREQUAL "aarch64")
  set(_target aarch64-unknown-windows)
  set(_efi_name BOOTAA64.EFI)
  set(_arch_src arch_aarch64.S)
  set(_flags -mno-stack-arg-probe -fno-pic -mgeneral-regs-only)
  set(_asm_flags "")
  set(_machine arm64)
else()
  set(_target riscv64-unknown-elf)
  set(_efi_name BOOTRISCV64.EFI)
  set(_arch_src arch_riscv64.S)
  # rv64im：和 kernel 一樣不用 A／C（Zeton 模擬器的 RV64 核心也能跑）；PIE、hidden：只產生 RELATIVE 重定位
  set(_flags -march=rv64im -mabi=lp64 -mcmodel=medany -mno-relax -fpie -fvisibility=hidden)
  set(_asm_flags -march=rv64im -mabi=lp64 -mno-relax)
endif()

# 一個 EFI 程式：name（CMake 目標）、output（檔名）、scxml（流程圖）、其餘是原始檔
function(zeton_efi_app name output scxml)
  add_library(${name}_obj OBJECT ${ARGN} ${ZETON_UEFI_COMMON})
  target_include_directories(${name}_obj PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/libs/scxml/include
    ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR})
  target_compile_definitions(${name}_obj PRIVATE ZT_UEFI)
  target_compile_options(${name}_obj PRIVATE
    --target=${_target}
    $<$<COMPILE_LANGUAGE:CXX>:${ZETON_COMMON_FLAGS} -fshort-wchar -fno-threadsafe-statics ${_flags}>
    $<$<COMPILE_LANGUAGE:ASM>:${_asm_flags}>)
  set(_out ${CMAKE_BINARY_DIR}/${output})
  if(ZETON_ARCH STREQUAL "riscv64")
    set(_elf ${CMAKE_BINARY_DIR}/${output}.elf)
    set(_ld ${CMAKE_CURRENT_SOURCE_DIR}/efi-riscv64.ld)
    add_custom_command(
      OUTPUT ${_out}
      COMMAND ${ZETON_LD_LLD} -pie --no-dynamic-linker --hash-style=sysv -nostdlib -z norelro -z max-page-size=0x1000 --no-relax
              -T ${_ld} -o ${_elf} $<TARGET_OBJECTS:${name}_obj>
      COMMAND zeton-elf2efi ${_elf} -o ${_out}
      DEPENDS ${name}_obj $<TARGET_OBJECTS:${name}_obj> ${_ld} zeton-elf2efi
      COMMAND_EXPAND_LISTS
      COMMENT "連結 ${output}（ld.lld → zeton-elf2efi）")
  else()
    add_custom_command(
      OUTPUT ${_out}
      COMMAND ${ZETON_LLD_LINK}
              /nologo /entry:efi_main /subsystem:efi_application /nodefaultlib /machine:${_machine}
              /out:${_out} $<TARGET_OBJECTS:${name}_obj>
      DEPENDS ${name}_obj $<TARGET_OBJECTS:${name}_obj>
      COMMAND_EXPAND_LISTS
      COMMENT "連結 ${output}")
  endif()
  add_custom_command(OUTPUT ${_out}.checked
    COMMAND $<TARGET_FILE:zeton-scxml-check> --table ${_out} ${scxml}
    COMMAND ${CMAKE_COMMAND} -E touch ${_out}.checked
    DEPENDS ${_out} ${scxml} zeton-scxml-check
    COMMENT "比對 ${output} 的圖和程式")
  add_custom_target(${name} DEPENDS ${_out} ${_out}.checked)
endfunction()

zeton_efi_app(zeton_loader ${_efi_name} ${CMAKE_SOURCE_DIR}/boot/scxml/loader.scxml loader.cpp platform.cpp ${_arch_src})
zeton_efi_app(zeton_bootmgr bootmgr.efi ${CMAKE_SOURCE_DIR}/boot/scxml/bootmgr.scxml bootmgr.cpp)

set(ZETON_LOADER_EFI ${CMAKE_BINARY_DIR}/${_efi_name} PARENT_SCOPE)
set(ZETON_LOADER_EFI_NAME ${_efi_name} PARENT_SCOPE)
set(ZETON_BOOTMGR_EFI ${CMAKE_BINARY_DIR}/bootmgr.efi PARENT_SCOPE)
