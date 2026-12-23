# A Windows (x86_64) build made on Linux: clang targeting mingw-w64 (Arch: clang mingw-w64-gcc; Debian: clang g++-mingw-w64):
#   tools/native/fetch_windows_deps.sh
#   cmake -S src/native_host_webgpu -B build/native-webgpu-windows -G Ninja -DCMAKE_BUILD_TYPE=Release \
#         -DCMAKE_TOOLCHAIN_FILE=cmake/toolchain-mingw64.cmake
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
# clang, as on every other platform (the same diagnostics and code), with mingw-w64's headers,
# runtime and linker.
set(CMAKE_C_COMPILER clang)
set(CMAKE_CXX_COMPILER clang++)
set(CMAKE_C_COMPILER_TARGET x86_64-w64-mingw32)
set(CMAKE_CXX_COMPILER_TARGET x86_64-w64-mingw32)
set(CMAKE_RC_COMPILER x86_64-w64-mingw32-windres)
get_filename_component(_root "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
set(CMAKE_FIND_ROOT_PATH /usr/x86_64-w64-mingw32 "${_root}/.cache/deps/SDL3-3.4.20/x86_64-w64-mingw32")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
# The C++ runtime inside the executable: no libstdc++/libgcc DLLs to ship beside it.
set(CMAKE_EXE_LINKER_FLAGS_INIT "-static-libgcc -static-libstdc++ -static")
# std::thread over mingw's winpthreads, linked in as well (clang does not add it on its own).
set(CMAKE_CXX_STANDARD_LIBRARIES "-lwinpthread")
set(CMAKE_C_STANDARD_LIBRARIES "-lwinpthread")
# A release without the static libraries' debug sections (21 MB -> 4.4 MB).
set(CMAKE_EXE_LINKER_FLAGS_RELEASE_INIT "-s")
