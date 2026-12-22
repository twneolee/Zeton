# zeton-elf2efi — 主機端工具：把 PIE ELF64 轉成 UEFI 的 PE32+（由 os/CMakeLists.txt 引入，也可單獨建置）
cmake_minimum_required(VERSION 3.20)
project(zeton_elf2efi LANGUAGES CXX)

add_executable(zeton-elf2efi main.cpp)
target_compile_features(zeton-elf2efi PRIVATE cxx_std_17)
if(MSVC OR CMAKE_CXX_SIMULATE_ID STREQUAL "MSVC")
  target_compile_definitions(zeton-elf2efi PRIVATE _CRT_SECURE_NO_WARNINGS)
  target_compile_options(zeton-elf2efi PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
endif()
