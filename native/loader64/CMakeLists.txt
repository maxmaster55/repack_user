cmake_minimum_required(VERSION 3.16)
project(loader64 C ASM)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

find_package(Threads REQUIRED)

# PIE keeps us out of the way of the fixed addresses Windows programs load at.
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_C_STANDARD 11)

add_library(emulation STATIC
  src/runtime.c src/pe.c src/objects.c src/threads.c src/memory.c src/files.c
  src/system.c src/text.c src/msvcrt.c src/setjmp.S src/magic2.c)
target_include_directories(emulation PUBLIC src)
target_compile_definitions(emulation PUBLIC _GNU_SOURCE)
target_compile_options(emulation PUBLIC $<$<COMPILE_LANGUAGE:C>:-Wall -Wextra>)
target_link_options(emulation PUBLIC -pie -Wl,-z,noexecstack)
target_link_libraries(emulation PUBLIC Threads::Threads)

add_executable(loader64 src/main.c)
target_link_libraries(loader64 PRIVATE emulation)

include(CTest)
if(BUILD_TESTING)
  add_executable(test_exports tests/test_exports.c)
  target_link_libraries(test_exports PRIVATE emulation)
  add_test(NAME exports COMMAND test_exports)
endif()

install(TARGETS loader64 RUNTIME DESTINATION bin)
