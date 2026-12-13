# NovaOS UEFI Loader → BOOTX64.EFI（PE32+，EFI application）
set(WUJI_LOADER_TARGET x86_64-unknown-windows)

add_library(wuji_loader_obj OBJECT main.cpp)
target_include_directories(wuji_loader_obj PRIVATE ${CMAKE_SOURCE_DIR}/include)
target_compile_options(wuji_loader_obj PRIVATE
  --target=${WUJI_LOADER_TARGET}
  ${WUJI_COMMON_FLAGS}
  -fshort-wchar -mno-stack-arg-probe -fno-pic)

set(WUJI_LOADER_EFI ${CMAKE_BINARY_DIR}/BOOTX64.EFI)
set(WUJI_LOADER_EFI ${WUJI_LOADER_EFI} PARENT_SCOPE)

add_custom_command(
  OUTPUT ${WUJI_LOADER_EFI}
  COMMAND ${WUJI_LLD_LINK}
          /nologo /entry:efi_main /subsystem:efi_application /nodefaultlib /machine:x64
          /out:${WUJI_LOADER_EFI} $<TARGET_OBJECTS:wuji_loader_obj>
  DEPENDS wuji_loader_obj $<TARGET_OBJECTS:wuji_loader_obj>
  COMMAND_EXPAND_LISTS
  COMMENT "連結 UEFI loader：BOOTX64.EFI")

add_custom_target(wuji_loader DEPENDS ${WUJI_LOADER_EFI})
