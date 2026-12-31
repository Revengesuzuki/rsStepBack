cmake_minimum_required(VERSION 3.20)
project(rsStepBack VERSION 3.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()

option(RSB_SANITIZE "Build with address and undefined behaviour checks" OFF)
option(RSB_STATIC "Put the C++ runtime inside the program" OFF)
if(RSB_STATIC AND MSVC)
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

add_library(rsb STATIC
  src/binary.cpp src/bunzip2.cpp src/compare.cpp src/elf.cpp src/inflate.cpp src/json.cpp src/linux_package.cpp src/linux_rules.cpp
  src/macho.cpp src/net.cpp src/packages.cpp src/packed.cpp src/pe.cpp src/release.cpp src/sha256.cpp src/signer.cpp
  src/squashfs.cpp src/tar.cpp src/xz.cpp src/zip.cpp src/zstd.cpp)
target_include_directories(rsb PUBLIC src)
if(MSVC)
  target_compile_options(rsb PUBLIC /W4 /utf-8)
else()
  target_compile_options(rsb PUBLIC -Wall -Wextra -Wshadow -Wconversion)
endif()
if(RSB_SANITIZE)
  target_compile_options(rsb PUBLIC -fsanitize=address,undefined -fno-sanitize-recover=all)
  target_link_options(rsb PUBLIC -fsanitize=address,undefined)
  # The compiler may drop a read nobody uses before the sanitizer sees it. The
  # assertions check every index of a span or vector anyway.
  target_compile_definitions(rsb PUBLIC _GLIBCXX_ASSERTIONS)
  target_compile_options(rsb PRIVATE -O1)
endif()

add_executable(rsstepback src/main.cpp)
target_link_libraries(rsstepback PRIVATE rsb)
target_compile_definitions(rsstepback PRIVATE RSB_VERSION="${PROJECT_VERSION}")
if(WIN32)
  enable_language(RC)
  configure_file(src/version.rc.in version.rc @ONLY)
  target_sources(rsstepback PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/version.rc)
  target_link_libraries(rsstepback PRIVATE shell32)
  if(RSB_STATIC AND MSVC)
    # Only parts of Windows are left to load, and never from the folder of the program.
    target_link_options(rsstepback PRIVATE /DEPENDENTLOADFLAG:0x800)
  endif()
endif()
if(RSB_STATIC AND NOT MSVC AND NOT APPLE)
  target_link_options(rsstepback PRIVATE -static)
endif()
install(TARGETS rsstepback)

include(CTest)
if(BUILD_TESTING)
  add_subdirectory(tests)
endif()
