cmake_minimum_required(VERSION 3.25)
project(codecs C CXX)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
option(SANITIZE "Build with address and undefined behaviour sanitizers" OFF)
option(PRECOMP "Download and build precomp 0.4.8, used by the pref codec" ON)

include(FetchContent)
# The exact release matters: xtool streams are restored by compressing again.
# Offline: -DFETCHCONTENT_SOURCE_DIR_LZ4=<unpacked source>
FetchContent_Declare(lz4
  URL https://github.com/lz4/lz4/archive/refs/tags/v1.8.3.tar.gz
  URL_HASH SHA256=33af5936ac06536805f9745e0b6d61da606a1f8b4cc5c04dd3cbaca3b9b4fc43
  DOWNLOAD_NAME lz4.tar.gz)
FetchContent_MakeAvailable(lz4)             # no CMakeLists.txt at its top, so this only unpacks it

if(PRECOMP)
  # Offline: -DFETCHCONTENT_SOURCE_DIR_PRECOMP=<unpacked source of this revision>
  FetchContent_Declare(precomp
    URL https://codeload.github.com/schnaader/precomp-cpp/tar.gz/a11b077425fb6f6c22fc39c3265a2c1af7333665
    URL_HASH SHA256=415e864cc733544882ea1ed85c1c853ce265ef08ee08495c8ca34c1742299abb
    DOWNLOAD_NAME precomp.tar.gz)
  block()
    # Its sources predate current CMake and GCC: a removed policy version and missing includes
    set(CMAKE_POLICY_VERSION_MINIMUM 3.5)
    string(APPEND CMAKE_C_FLAGS " -w -include assert.h")
    string(APPEND CMAKE_CXX_FLAGS " -w -include cstdint")
    FetchContent_MakeAvailable(precomp)
  endblock()
  # `codecs pref` looks for it in its own folder
  set_target_properties(precomp PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
endif()

find_package(Threads REQUIRED)

add_executable(codecs
  src/main.cpp
  src/io.cpp
  src/process.cpp
  src/delta.cpp
  src/fourx4.cpp
  src/precomp.cpp
  src/srep.cpp
  src/xtool.cpp
  ${lz4_SOURCE_DIR}/lib/lz4.c
  ${lz4_SOURCE_DIR}/lib/lz4hc.c
  third_party/freearc/dispack_decoder.cpp
  third_party/freearc/tornado_decoder.cpp)
set_target_properties(codecs PROPERTIES CXX_STANDARD 23 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
target_include_directories(codecs SYSTEM PRIVATE ${lz4_SOURCE_DIR}/lib)
target_compile_options(codecs PRIVATE -Wall -Wextra)
target_compile_definitions(codecs PRIVATE _GNU_SOURCE)
target_link_libraries(codecs PRIVATE Threads::Threads)
if(SANITIZE)
  target_compile_options(codecs PRIVATE -fsanitize=address,undefined -fno-sanitize-recover=all -g)
  target_link_options(codecs PRIVATE -fsanitize=address,undefined)
endif()

install(TARGETS codecs)

enable_testing()
find_package(Python3 COMPONENTS Interpreter)
if(Python3_FOUND)
  add_test(NAME codecs COMMAND Python3::Interpreter -B ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_codecs.py $<TARGET_FILE:codecs>)
endif()
