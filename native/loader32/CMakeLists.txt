cmake_minimum_required(VERSION 3.16)
project(loader32 C ASM)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

add_executable(loader32
  src/entry.S src/runtime.c src/heap.c src/objects.c src/files.c
  src/system.c src/exports.c src/pe.c src/main.c)

set_property(TARGET loader32 PROPERTY C_STANDARD 11)
target_compile_definitions(loader32 PRIVATE _GNU_SOURCE)

# A static 32-bit program without a C library; src/runtime.h explains why.
# -mgeneral-regs-only: Windows code calls us with a stack aligned to only 4
# bytes and with live FPU/SSE state, so our own code must use neither.
target_compile_options(loader32 PRIVATE
  -m32
  $<$<COMPILE_LANGUAGE:C>:-Wall -Wextra -ffreestanding -fno-pie -fno-stack-protector
    -fno-asynchronous-unwind-tables -mgeneral-regs-only>)
# The fixed link address stays clear of 0x400000 (programs) and 0x10000000 (DLLs).
target_link_options(loader32 PRIVATE
  -m32 -static -nostdlib -no-pie -Wl,-Ttext-segment=0x08048000 -Wl,-z,noexecstack)

install(TARGETS loader32 RUNTIME DESTINATION bin)
