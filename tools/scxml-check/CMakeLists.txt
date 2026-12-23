# zeton-scxml-check — 主機端工具：比對服務的狀態圖和程式的綁定
add_executable(zeton-scxml-check main.cpp ${CMAKE_SOURCE_DIR}/libs/scxml/src/chart.cpp ${CMAKE_SOURCE_DIR}/libs/scxml/src/xml.cpp)
target_include_directories(zeton-scxml-check PRIVATE ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/libs/scxml/include ${CMAKE_SOURCE_DIR}/libs/service/include)
target_compile_features(zeton-scxml-check PRIVATE cxx_std_20)
