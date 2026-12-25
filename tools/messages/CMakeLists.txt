# zeton-messages — 主機端工具：include/zeton/msg/*.proto → zeton/messages.h（msg::…）
add_executable(zeton-messages main.cpp)
target_include_directories(zeton-messages PRIVATE ${CMAKE_SOURCE_DIR}/include)
target_compile_features(zeton-messages PRIVATE cxx_std_20)
