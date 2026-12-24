# z-init → z-init.elf（使用者空間的第一支程式），裡面帶著大家共用的直譯器和預設的服務清單
set(_src main.cpp selftest.cpp space.cpp table.cpp services.cpp life.cpp instance.cpp board.cpp accept.cpp)
zeton_user_program(zeton_init z-init.elf ${_src})
set(_defs ZI_LIB="${ZETON_SCXML_IMAGE}" ZI_DIR="${CMAKE_CURRENT_SOURCE_DIR}" ZI_SERVICES_XML="${CMAKE_SOURCE_DIR}/services/services.xml")
target_compile_definitions(zeton_init_obj PRIVATE ${_defs})
add_dependencies(zeton_init_obj zeton_scxml_image)
set_source_files_properties(space.cpp PROPERTIES OBJECT_DEPENDS ${ZETON_SCXML_IMAGE})
set_source_files_properties(table.cpp PROPERTIES OBJECT_DEPENDS ${CMAKE_SOURCE_DIR}/services/services.xml)
set_source_files_properties(main.cpp PROPERTIES OBJECT_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/z-init.scxml)
set_source_files_properties(life.cpp PROPERTIES OBJECT_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/z-service.scxml)
set(ZETON_INIT_ELF ${CMAKE_BINARY_DIR}/z-init.elf PARENT_SCOPE)
add_custom_command(OUTPUT ${CMAKE_BINARY_DIR}/z-init.checked
  COMMAND $<TARGET_FILE:zeton-scxml-check> --table ${CMAKE_BINARY_DIR}/z-init.elf ${CMAKE_CURRENT_SOURCE_DIR}/z-init.scxml ${CMAKE_CURRENT_SOURCE_DIR}/z-service.scxml
  COMMAND ${CMAKE_COMMAND} -E touch ${CMAKE_BINARY_DIR}/z-init.checked
  DEPENDS ${CMAKE_BINARY_DIR}/z-init.elf ${CMAKE_CURRENT_SOURCE_DIR}/z-init.scxml ${CMAKE_CURRENT_SOURCE_DIR}/z-service.scxml zeton-scxml-check
  COMMENT "比對 z-init 的圖和程式")
add_custom_target(zeton_init_check ALL DEPENDS ${CMAKE_BINARY_DIR}/z-init.checked)
