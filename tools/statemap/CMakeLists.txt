# zeton-statemap — 主機端工具（由 os/CMakeLists.txt 引入，也可單獨建置）
cmake_minimum_required(VERSION 3.20)
project(zeton_statemap LANGUAGES CXX)

if(NOT DEFINED ZETON_OS_INCLUDE_DIR)
  set(ZETON_OS_INCLUDE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../os/include)
endif()

add_executable(zeton-statemap main.cpp)
target_include_directories(zeton-statemap PRIVATE ${ZETON_OS_INCLUDE_DIR})
target_compile_features(zeton-statemap PRIVATE cxx_std_17)
if(MSVC OR CMAKE_CXX_SIMULATE_ID STREQUAL "MSVC")
  target_compile_definitions(zeton-statemap PRIVATE _CRT_SECURE_NO_WARNINGS)
  target_compile_options(zeton-statemap PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
endif()
