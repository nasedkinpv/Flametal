# The native game in one process: GameSession (src/native_game) drawn by the
# host core, a Metal 4 renderer, in an AppKit window. No bridge file, no
# second process; the core and the player are what a tablet build shares.
#   cmake -S src/native_host -B build/native-host-release -DCMAKE_BUILD_TYPE=Release
#   cmake --build build/native-host-release --target native_play
cmake_minimum_required(VERSION 3.25)
set(CMAKE_OSX_DEPLOYMENT_TARGET 26.0 CACHE STRING "Metal 4 needs macOS 26")
project(dk2_native_host CXX OBJCXX)
# The same arithmetic on every CPU (ARM fuses multiply-adds by default): the simulation must play the
# same game from the same commands on a Mac, Linux, Windows or in a browser (DetMath.h).
add_compile_options(-ffp-contract=off)
get_filename_component(FLAMETAL_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
add_compile_options("-ffile-prefix-map=${FLAMETAL_ROOT}=.")  # a release names no path of the machine that built it (__FILE__)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_OBJCXX_STANDARD 17)
set(CMAKE_OBJCXX_STANDARD_REQUIRED ON)
set(CMAKE_OBJCXX_EXTENSIONS OFF)

if(CMAKE_SYSTEM_NAME STREQUAL "iOS")  # Xcode's own warnings beyond the Mac build's -Wall -Wextra
    set(CMAKE_XCODE_ATTRIBUTE_GCC_WARN_64_TO_32_BIT_CONVERSION NO)
    set(CMAKE_XCODE_ATTRIBUTE_CLANG_WARN_IMPLICIT_SIGN_CONVERSION NO)
endif()
get_filename_component(REPO_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
# The game as a library: native_game_session and what it links.
add_subdirectory("${REPO_ROOT}/src/native_game" "${CMAKE_BINARY_DIR}/native_game" EXCLUDE_FROM_ALL)

# The shaders travel inside the binary as source and are compiled when the
# core starts: no metallib to find at run time, no Metal toolchain to build.
# Two libraries (the shadows' is only built where the device can trace), each
# after the types they share.
foreach(shader HostShaderTypes HostShaders HostShadows)
    file(READ "${CMAKE_CURRENT_LIST_DIR}/${shader}.metal" ${shader})
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_LIST_DIR}/${shader}.metal")
endforeach()
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/generated/HostShaders.inc" @ONLY CONTENT
"static const char kShaderSource[] = R\"DK2METAL(@HostShaderTypes@@HostShaders@)DK2METAL\";
static const char kShadowShaderSource[] = R\"DK2METAL(@HostShaderTypes@@HostShadows@)DK2METAL\";
")

# The host core: frames of DK2M commands in, Metal out (HostCore.h).
add_library(native_host_core STATIC
    "${CMAKE_CURRENT_LIST_DIR}/HostRenderer.mm"
    "${CMAKE_CURRENT_LIST_DIR}/HostShadows.mm"
    "${CMAKE_CURRENT_LIST_DIR}/HostTextures.mm")
target_include_directories(native_host_core PUBLIC "${CMAKE_CURRENT_LIST_DIR}" "${CMAKE_CURRENT_LIST_DIR}/../shared" PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_link_libraries(native_host_core PUBLIC "-framework Metal" "-framework QuartzCore" "-framework Foundation"
                      "-framework CoreGraphics" "-framework ImageIO" compression)
target_compile_options(native_host_core PRIVATE -Wall -Wextra -Werror -fobjc-arc)

if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
    # The same player in a UIKit scene (ios_main.mm): an app bundle for iPadOS 26.
    #   cmake -S src/native_host -B build/native-ios -G Xcode -DCMAKE_SYSTEM_NAME=iOS
    #         -DCMAKE_XCODE_ATTRIBUTE_DEVELOPMENT_TEAM=<team>
    # The shipped mods ride along in the bundle (mods/<name>/...), each file at its place - not
    # their source/ (generators, prompts, art sources) nor caches.
    file(GLOB_RECURSE DK2_SHIPPED_MODS RELATIVE "${REPO_ROOT}" CONFIGURE_DEPENDS "${REPO_ROOT}/mods/*/*")
    list(FILTER DK2_SHIPPED_MODS EXCLUDE REGEX "^mods/[^/]+/source/|__pycache__|\\.DS_Store$|\\.pyc$")
    set(exclusions "${REPO_ROOT}/tools/native/release-exclusions.txt")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${exclusions}")
    file(STRINGS "${exclusions}" excluded_mod_files REGEX "^[^#]")
    if(excluded_mod_files)
        list(REMOVE_ITEM DK2_SHIPPED_MODS ${excluded_mod_files})
    endif()
    file(GLOB license_texts RELATIVE "${REPO_ROOT}" "${REPO_ROOT}/licenses/*.txt")
    list(APPEND DK2_SHIPPED_MODS LICENSE NOTICE mods/MODEL-LICENSE.md ${license_texts})
    set(DK2_MOD_FILES "")
    foreach(f IN LISTS DK2_SHIPPED_MODS)
        get_filename_component(dir "${f}" DIRECTORY)
        set_source_files_properties("${REPO_ROOT}/${f}" PROPERTIES MACOSX_PACKAGE_LOCATION "Resources/${dir}" HEADER_FILE_ONLY TRUE)
        list(APPEND DK2_MOD_FILES "${REPO_ROOT}/${f}")
    endforeach()
    # The icon: dk2.icon compiled by tools/icon/make_icons.py (Assets.car: the layered icon; the PNGs: its flat
    # pictures), named in ios-Info.plist. Compiled there, not here: the document needs Icon Composer 2 (Xcode 27).
    file(GLOB DK2_ICON_FILES "${REPO_ROOT}/src/icon/ios/*")
    set_source_files_properties(${DK2_ICON_FILES} PROPERTIES MACOSX_PACKAGE_LOCATION Resources HEADER_FILE_ONLY TRUE)
    add_executable(DK2iPad MACOSX_BUNDLE "${CMAKE_CURRENT_LIST_DIR}/ios_main.mm" "${REPO_ROOT}/config/native-render.toml" ${DK2_MOD_FILES}
                   ${DK2_ICON_FILES})
    set_source_files_properties("${REPO_ROOT}/config/native-render.toml" PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
    target_link_libraries(DK2iPad PRIVATE native_host_core native_game_session "-framework UIKit" "-framework UniformTypeIdentifiers")
    target_compile_options(DK2iPad PRIVATE -Wall -Wextra -Werror -fobjc-arc)
    set_target_properties(DK2iPad PROPERTIES
        MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_LIST_DIR}/ios-Info.plist"
        XCODE_ATTRIBUTE_PRODUCT_BUNDLE_IDENTIFIER "dev.native.dk2"
        XCODE_ATTRIBUTE_TARGETED_DEVICE_FAMILY "2"
        XCODE_ATTRIBUTE_CODE_SIGN_STYLE "Automatic"
        XCODE_ATTRIBUTE_IPHONEOS_DEPLOYMENT_TARGET "26.0")
    return()
endif()

# The player: a window, its input, the level menu, one level after another.
add_executable(native_play "${CMAKE_CURRENT_LIST_DIR}/mac_main.mm")
target_link_libraries(native_play PRIVATE native_host_core native_game_session "-framework AppKit")
# The app's icon beside the executable (src/icon: tools/icon/make_icons.py from dk2.icon), for the Dock while the
# program runs outside a bundle; the bundle carries its own (tools/native/package.sh).
add_custom_command(TARGET native_play POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
                   "${REPO_ROOT}/src/icon/macos/AppIcon.icns" "$<TARGET_FILE_DIR:native_play>/AppIcon.icns")
target_compile_options(native_play PRIVATE -Wall -Wextra -Werror -fobjc-arc)
