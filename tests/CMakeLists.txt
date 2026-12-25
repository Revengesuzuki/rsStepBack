foreach(name readers zip tar image damage compare unused)
  add_executable(test_${name} test_${name}.cpp)
  target_link_libraries(test_${name} PRIVATE rsb)
  add_test(NAME ${name} COMMAND test_${name})
endforeach()
add_test(NAME cli COMMAND ${CMAKE_COMMAND} -DTOOL=$<TARGET_FILE:rsstepback> -DVERSION=${PROJECT_VERSION}
  "-DRUNNER=${CMAKE_CROSSCOMPILING_EMULATOR}"
  -DWORK=${CMAKE_CURRENT_BINARY_DIR}/cli -P ${CMAKE_CURRENT_SOURCE_DIR}/cli.cmake)
