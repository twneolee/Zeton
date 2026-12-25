# zeton-messages — 主機端工具：include/zeton/messages.xml → zeton/messages.h（msg::…）
add_executable(zeton-messages main.cpp ${CMAKE_SOURCE_DIR}/libs/scxml/src/xml.cpp)
target_include_directories(zeton-messages PRIVATE ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/libs/scxml/include)
target_compile_features(zeton-messages PRIVATE cxx_std_20)
