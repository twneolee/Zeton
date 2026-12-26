# 使用者空間的程式怎麼編（z-init、服務、共用的直譯器）
# 和 kernel 一樣只用整數：核心還不替執行緒保存浮點暫存器
if(ZETON_ARCH STREQUAL "x86_64")
  set(ZETON_USER_FLAGS -mno-sse -mno-sse2 -mno-mmx -mno-80387)
  set(ZETON_USER_ASM_FLAGS "")
elseif(ZETON_ARCH STREQUAL "aarch64")
  set(ZETON_USER_FLAGS -mcpu=cortex-a53 -mgeneral-regs-only)
  set(ZETON_USER_ASM_FLAGS -mcpu=cortex-a53)
else()
  set(ZETON_USER_FLAGS -march=rv64im -mabi=lp64 -mcmodel=medany -mno-relax)
  set(ZETON_USER_ASM_FLAGS -march=rv64im -mabi=lp64 -mno-relax)
endif()
set(ZETON_USER_INCLUDES ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/libs/sys/include ${CMAKE_SOURCE_DIR}/libs/scxml/include ${CMAKE_SOURCE_DIR}/libs/service/include ${CMAKE_BINARY_DIR}/generated)

function(zeton_user_objects target)
  add_library(${target} OBJECT ${ARGN})
  target_include_directories(${target} PRIVATE ${ZETON_USER_INCLUDES})
  add_dependencies(${target} zeton_messages_h)
  target_compile_options(${target} PRIVATE
    --target=${ZETON_ARCH}-unknown-elf
    $<$<COMPILE_LANGUAGE:ASM>:${ZETON_USER_ASM_FLAGS}>
    $<$<COMPILE_LANGUAGE:CXX>:${ZETON_COMMON_FLAGS}>
    $<$<COMPILE_LANGUAGE:CXX>:-fno-threadsafe-statics ${ZETON_USER_FLAGS}>)
endfunction()

# 靜態連結的程式：<target> 是建置目標，物件在 <target>_obj
function(zeton_user_program target output)
  zeton_user_objects(${target}_obj ${CMAKE_SOURCE_DIR}/libs/sys/start.S ${ARGN})
  target_compile_options(${target}_obj PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-fno-pic -g>) # 除錯資料和符號只留在 symbols/，給開發機的 gdb 讀；開機檔裡的沒有（RISC-V 光符號表就將近 1 MB）
  set(_elf ${CMAKE_BINARY_DIR}/${output})
  set(_ld ${CMAKE_SOURCE_DIR}/libs/sys/user.ld)
  get_filename_component(_name ${output} NAME)
  add_custom_command(OUTPUT ${_elf}
    COMMAND ${ZETON_LD_LLD} -nostdlib -static -z max-page-size=0x1000 -z noexecstack --strip-all -T ${_ld} -o ${_elf} $<TARGET_OBJECTS:${target}_obj>
    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/symbols
    COMMAND ${ZETON_LD_LLD} -nostdlib -static -z max-page-size=0x1000 -z noexecstack -T ${_ld} -o ${CMAKE_BINARY_DIR}/symbols/${_name} $<TARGET_OBJECTS:${target}_obj>
    DEPENDS ${target}_obj $<TARGET_OBJECTS:${target}_obj> ${_ld}
    COMMAND_EXPAND_LISTS
    COMMENT "連結 ${output}")
  add_custom_target(${target} DEPENDS ${_elf})
endfunction()

# 大家共用的直譯器：固定位址、唯讀（libs/scxml/shared/image.ld）。z-init 帶著它
set(ZETON_SCXML_IMAGE ${CMAKE_BINARY_DIR}/libscxml.img)
zeton_user_objects(zeton_scxml_image_obj ${CMAKE_SOURCE_DIR}/libs/scxml/shared/image.cpp ${CMAKE_SOURCE_DIR}/libs/scxml/src/chart.cpp ${CMAKE_SOURCE_DIR}/libs/scxml/src/xml.cpp)
target_compile_options(zeton_scxml_image_obj PRIVATE -fpie -fvisibility=hidden) # 只用相對定址：固定位址在 4 GB 以上
if(ZETON_ARCH STREQUAL "riscv64")
  target_compile_options(zeton_scxml_image_obj PRIVATE -msmall-data-limit=0)    # 不然常數會放進可寫的 .sdata
endif()
add_custom_command(OUTPUT ${ZETON_SCXML_IMAGE}
  COMMAND ${ZETON_LD_LLD} -nostdlib -static --oformat=binary -T ${CMAKE_SOURCE_DIR}/libs/scxml/shared/image.ld -o ${ZETON_SCXML_IMAGE} $<TARGET_OBJECTS:zeton_scxml_image_obj>
  DEPENDS zeton_scxml_image_obj $<TARGET_OBJECTS:zeton_scxml_image_obj> ${CMAKE_SOURCE_DIR}/libs/scxml/shared/image.ld
  COMMAND_EXPAND_LISTS
  COMMENT "連結 libscxml.img（共用的直譯器）")
