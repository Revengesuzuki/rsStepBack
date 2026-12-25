cmake_minimum_required(VERSION 3.20)
project(rsStepBack VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()

option(RSB_SANITIZE "Build with address and undefined behaviour checks" OFF)

add_library(rsb STATIC
  src/binary.cpp src/compare.cpp src/elf.cpp src/inflate.cpp src/macho.cpp
  src/pe.cpp src/release.cpp src/zip.cpp)
target_include_directories(rsb PUBLIC src)
if(MSVC)
  target_compile_options(rsb PUBLIC /W4 /utf-8)
else()
  target_compile_options(rsb PUBLIC -Wall -Wextra -Wshadow -Wconversion)
endif()
if(RSB_SANITIZE)
  target_compile_options(rsb PUBLIC -fsanitize=address,undefined -fno-sanitize-recover=all)
  target_link_options(rsb PUBLIC -fsanitize=address,undefined)
endif()

add_executable(rsstepback src/main.cpp)
target_link_libraries(rsstepback PRIVATE rsb)
target_compile_definitions(rsstepback PRIVATE RSB_VERSION="${PROJECT_VERSION}")
install(TARGETS rsstepback)

include(CTest)
if(BUILD_TESTING)
  add_subdirectory(tests)
endif()
