# zeton-states — 主機端工具：從 .scxml 抽出 state 和說明，給螢幕上的 state 清單用
add_executable(zeton-states main.cpp)
target_include_directories(zeton-states PRIVATE ${ZETON_OS_INCLUDE_DIR})
target_compile_features(zeton-states PRIVATE cxx_std_20)
