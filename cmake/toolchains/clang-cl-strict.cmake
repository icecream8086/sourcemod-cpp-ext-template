# Windows host-only strict profile for clang-cl 23.
#
# Use from a Visual Studio developer environment (vcvarsall / msvc-dev-cmd) so
# the Windows SDK and MSVC import libraries are visible. Example:
#
#   cmake --preset windows-host-release
#
# Or explicitly:
#   cmake -S . -B build-win -G Ninja -DCMAKE_BUILD_TYPE=Release `
#     -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/clang-cl-strict.cmake `
#     -DTEMPLATE_BUILD_EXTENSION=OFF

if(NOT WIN32)
    message(FATAL_ERROR "clang-cl-strict.cmake is intended for a native Windows build host.")
endif()

if(NOT TEMPLATE_CLANG_CL AND DEFINED ENV{TEMPLATE_CLANG_CL})
    set(TEMPLATE_CLANG_CL "$ENV{TEMPLATE_CLANG_CL}" CACHE FILEPATH "" FORCE)
endif()
if(NOT TEMPLATE_CLANG_CL)
    find_program(TEMPLATE_CLANG_CL NAMES clang-cl clang-cl-23)
endif()
if(NOT TEMPLATE_CLANG_CL)
    message(FATAL_ERROR
        "clang-cl (LLVM 23) not found. Install LLVM 23 and run from a Visual "
        "Studio developer environment (or add LLVM\\bin to PATH).")
endif()

set(CMAKE_CXX_COMPILER "${TEMPLATE_CLANG_CL}" CACHE FILEPATH "" FORCE)
set(CMAKE_C_COMPILER "${TEMPLATE_CLANG_CL}" CACHE FILEPATH "" FORCE)
if(DEFINED TEMPLATE_ARCH AND TEMPLATE_ARCH STREQUAL "32")
    set(CMAKE_CXX_COMPILER_TARGET "i686-pc-windows-msvc" CACHE STRING "" FORCE)
    set(CMAKE_C_COMPILER_TARGET "i686-pc-windows-msvc" CACHE STRING "" FORCE)
elseif(DEFINED TEMPLATE_ARCH AND TEMPLATE_ARCH STREQUAL "64")
    set(CMAKE_CXX_COMPILER_TARGET "x86_64-pc-windows-msvc" CACHE STRING "" FORCE)
    set(CMAKE_C_COMPILER_TARGET "x86_64-pc-windows-msvc" CACHE STRING "" FORCE)
endif()
set(CMAKE_CXX_STANDARD 20 CACHE STRING "" FORCE)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
