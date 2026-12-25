cmake_minimum_required(VERSION 3.24)
project(repack_rebuild LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

find_package(PkgConfig REQUIRED)
find_package(ZLIB REQUIRED)
pkg_check_modules(OGG REQUIRED IMPORTED_TARGET ogg)

# Versions are the ones the repack was made with. The LZMA one must not change: the encoder's
# output has to match byte for byte. For an offline build, unpack the sources yourself and
# pass -DFETCHCONTENT_SOURCE_DIR_LZMASDK=... -DFETCHCONTENT_SOURCE_DIR_HDIFFPATCH=...
include(FetchContent)
FetchContent_Declare(lzmasdk
  URL https://www.7-zip.org/a/lzma1900.7z
  URL_HASH SHA256=00f569e624b3d9ed89cf8d40136662c4c5207eaceb92a70b1044c77f84234bad)
FetchContent_Declare(hdiffpatch
  URL https://github.com/sisong/HDiffPatch/archive/refs/tags/v2.5.3.tar.gz
  URL_HASH SHA256=1af7c6610188f5de755b8fcfb6fa63021de31aad8fac533fc1fc0d7c957b8a42)
FetchContent_MakeAvailable(lzmasdk hdiffpatch)

add_executable(repack-rebuild
  src/main.cpp src/ogg_to_fsb.cpp src/hdiff_apply.cpp src/lzma_alone.cpp
  ${lzmasdk_SOURCE_DIR}/C/LzmaEnc.c ${lzmasdk_SOURCE_DIR}/C/LzFind.c ${lzmasdk_SOURCE_DIR}/C/Alloc.c
  ${hdiffpatch_SOURCE_DIR}/libHDiffPatch/HPatch/patch.c)
target_compile_definitions(repack-rebuild PRIVATE _7ZIP_ST)  # single-threaded, like the original
target_include_directories(repack-rebuild SYSTEM PRIVATE
  ${lzmasdk_SOURCE_DIR}/C ${hdiffpatch_SOURCE_DIR}/libHDiffPatch/HPatch)
target_link_libraries(repack-rebuild PRIVATE ZLIB::ZLIB PkgConfig::OGG)
set_source_files_properties(
  src/main.cpp src/ogg_to_fsb.cpp src/hdiff_apply.cpp src/lzma_alone.cpp
  PROPERTIES COMPILE_OPTIONS "-Wall;-Wextra")
install(TARGETS repack-rebuild)

option(BUILD_TESTING "Build the diff maker used by the tests" ON)
if(BUILD_TESTING)
  set(hdiff ${hdiffpatch_SOURCE_DIR}/libHDiffPatch/HDiff)
  file(GLOB_RECURSE hdiff_sources ${hdiff}/*.cpp ${hdiff}/*.c)
  add_executable(make-hdiff tests/make_hdiff.cpp ${hdiff_sources}
    ${hdiffpatch_SOURCE_DIR}/libHDiffPatch/HPatch/patch.c)
  target_include_directories(make-hdiff SYSTEM PRIVATE ${hdiff})
  enable_testing()
  find_package(Python3 REQUIRED COMPONENTS Interpreter)
  add_test(NAME rebuild COMMAND ${Python3_EXECUTABLE} -m unittest discover -s ${CMAKE_SOURCE_DIR}/tests)
  set_tests_properties(rebuild PROPERTIES ENVIRONMENT "REBUILD_BIN=${CMAKE_BINARY_DIR}")
endif()
