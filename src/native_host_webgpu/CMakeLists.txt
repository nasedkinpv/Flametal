# The native game drawn by WebGPU in an SDL3 window: Linux, Windows and (for development) macOS;
# the browser through Emscripten + Emdawnwebgpu (tools/native/build_web.sh, web/shell.html). The same GameSession
# and Player (src/native_host/HostPlayer.h) as the Metal app; the host core is WebGpuCore.cpp.
#   tools/native/fetch_wgpu.sh        # wgpu-native into .cache/deps
#   cmake -S src/native_host_webgpu -B build/native-webgpu-release -G Ninja -DCMAKE_BUILD_TYPE=Release
#   cmake --build build/native-webgpu-release --target native_play_webgpu
cmake_minimum_required(VERSION 3.25)
project(dk2_native_webgpu C CXX)
# The same arithmetic on every CPU (DetMath.h): the simulation plays the same game everywhere.
add_compile_options(-ffp-contract=off)
get_filename_component(FLAMETAL_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
add_compile_options("-ffile-prefix-map=${FLAMETAL_ROOT}=.")  # a release names no path of the machine that built it (__FILE__)
if(EMSCRIPTEN)  # C++ exceptions as WebAssembly's own (toml11 and the arguments' parsing throw); off by default there
    add_compile_options(-fwasm-exceptions)
    add_link_options(-fwasm-exceptions)
endif()
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

get_filename_component(REPO_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
add_subdirectory("${REPO_ROOT}/src/native_game" "${CMAKE_BINARY_DIR}/native_game" EXCLUDE_FROM_ALL)

if(EMSCRIPTEN)
    # The browser: SDL3 and webgpu.h (Emdawnwebgpu, over the page's WebGPU) are Emscripten ports.
    add_library(SDL3_port INTERFACE)
    target_compile_options(SDL3_port INTERFACE --use-port=sdl3)
    target_link_options(SDL3_port INTERFACE --use-port=sdl3)
    add_library(SDL3::SDL3 ALIAS SDL3_port)
    add_library(wgpu_native INTERFACE)
    target_compile_options(wgpu_native INTERFACE --use-port=emdawnwebgpu)
    target_link_options(wgpu_native INTERFACE --use-port=emdawnwebgpu)
else()
    find_package(SDL3 REQUIRED CONFIG)

    # wgpu-native, pinned (tools/native/fetch_wgpu.sh); WGPU_NATIVE_DIR to use another.
    if(NOT WGPU_NATIVE_DIR)
        if(APPLE)
            set(WGPU_PLATFORM macos-aarch64)
        elseif(WIN32 AND MINGW)
            set(WGPU_PLATFORM windows-x86_64-gnu)  # tools/native/fetch_windows_deps.sh
        elseif(WIN32)
            set(WGPU_PLATFORM windows-x86_64-msvc)
        elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64")
            set(WGPU_PLATFORM linux-aarch64)
        else()
            set(WGPU_PLATFORM linux-x86_64)
        endif()
        set(WGPU_NATIVE_DIR "${REPO_ROOT}/.cache/deps/wgpu-native-v29.0.1.1-${WGPU_PLATFORM}")
    endif()
    if(NOT EXISTS "${WGPU_NATIVE_DIR}/include/webgpu/webgpu.h")
        message(FATAL_ERROR "wgpu-native not found in ${WGPU_NATIVE_DIR}: run tools/native/fetch_wgpu.sh")
    endif()
    add_library(wgpu_native SHARED IMPORTED)
    if(APPLE)
        set_target_properties(wgpu_native PROPERTIES IMPORTED_LOCATION "${WGPU_NATIVE_DIR}/lib/libwgpu_native.dylib")
    elseif(WIN32)
        if(MINGW)
            set(WGPU_IMPLIB "${WGPU_NATIVE_DIR}/lib/libwgpu_native.dll.a")
        else()
            set(WGPU_IMPLIB "${WGPU_NATIVE_DIR}/lib/wgpu_native.dll.lib")
        endif()
        set_target_properties(wgpu_native PROPERTIES IMPORTED_LOCATION "${WGPU_NATIVE_DIR}/lib/wgpu_native.dll" IMPORTED_IMPLIB "${WGPU_IMPLIB}")
    else()
        # No SONAME in it: linked by name, so the program finds it by its RUNPATH, not the build's path.
        set_target_properties(wgpu_native PROPERTIES IMPORTED_LOCATION "${WGPU_NATIVE_DIR}/lib/libwgpu_native.so" IMPORTED_NO_SONAME TRUE)
    endif()
    target_include_directories(wgpu_native INTERFACE "${WGPU_NATIVE_DIR}/include")
endif()

# The shaders travel inside the binary as source, compiled when the core starts.
file(READ "${CMAKE_CURRENT_LIST_DIR}/WebGpuShaders.wgsl" WebGpuShaders)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_LIST_DIR}/WebGpuShaders.wgsl")
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/generated/WebGpuShaders.inc" @ONLY CONTENT
"static const char kWgslSource[] = R\"DK2WGSL(@WebGpuShaders@)DK2WGSL\";
")

add_executable(native_play_webgpu
    "${CMAKE_CURRENT_LIST_DIR}/sdl_main.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/WebGpuCore.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/WebGpuSurface.cpp")
# src/icon: the icon for every platform, made from dk2.icon by tools/icon/make_icons.py (window/WindowIcon.inc
# for the SDL window, windows/flametal.ico for the exe, web/ for the page).
target_include_directories(native_play_webgpu PRIVATE "${CMAKE_CURRENT_LIST_DIR}" "${REPO_ROOT}/src/native_host" "${REPO_ROOT}/src/shared"
                           "${CMAKE_CURRENT_BINARY_DIR}/generated" "${REPO_ROOT}/src/icon/window")
target_link_libraries(native_play_webgpu PRIVATE native_game_session native_lodepng wgpu_native SDL3::SDL3)
# The game's sound out through SDL3 here (Audio.cpp; the Metal app keeps AudioQueue).
target_compile_definitions(native_game_session PRIVATE FLAMETAL_SDL_AUDIO)
target_link_libraries(native_game_session PUBLIC SDL3::SDL3)
target_compile_options(native_play_webgpu PRIVATE -Wall -Wextra -Werror)
if(EMSCRIPTEN)
    # The files no release carries (tools/native/release-exclusions.txt) stay out of the packed mods too.
    file(STRINGS "${REPO_ROOT}/tools/native/release-exclusions.txt" EXCLUDED REGEX "^[^#]")
    set(WEB_EXCLUDES)
    foreach(path IN LISTS EXCLUDED)
        list(APPEND WEB_EXCLUDES "SHELL:--exclude-file */${path}")
    endforeach()
    # The mods with skinned models of their own (Data/Models) are not packed: a visit would grow from 9 MB to 105 MB.
    file(GLOB MODEL_DIRS ${REPO_ROOT}/mods/*/Data/Models)
    foreach(dir ${MODEL_DIRS})
        get_filename_component(mod "${dir}/../.." ABSOLUTE)
        get_filename_component(mod "${mod}" NAME)
        list(APPEND WEB_EXCLUDES "SHELL:--exclude-file */mods/${mod}/*")
    endforeach()
    # index.html (web/shell.html) + index.js/.wasm/.data: the page asks for the device and the
    # player's game folder, then starts main (INVOKE_RUN=0). The shipped config and mods are packed.
    set_target_properties(native_play_webgpu PROPERTIES OUTPUT_NAME index SUFFIX ".html")
    set_property(TARGET native_play_webgpu APPEND PROPERTY LINK_DEPENDS "${CMAKE_CURRENT_LIST_DIR}/web/shell.html")
    target_link_options(native_play_webgpu PRIVATE
        --shell-file "${CMAKE_CURRENT_LIST_DIR}/web/shell.html"
        "SHELL:--preload-file ${REPO_ROOT}/config/native-render.toml@/flametal/config/native-render.toml"
        "SHELL:--preload-file ${REPO_ROOT}/mods@/flametal/mods" "SHELL:--exclude-file */source/*" ${WEB_EXCLUDES}
        -sENVIRONMENT=web -sINVOKE_RUN=0 -sEXIT_RUNTIME=0 -sFORCE_FILESYSTEM=1 -lidbfs.js
        "-sEXPORTED_RUNTIME_METHODS=['FS','callMain','IDBFS']"
        -sALLOW_MEMORY_GROWTH=1 -sINITIAL_MEMORY=512MB -sMAXIMUM_MEMORY=4GB -sSTACK_SIZE=16MB)
    # Share the README artwork. The web package takes index.*; both files stay
    # beside the shell, outside the game's virtual filesystem.
    configure_file("${REPO_ROOT}/docs/brand/flametal.svg" index.flametal.svg COPYONLY)
    configure_file("${REPO_ROOT}/docs/screenshots/dungeon.jpg" index.dungeon.jpg COPYONLY)
    # The page's icons and its manifest beside it (shell.html links them by their names).
    file(GLOB WEB_ICON_FILES "${REPO_ROOT}/src/icon/web/*")
    add_custom_command(TARGET native_play_webgpu POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
                       ${WEB_ICON_FILES} "${CMAKE_CURRENT_LIST_DIR}/web/manifest.webmanifest" $<TARGET_FILE_DIR:native_play_webgpu>)
else()
    # Its libraries beside it in a release (tools/native/package.sh), else in the fetched copy.
    set_target_properties(native_play_webgpu PROPERTIES BUILD_RPATH "\$ORIGIN;${WGPU_NATIVE_DIR}/lib")
endif()
if(WIN32)  # the DLLs beside the executable, as Windows looks for them
    set_target_properties(native_play_webgpu PROPERTIES WIN32_EXECUTABLE ON)  # a window, no console (SDL_main's WinMain)
    # The program's icon as a resource (flametal.rc names flametal.ico; found by the include path).
    enable_language(RC)
    target_sources(native_play_webgpu PRIVATE "${CMAKE_CURRENT_LIST_DIR}/flametal.rc")
    set_source_files_properties("${CMAKE_CURRENT_LIST_DIR}/flametal.rc" PROPERTIES
                                OBJECT_DEPENDS "${REPO_ROOT}/src/icon/windows/flametal.ico"
                                INCLUDE_DIRECTORIES "${REPO_ROOT}/src/icon/windows")
    add_custom_command(TARGET native_play_webgpu POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${WGPU_NATIVE_DIR}/lib/wgpu_native.dll" $<TARGET_RUNTIME_DLLS:native_play_webgpu> $<TARGET_FILE_DIR:native_play_webgpu>
        COMMAND_EXPAND_LISTS)
endif()
