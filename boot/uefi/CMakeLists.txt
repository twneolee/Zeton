# NovaOS UEFI Loader → BOOTX64.EFI（PE32+，EFI application）
set(NOVA_LOADER_TARGET x86_64-unknown-windows)

add_library(nova_loader_obj OBJECT main.cpp)
target_include_directories(nova_loader_obj PRIVATE ${CMAKE_SOURCE_DIR}/include)
target_compile_options(nova_loader_obj PRIVATE
  --target=${NOVA_LOADER_TARGET}
  ${NOVA_COMMON_FLAGS}
  -fshort-wchar -mno-stack-arg-probe -fno-pic)

set(NOVA_LOADER_EFI ${CMAKE_BINARY_DIR}/BOOTX64.EFI)
set(NOVA_LOADER_EFI ${NOVA_LOADER_EFI} PARENT_SCOPE)

add_custom_command(
  OUTPUT ${NOVA_LOADER_EFI}
  COMMAND ${NOVA_LLD_LINK}
          /nologo /entry:efi_main /subsystem:efi_application /nodefaultlib /machine:x64
          /out:${NOVA_LOADER_EFI} $<TARGET_OBJECTS:nova_loader_obj>
  DEPENDS nova_loader_obj $<TARGET_OBJECTS:nova_loader_obj>
  COMMAND_EXPAND_LISTS
  COMMENT "連結 UEFI loader：BOOTX64.EFI")

add_custom_target(nova_loader DEPENDS ${NOVA_LOADER_EFI})
