# wuji-statemap — 主機端工具（由 os/CMakeLists.txt 引入，也可單獨建置）
cmake_minimum_required(VERSION 3.20)
project(wuji_statemap LANGUAGES CXX)

if(NOT DEFINED WUJI_OS_INCLUDE_DIR)
  set(WUJI_OS_INCLUDE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../os/include)
endif()

add_executable(wuji-statemap main.cpp)
target_include_directories(wuji-statemap PRIVATE ${WUJI_OS_INCLUDE_DIR})
target_compile_features(wuji-statemap PRIVATE cxx_std_17)
if(MSVC OR CMAKE_CXX_SIMULATE_ID STREQUAL "MSVC")
  target_compile_definitions(wuji-statemap PRIVATE _CRT_SECURE_NO_WARNINGS)
  target_compile_options(wuji-statemap PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
endif()