add_custom_target(zeton_scxml_image DEPENDS ${ZETON_SCXML_IMAGE})

# 一支服務：zeton_service(z-demo DIR services/demo SOURCES demo.cpp CHARTS z-demo.scxml … [VERSION 1.0] [INTERPRETER n] [SESSIONS 子圖最多同時幾份] [MESSAGES 放新版 .proto 的目錄] [MANIFEST 清單檔])
#   MANIFEST：不在 services.xml 裡、執行中才用 add 加入的服務，要哪些權限寫在這個檔（一筆 <service>），放進 ELF 的 .zeton.manifest
#   → services/z-demo.elf、services/z-demo.statemap，並用 tools/scxml-check 比對圖和程式
set(ZETON_SERVICE_FILES "" CACHE INTERNAL "")
set(ZETON_SERVICE_TARGETS "" CACHE INTERNAL "")
set(ZETON_STATE_CHARTS "" CACHE INTERNAL "")
set(ZETON_ALL_CHARTS "" CACHE INTERNAL "") # 每一張，給流程圖用
function(zeton_service name)
  cmake_parse_arguments(S "" "DIR;VERSION;INTERPRETER;SESSIONS;MESSAGES;MANIFEST" "SOURCES;CHARTS" ${ARGN})
  if(NOT S_VERSION)
    set(S_VERSION ${PROJECT_VERSION})
  endif()
  set(_dir ${CMAKE_SOURCE_DIR}/${S_DIR})
  list(TRANSFORM S_SOURCES PREPEND ${_dir}/)
  list(TRANSFORM S_CHARTS PREPEND ${_dir}/)
  string(REPLACE "-" "_" _t ${name})
  zeton_user_program(${_t} services/${name}.elf ${S_SOURCES} ${CMAKE_SOURCE_DIR}/libs/service/src/service.cpp)
  target_compile_definitions(${_t}_obj PRIVATE ZT_CHART_DIR="${_dir}" ZT_SERVICE_NAME="${name}" ZT_SERVICE_VERSION="${S_VERSION}")
  if(S_SESSIONS)
    target_compile_definitions(${_t}_obj PRIVATE ZT_SESSIONS=${S_SESSIONS})
  endif()
  set(_list ${ZETON_SERVICES_XML})
  if(S_MANIFEST)
    set(_list ${_dir}/${S_MANIFEST})
    target_compile_definitions(${_t}_obj PRIVATE ZT_MANIFEST="${_list}")
    set_source_files_properties(${CMAKE_SOURCE_DIR}/libs/service/src/service.cpp TARGET_DIRECTORY ${_t}_obj PROPERTIES OBJECT_DEPENDS ${_list})
  endif()
  if(S_MESSAGES) # 這一支用自己的 messages.h：放在最前面找
    set(_own ${CMAKE_BINARY_DIR}/generated-${name})
    file(MAKE_DIRECTORY ${_own}/zeton)
    file(GLOB _newer CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/${S_MESSAGES}/*.proto)
    add_custom_command(OUTPUT ${_own}/zeton/messages.h
      COMMAND $<TARGET_FILE:zeton-messages> ${ZETON_MSG_DIR} --extend ${CMAKE_SOURCE_DIR}/${S_MESSAGES} -o ${_own}/zeton/messages.h
      DEPENDS zeton-messages ${ZETON_MSG_FILES} ${_newer}
      COMMENT "產生 ${name} 的 messages.h")
    add_custom_target(${_t}_messages_h DEPENDS ${_own}/zeton/messages.h)
    add_dependencies(${_t}_obj ${_t}_messages_h)
    target_include_directories(${_t}_obj BEFORE PRIVATE ${_own})
  endif()
  if(NOT ZETON_RELEASE) # 自己會送的 event 長什麼樣子（zeton/message_table.h）。出貨版不放，scripts/build.sh 會查
    set(_table ${CMAKE_BINARY_DIR}/messages/${name}.messages)
    set(_sends ${S_CHARTS} ${S_SOURCES})
    file(GLOB _heads CONFIGURE_DEPENDS ${_dir}/*.h)
    set(_extend)
    if(S_MESSAGES)
      set(_extend --extend ${CMAKE_SOURCE_DIR}/${S_MESSAGES})
    endif()
    file(MAKE_DIRECTORY ${CMAKE_BINARY_DIR}/messages)
    add_custom_command(OUTPUT ${_table}
      COMMAND $<TARGET_FILE:zeton-messages> ${ZETON_MSG_DIR} ${_extend} --table ${_sends} ${_heads} -o ${_table}
      DEPENDS zeton-messages ${ZETON_MSG_FILES} ${_newer} ${_sends} ${_heads}
      COMMENT "產生 ${name} 會送的 event")
    add_custom_target(${_t}_table DEPENDS ${_table})
    add_dependencies(${_t}_obj ${_t}_table)
    target_compile_definitions(${_t}_obj PRIVATE ZT_MESSAGES="${_table}")
    set_property(SOURCE ${CMAKE_SOURCE_DIR}/libs/service/src/service.cpp TARGET_DIRECTORY ${_t}_obj APPEND PROPERTY OBJECT_DEPENDS ${_table})
  endif()
  if(S_INTERPRETER)
    target_compile_definitions(${_t}_obj PRIVATE ZT_INTERPRETER=${S_INTERPRETER})
  endif()
  set_source_files_properties(${S_SOURCES} PROPERTIES OBJECT_DEPENDS "${S_CHARTS}")
  set(_out ${CMAKE_BINARY_DIR}/services/${name})
  add_custom_command(OUTPUT ${_out}.statemap
    COMMAND $<TARGET_FILE:zeton-statemap> ${_out}.elf -o ${_out}.statemap
    COMMAND $<TARGET_FILE:zeton-scxml-check> ${_out}.elf ${_list} ${ZETON_MSG_DIR}
    DEPENDS ${_out}.elf zeton-statemap zeton-scxml-check ${_list} ${ZETON_MSG_FILES}
    COMMENT "比對 ${name} 的圖和程式")
  add_custom_target(${_t}_map DEPENDS ${_out}.statemap)
  add_dependencies(${_t}_map ${_t})
  set(ZETON_SERVICE_FILES ${ZETON_SERVICE_FILES} ${_out}.elf ${_out}.statemap CACHE INTERNAL "")
  set(ZETON_SERVICE_TARGETS ${ZETON_SERVICE_TARGETS} ${_t}_map CACHE INTERNAL "")
  list(GET S_CHARTS 0 _main) # 第一張是主圖
  set(_every ${ZETON_ALL_CHARTS} ${S_CHARTS})
  if(S_MANIFEST) # 後來才加的：自己帶一份排好的位置，和 ELF 放在一起
    set(_every ${ZETON_ALL_CHARTS})
    add_custom_command(OUTPUT ${_out}.layout COMMAND $<TARGET_FILE:zeton-charts> -o ${_out}.layout ${S_CHARTS} DEPENDS zeton-charts ${S_CHARTS} COMMENT "產生 ${name}.layout")
    add_custom_target(${_t}_layout DEPENDS ${_out}.layout)
    set(ZETON_SERVICE_FILES ${ZETON_SERVICE_FILES} ${_out}.layout CACHE INTERNAL "")
    set(ZETON_SERVICE_TARGETS ${ZETON_SERVICE_TARGETS} ${_t}_layout CACHE INTERNAL "")
  endif()
  list(REMOVE_DUPLICATES _every)
  set(ZETON_ALL_CHARTS ${_every} CACHE INTERNAL "")
  if(NOT S_MANIFEST) # 後來才加的：開機檔裡的 state 清單沒有它
    set(ZETON_STATE_CHARTS ${ZETON_STATE_CHARTS} ${name}=${_main} CACHE INTERNAL "")
  endif()
endfunction()

# 每支服務主圖的 state 和說明 → services/states.tbl。放在所有 zeton_service 之後
function(zeton_state_table)
  foreach(c z-init z-screen z-fix z-update z-add z-service) # z-init 自己的
    list(APPEND ZETON_ALL_CHARTS ${CMAKE_SOURCE_DIR}/services/init/${c}.scxml)
  endforeach()
  set(_out ${CMAKE_BINARY_DIR}/services/states.tbl)
  list(TRANSFORM ZETON_STATE_CHARTS REPLACE "^[^=]*=" "" OUTPUT_VARIABLE _files)
  add_custom_command(OUTPUT ${_out}
    COMMAND $<TARGET_FILE:zeton-states> ${ZETON_TOOLS_DIR}/states/cjk18.bin -o ${_out} --all ${ZETON_STATE_CHARTS}
    DEPENDS zeton-states ${ZETON_TOOLS_DIR}/states/cjk18.bin ${_files}
    COMMENT "產生 services/states.tbl")
  add_custom_target(zeton_states DEPENDS ${_out})
  set(_charts ${CMAKE_BINARY_DIR}/services/charts.tbl)
  add_custom_command(OUTPUT ${_charts}
    COMMAND $<TARGET_FILE:zeton-charts> -o ${_charts} ${ZETON_ALL_CHARTS}
    DEPENDS zeton-charts ${ZETON_ALL_CHARTS}
    COMMENT "產生 services/charts.tbl")
  add_custom_target(zeton_charts_tbl DEPENDS ${_charts})
  set(ZETON_SERVICE_FILES ${ZETON_SERVICE_FILES} ${_out} ${_charts} CACHE INTERNAL "")
  set(ZETON_SERVICE_TARGETS ${ZETON_SERVICE_TARGETS} zeton_states zeton_charts_tbl CACHE INTERNAL "")
endfunction()
