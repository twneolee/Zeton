# zeton-charts — 主機端工具：把 .scxml 排成流程圖，給螢幕上看（z-chart）
add_executable(zeton-charts main.cpp)
target_include_directories(zeton-charts PRIVATE ${ZETON_OS_INCLUDE_DIR})
target_compile_features(zeton-charts PRIVATE cxx_std_20)
