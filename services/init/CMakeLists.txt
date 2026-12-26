# z-init → z-init.elf（使用者空間的第一支程式），裡面帶著大家共用的直譯器和預設的服務清單
set(_src main.cpp init.cpp selftest.cpp space.cpp table.cpp services.cpp service.cpp instance.cpp board.cpp devices.cpp calls.cpp screen.cpp fix.cpp update.cpp add.cpp links.cpp chart.cpp messages.cpp manage.cpp accept.cpp ${CMAKE_SOURCE_DIR}/libs/text/text.cpp)
zeton_user_program(zeton_init z-init.elf ${_src})
set(_defs ZI_LIB="${ZETON_SCXML_IMAGE}" ZT_CHART_DIR="${CMAKE_CURRENT_SOURCE_DIR}" ZI_SERVICES_XML="${CMAKE_SOURCE_DIR}/services/services.xml")
target_compile_definitions(zeton_init_obj PRIVATE ${_defs})
add_dependencies(zeton_init_obj zeton_scxml_image)
set_source_files_properties(space.cpp PROPERTIES OBJECT_DEPENDS ${ZETON_SCXML_IMAGE})
set_source_files_properties(table.cpp PROPERTIES OBJECT_DEPENDS ${CMAKE_SOURCE_DIR}/services/services.xml)
set_source_files_properties(init.cpp PROPERTIES OBJECT_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/z-init.scxml)
set_source_files_properties(fix.cpp PROPERTIES OBJECT_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/z-fix.scxml)
set_source_files_properties(add.cpp PROPERTIES OBJECT_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/z-add.scxml)
set_source_files_properties(update.cpp PROPERTIES OBJECT_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/z-update.scxml)
set_source_files_properties(screen.cpp PROPERTIES OBJECT_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/z-screen.scxml)
set_source_files_properties(service.cpp PROPERTIES OBJECT_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/z-service.scxml)
set(ZETON_INIT_ELF ${CMAKE_BINARY_DIR}/z-init.elf PARENT_SCOPE)
add_custom_command(OUTPUT ${CMAKE_BINARY_DIR}/z-init.checked
  COMMAND $<TARGET_FILE:zeton-scxml-check> --elf ${CMAKE_BINARY_DIR}/z-init.elf ${ZETON_MSG_DIR}
  COMMAND ${CMAKE_COMMAND} -E touch ${CMAKE_BINARY_DIR}/z-init.checked
  DEPENDS ${CMAKE_BINARY_DIR}/z-init.elf zeton-scxml-check ${ZETON_MSG_FILES}
  COMMENT "比對 z-init 的圖和程式")
add_custom_target(zeton_init_check ALL DEPENDS ${CMAKE_BINARY_DIR}/z-init.checked)
