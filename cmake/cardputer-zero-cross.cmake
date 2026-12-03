# Cross-compile for Cardputer Zero (AArch64 Debian 13, glibc 2.41) from an
# x86_64 development machine. Tool paths are caller-supplied and do not rely
# on a developer-specific directory.
#
# Required inputs: Zig 0.17.1 and a matching Debian 13 ARM64 sysroot.
# Example:
#   cmake -S . -B build-arm64 \
#     -DCMAKE_TOOLCHAIN_FILE=cmake/cardputer-zero-cross.cmake \
#     -DZIG_EXECUTABLE=/path/to/zig \
#     -DCARDPUTER_SYSROOT=/path/to/debian-arm64-sysroot \
#     -DCMAKE_BUILD_TYPE=Release
#   cmake --build build-arm64 -j"$(nproc)"
# Run tests natively on the host; cross-compiled tests cannot run on x86_64.

set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)

# The device-matched Debian 13 / glibc 2.41 sysroot has pthread symbols in
# libc. Zig's cross-linker cannot use CMake's native pthread probe reliably,
# so tell FindThreads the target's known libc capability directly.
set(CMAKE_HAVE_LIBC_PTHREAD 1)

if(NOT ZIG_EXECUTABLE)
  message(FATAL_ERROR
    "Set -DZIG_EXECUTABLE=/path/to/zig (Zig 0.17.1 is the verified "
    "cross-compiler).")
endif()
if(NOT CARDPUTER_SYSROOT)
  message(FATAL_ERROR
    "Set -DCARDPUTER_SYSROOT=/path/to/device-matched-sysroot (Debian 13 "
    "ARM64 headers and libraries).")
endif()

# Match the target's Debian 13 glibc version.
set(CARDPUTER_ZIG_TARGET "aarch64-linux-gnu.2.41")

# zig is a single binary with "cc"/"c++" subcommands, not two separate
# executables -- CMAKE_<LANG>_COMPILER_ARG1 is CMake's own documented
# mechanism for a compiler that needs one fixed leading argument, exactly
# this case (no wrapper script needed).
set(CMAKE_C_COMPILER "${ZIG_EXECUTABLE}")
set(CMAKE_C_COMPILER_ARG1 "cc")
set(CMAKE_CXX_COMPILER "${ZIG_EXECUTABLE}")
set(CMAKE_CXX_COMPILER_ARG1 "c++")

# zig cc/c++ is a Clang frontend (confirmed: `zig cc --version` reports
# "clang version ..."), so CMake's own Clang compiler-id detection and
# CMAKE_CXX_STANDARD->-std= flag logic apply unmodified -- no manual
# -std=gnu++17 needed here, unlike build_arm64.py's own per-file command
# construction (this project's CMakeLists.txt already sets
# CMAKE_CXX_STANDARD 17/CMAKE_CXX_STANDARD_REQUIRED ON).
set(CMAKE_C_COMPILER_TARGET "${CARDPUTER_ZIG_TARGET}")
set(CMAKE_CXX_COMPILER_TARGET "${CARDPUTER_ZIG_TARGET}")

# Explicit multiarch include and library paths for Zig's Clang frontend.
# -Wno-date-time suppresses build timestamps embedded by upstream version
# strings and RadioLib metadata.
set(CMAKE_C_FLAGS_INIT
  "-Wno-date-time -isystem ${CARDPUTER_SYSROOT}/usr/include -isystem ${CARDPUTER_SYSROOT}/usr/include/aarch64-linux-gnu")
set(CMAKE_CXX_FLAGS_INIT
  "-Wno-date-time -isystem ${CARDPUTER_SYSROOT}/usr/include -isystem ${CARDPUTER_SYSROOT}/usr/include/aarch64-linux-gnu")
set(CMAKE_EXE_LINKER_FLAGS_INIT
  "-L${CARDPUTER_SYSROOT}/usr/lib/aarch64-linux-gnu")

# Zig statically links its C++ runtime. The device supplies the standard
# glibc runtime libraries used by the executable.

set(CMAKE_FIND_ROOT_PATH "${CARDPUTER_SYSROOT}")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)

# Help CMake find libraries in Debian's multiarch directory.
set(CMAKE_LIBRARY_ARCHITECTURE "aarch64-linux-gnu")

# Needed for CMake's own compiler/feature-detection try_compile steps,
# which run before CMAKE_EXE_LINKER_FLAGS_INIT would otherwise apply in
# some CMake versions -- without this, the very first "is the C++
# compiler Clang and does it support -std=c++17" check can fail to link
# its own tiny probe program.
set(CMAKE_TRY_COMPILE_PLATFORM_VARIABLES ZIG_EXECUTABLE CARDPUTER_SYSROOT)
