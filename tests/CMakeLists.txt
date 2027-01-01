foreach(name readers zip tar xz codes image damage compare unused quiet limits memory registry catalogue rules doubt packages linux promise repairs)
  add_executable(test_${name} test_${name}.cpp)
  target_link_libraries(test_${name} PRIVATE rsb)
  if(name STREQUAL "damage")
    add_test(NAME damage_programs COMMAND test_damage programs)
    add_test(NAME damage_archives COMMAND test_damage archives)
    set_tests_properties(damage_programs damage_archives PROPERTIES COST 100)  # the slowest start first
  else()
    add_test(NAME ${name} COMMAND test_${name})
  endif()
endforeach()
target_sources(test_memory PRIVATE memory_limit.cpp)
add_test(NAME cli COMMAND ${CMAKE_COMMAND} -DTOOL=$<TARGET_FILE:rsstepback> -DVERSION=${PROJECT_VERSION}
  "-DRUNNER=${CMAKE_CROSSCOMPILING_EMULATOR}" -DSAMPLES=$<TARGET_FILE:test_linux>
  -DWORK=${CMAKE_CURRENT_BINARY_DIR}/cli -P ${CMAKE_CURRENT_SOURCE_DIR}/cli.cmake)
if(UNIX)
  add_test(NAME action COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/action/local.sh $<TARGET_FILE:rsstepback> ${CMAKE_CURRENT_BINARY_DIR}/action)
endif()
