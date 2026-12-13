# nova-statemap — 主機端工具（由 os/CMakeLists.txt 引入，也可單獨建置）
cmake_minimum_required(VERSION 3.20)
project(nova_statemap LANGUAGES CXX)

if(NOT DEFINED NOVA_OS_INCLUDE_DIR)
  set(NOVA_OS_INCLUDE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../os/include)
endif()

add_executable(nova-statemap main.cpp)
target_include_directories(nova-statemap PRIVATE ${NOVA_OS_INCLUDE_DIR})
target_compile_features(nova-statemap PRIVATE cxx_std_17)
if(MSVC OR CMAKE_CXX_SIMULATE_ID STREQUAL "MSVC")
  target_compile_definitions(nova-statemap PRIVATE _CRT_SECURE_NO_WARNINGS)
  target_compile_options(nova-statemap PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
endif()
