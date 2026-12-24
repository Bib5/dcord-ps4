# CMake build for the PS4 app, with OpenOrbis (same options as ps4/ui/Makefile).
set(CMAKE_SYSTEM_NAME FreeBSD)
set(CMAKE_SYSTEM_VERSION 12)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
set(CMAKE_CROSSCOMPILING 1)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY) # a whole program would also need crt1.o and link.x

set(OO "$ENV{OO_PS4_TOOLCHAIN}")
set(LLVM "$ENV{PS4_LLVM}")
set(CMAKE_C_COMPILER "${LLVM}/clang")
set(CMAKE_CXX_COMPILER "${LLVM}/clang++")
set(CMAKE_AR "${LLVM}/llvm-ar" CACHE FILEPATH "")
set(CMAKE_RANLIB "${LLVM}/llvm-ranlib" CACHE FILEPATH "")

# Homebrew's clang would otherwise add the macOS headers for what OpenOrbis lacks.
set(FLAGS "--no-default-config --target=x86_64-pc-freebsd12-elf -fPIC -funwind-tables -march=btver2 -isysroot ${OO} -D__ORBIS__ -D_GNU_SOURCE")
set(CMAKE_C_FLAGS_INIT "${FLAGS} -isystem ${OO}/include")
set(CMAKE_CXX_FLAGS_INIT "${FLAGS} -nostdinc++ -isystem ${OO}/include/c++/v1 -isystem ${OO}/include")

set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
