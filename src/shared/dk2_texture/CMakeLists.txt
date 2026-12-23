# Standalone component build for the accepted bounded native AC helper.
# Default: production library only (one protected source file). Test sources are
# byte-exact promoted files under tests/native_texture and attach only when the
# probes option is ON; the real library closure is proven via link maps.

cmake_minimum_required(VERSION 3.20)
project(native_texture_ac LANGUAGES CXX)

add_library(native_texture_ac STATIC TqiaAcCoefficients.cpp)
target_compile_features(native_texture_ac PUBLIC cxx_std_17)
target_include_directories(native_texture_ac PUBLIC ${CMAKE_CURRENT_LIST_DIR}/..)
target_compile_options(native_texture_ac PRIVATE
  $<$<CXX_COMPILER_ID:Clang,AppleClang,GNU>:-Wall;-Wextra;-Werror>
  $<$<CXX_COMPILER_ID:MSVC>:/W4;/WX>)

option(NATIVE_TEXTURE_AC_BUILD_PROBES "Build observation probes" OFF)

if(NATIVE_TEXTURE_AC_BUILD_PROBES)
  set(NT_TEST_DIR ${CMAKE_CURRENT_LIST_DIR}/../../../tests/native_texture)
  foreach(_nt_src ac_probe.cpp ac_safety_probe.cpp ac_empty.cpp ac_reference.json)
    if(NOT EXISTS ${NT_TEST_DIR}/${_nt_src})
      message(FATAL_ERROR "promoted test file missing: ${NT_TEST_DIR}/${_nt_src}")
    endif()
  endforeach()

  add_executable(native_ac_probe ${NT_TEST_DIR}/ac_probe.cpp)
  target_link_libraries(native_ac_probe PRIVATE native_texture_ac)

  add_executable(native_ac_safety_probe ${NT_TEST_DIR}/ac_safety_probe.cpp)
  target_link_libraries(native_ac_safety_probe PRIVATE native_texture_ac)

  # Negative control: driver + INERT entry only. MUST NOT link the real library
  # and MUST NOT compile the real body, so this target carries exactly one body.
  add_executable(native_ac_empty_probe ${NT_TEST_DIR}/ac_probe.cpp ${NT_TEST_DIR}/ac_empty.cpp)
  target_include_directories(native_ac_empty_probe PRIVATE ${CMAKE_CURRENT_LIST_DIR}/..)
  target_compile_features(native_ac_empty_probe PRIVATE cxx_std_17)

  if(APPLE)
    foreach(_nt_tgt native_ac_probe native_ac_safety_probe native_ac_empty_probe)
      target_link_options(${_nt_tgt} PRIVATE
        "-Wl,-map,${CMAKE_CURRENT_BINARY_DIR}/${_nt_tgt}.linkmap")
    endforeach()
  endif()
endif()

# Opt-in keeps the accepted AC-only default build unchanged.
option(NATIVE_TEXTURE_IDCT_BUILD_COMPONENT "Build portable IDCT component" OFF)
option(NATIVE_TEXTURE_IDCT_BUILD_PROBES "Build IDCT observation probes" OFF)
if(NATIVE_TEXTURE_IDCT_BUILD_PROBES AND NOT NATIVE_TEXTURE_IDCT_BUILD_COMPONENT)
  message(FATAL_ERROR "IDCT probes require NATIVE_TEXTURE_IDCT_BUILD_COMPONENT")
endif()
if(NATIVE_TEXTURE_IDCT_BUILD_COMPONENT)
  add_library(native_texture_idct STATIC TqiaIdct8.cpp)
  target_compile_features(native_texture_idct PUBLIC cxx_std_17)
  target_include_directories(native_texture_idct PUBLIC ${CMAKE_CURRENT_LIST_DIR}/..)
  target_compile_options(native_texture_idct PRIVATE
    $<$<CXX_COMPILER_ID:Clang,AppleClang,GNU>:-Wall;-Wextra;-Werror>
    $<$<CXX_COMPILER_ID:MSVC>:/W4;/WX>)
  if(NATIVE_TEXTURE_IDCT_BUILD_PROBES)
    set(NT_IDCT_TEST_DIR ${CMAKE_CURRENT_LIST_DIR}/../../../tests/native_texture)
    foreach(_nt_src idct8_probe.cpp idct_block_probe.cpp idct8_alias_fp_probe.cpp
                    idct_block_alias_fp_probe.cpp idct_empty.cpp idct_reference.json)
      if(NOT EXISTS ${NT_IDCT_TEST_DIR}/${_nt_src})
        message(FATAL_ERROR "IDCT test file missing: ${NT_IDCT_TEST_DIR}/${_nt_src}")
      endif()
    endforeach()
    foreach(_nt_kind idct8 idct_block idct8_alias_fp idct_block_alias_fp)
      add_executable(native_${_nt_kind}_probe ${NT_IDCT_TEST_DIR}/${_nt_kind}_probe.cpp)
      target_link_libraries(native_${_nt_kind}_probe PRIVATE native_texture_idct)
    endforeach()
    foreach(_nt_kind idct8 idct_block)
      add_executable(native_${_nt_kind}_empty_probe
        ${NT_IDCT_TEST_DIR}/${_nt_kind}_probe.cpp ${NT_IDCT_TEST_DIR}/idct_empty.cpp)
      target_compile_features(native_${_nt_kind}_empty_probe PRIVATE cxx_std_17)
      target_include_directories(native_${_nt_kind}_empty_probe PRIVATE ${CMAKE_CURRENT_LIST_DIR}/..)
    endforeach()
    if(APPLE)
      foreach(_nt_tgt native_idct8_probe native_idct_block_probe
                      native_idct8_alias_fp_probe native_idct_block_alias_fp_probe
                      native_idct8_empty_probe native_idct_block_empty_probe)
        target_link_options(${_nt_tgt} PRIVATE
          "-Wl,-map,${CMAKE_CURRENT_BINARY_DIR}/${_nt_tgt}.linkmap")
      endforeach()
    endif()
  endif()
endif()

# Color is opt-in; the existing AC/IDCT defaults stay unchanged.
option(NATIVE_TEXTURE_COLOR_BUILD_COMPONENT "Build portable opaque color component" OFF)
option(NATIVE_TEXTURE_COLOR_BUILD_PROBES "Build opaque color observation probes" OFF)
if(NATIVE_TEXTURE_COLOR_BUILD_PROBES AND NOT NATIVE_TEXTURE_COLOR_BUILD_COMPONENT)
  message(FATAL_ERROR "Color probes require NATIVE_TEXTURE_COLOR_BUILD_COMPONENT")
endif()
if(NATIVE_TEXTURE_COLOR_BUILD_COMPONENT)
  add_library(native_texture_color STATIC TqiaColorOpaque.cpp)
  target_compile_features(native_texture_color PUBLIC cxx_std_17)
  target_include_directories(native_texture_color PUBLIC ${CMAKE_CURRENT_LIST_DIR}/..)
  target_compile_options(native_texture_color PRIVATE
    $<$<CXX_COMPILER_ID:Clang,AppleClang,GNU>:-Wall;-Wextra;-Werror>
    $<$<CXX_COMPILER_ID:MSVC>:/W4;/WX>)
  if(NATIVE_TEXTURE_COLOR_BUILD_PROBES)
    set(NT_COLOR_TEST_DIR ${CMAKE_CURRENT_LIST_DIR}/../../../tests/native_texture)
    foreach(_nt_src color_probe.cpp color_alias_fp_probe.cpp color_empty.cpp color_reference.json)
      if(NOT EXISTS ${NT_COLOR_TEST_DIR}/${_nt_src})
        message(FATAL_ERROR "Color test file missing: ${NT_COLOR_TEST_DIR}/${_nt_src}")
      endif()
    endforeach()
    foreach(_nt_kind color color_alias_fp)
      add_executable(native_${_nt_kind}_probe ${NT_COLOR_TEST_DIR}/${_nt_kind}_probe.cpp)
      target_link_libraries(native_${_nt_kind}_probe PRIVATE native_texture_color)
    endforeach()
    add_executable(native_color_empty_probe
      ${NT_COLOR_TEST_DIR}/color_probe.cpp ${NT_COLOR_TEST_DIR}/color_empty.cpp)
    target_compile_features(native_color_empty_probe PRIVATE cxx_std_17)
    target_include_directories(native_color_empty_probe PRIVATE ${CMAKE_CURRENT_LIST_DIR}/..)
    if(APPLE)
      foreach(_nt_tgt native_color_probe native_color_alias_fp_probe native_color_empty_probe)
        target_link_options(${_nt_tgt} PRIVATE
          "-Wl,-map,${CMAKE_CURRENT_BINARY_DIR}/${_nt_tgt}.linkmap")
      endforeach()
    endif()
  endif()
endif()

# DC is opt-in; legacy component/probe defaults remain unchanged.
option(NATIVE_TEXTURE_DC_BUILD_COMPONENT "Build portable DC predictor component" OFF)
option(NATIVE_TEXTURE_DC_BUILD_PROBES "Build DC observation probes" OFF)
if(NATIVE_TEXTURE_DC_BUILD_PROBES AND NOT NATIVE_TEXTURE_DC_BUILD_COMPONENT)
  message(FATAL_ERROR "DC probes require NATIVE_TEXTURE_DC_BUILD_COMPONENT")
endif()
if(NATIVE_TEXTURE_DC_BUILD_COMPONENT)
  add_library(native_texture_dc STATIC TqiaDcPredictor.cpp)
  target_compile_features(native_texture_dc PUBLIC cxx_std_17)
  target_include_directories(native_texture_dc PUBLIC ${CMAKE_CURRENT_LIST_DIR}/..)
  target_compile_options(native_texture_dc PRIVATE
    $<$<CXX_COMPILER_ID:Clang,AppleClang,GNU>:-Wall;-Wextra;-Werror>
    $<$<CXX_COMPILER_ID:MSVC>:/W4;/WX>)
  if(NATIVE_TEXTURE_DC_BUILD_PROBES)
    set(NT_DC_TEST_DIR ${CMAKE_CURRENT_LIST_DIR}/../../../tests/native_texture)
    foreach(_nt_src dc_probe.cpp dc_safety_probe.cpp dc_empty.cpp dc_reference.json)
      if(NOT EXISTS ${NT_DC_TEST_DIR}/${_nt_src})
        message(FATAL_ERROR "DC test file missing: ${NT_DC_TEST_DIR}/${_nt_src}")
      endif()
    endforeach()
    foreach(_nt_kind dc dc_safety)
      add_executable(native_${_nt_kind}_probe ${NT_DC_TEST_DIR}/${_nt_kind}_probe.cpp)
      target_link_libraries(native_${_nt_kind}_probe PRIVATE native_texture_dc)
    endforeach()
    add_executable(native_dc_empty_probe
      ${NT_DC_TEST_DIR}/dc_probe.cpp ${NT_DC_TEST_DIR}/dc_empty.cpp)
    target_compile_features(native_dc_empty_probe PRIVATE cxx_std_17)
    target_include_directories(native_dc_empty_probe PRIVATE ${CMAKE_CURRENT_LIST_DIR}/..)
    if(APPLE)
      foreach(_nt_tgt native_dc_probe native_dc_safety_probe native_dc_empty_probe)
        target_link_options(${_nt_tgt} PRIVATE
          "-Wl,-map,${CMAKE_CURRENT_BINARY_DIR}/${_nt_tgt}.linkmap")
      endforeach()
    endif()
  endif()
endif()

# Entry is opt-in; every existing component/probe default above stays unchanged.
option(NATIVE_TEXTURE_ENTRY_BUILD_COMPONENT "Build portable fixed-profile texture entry" OFF)
option(NATIVE_TEXTURE_ENTRY_BUILD_PROBES "Build texture entry observation probes" OFF)
if(NATIVE_TEXTURE_ENTRY_BUILD_PROBES AND NOT NATIVE_TEXTURE_ENTRY_BUILD_COMPONENT)
  message(FATAL_ERROR "entry probes require NATIVE_TEXTURE_ENTRY_BUILD_COMPONENT")
endif()
if(NATIVE_TEXTURE_ENTRY_BUILD_COMPONENT)
  # The real entry composes DC/IDCT/color bodies; AC always exists. No silent promotion.
  foreach(_nt_req NATIVE_TEXTURE_DC_BUILD_COMPONENT NATIVE_TEXTURE_IDCT_BUILD_COMPONENT
                  NATIVE_TEXTURE_COLOR_BUILD_COMPONENT)
    if(NOT ${_nt_req})
      message(FATAL_ERROR "entry component requires ${_nt_req}=ON")
    endif()
  endforeach()
  add_library(native_texture_entry STATIC TqiaTextureDecoder.cpp TqiaTextureResource.cpp)
  target_compile_features(native_texture_entry PUBLIC cxx_std_17)
  target_include_directories(native_texture_entry PUBLIC ${CMAKE_CURRENT_LIST_DIR}/..)
  target_compile_options(native_texture_entry PRIVATE
    $<$<CXX_COMPILER_ID:Clang,AppleClang,GNU>:-Wall;-Wextra;-Werror>
    $<$<CXX_COMPILER_ID:MSVC>:/W4;/WX>)
  target_link_libraries(native_texture_entry PRIVATE
    native_texture_dc native_texture_ac native_texture_idct native_texture_color)
  if(NATIVE_TEXTURE_ENTRY_BUILD_PROBES)
    set(NT_ENTRY_TEST_DIR ${CMAKE_CURRENT_LIST_DIR}/../../../tests/native_texture)
    foreach(_nt_src texture_probe.cpp texture_safety_probe.cpp texture_empty.cpp texture_reference.json)
      if(NOT EXISTS ${NT_ENTRY_TEST_DIR}/${_nt_src})
        message(FATAL_ERROR "entry test file missing: ${NT_ENTRY_TEST_DIR}/${_nt_src}")
      endif()
    endforeach()
    add_executable(native_texture_probe ${NT_ENTRY_TEST_DIR}/texture_probe.cpp)
    target_link_libraries(native_texture_probe PRIVATE native_texture_entry)
    add_executable(native_texture_safety_probe ${NT_ENTRY_TEST_DIR}/texture_safety_probe.cpp)
    target_link_libraries(native_texture_safety_probe PRIVATE native_texture_entry)
    # True missing-body control: driver + inert stub only, no component library link.
    add_executable(native_texture_empty_probe
      ${NT_ENTRY_TEST_DIR}/texture_probe.cpp ${NT_ENTRY_TEST_DIR}/texture_empty.cpp)
    target_compile_features(native_texture_empty_probe PRIVATE cxx_std_17)
    target_include_directories(native_texture_empty_probe PRIVATE ${CMAKE_CURRENT_LIST_DIR}/..)
    if(APPLE)
      foreach(_nt_tgt native_texture_probe native_texture_safety_probe native_texture_empty_probe)
        target_link_options(${_nt_tgt} PRIVATE
          "-Wl,-map,${CMAKE_CURRENT_BINARY_DIR}/${_nt_tgt}.linkmap")
      endforeach()
    endif()
  endif()
endif()
# Cache acquisition is opt-in; every existing default above stays unchanged.
option(NATIVE_TEXTURE_CACHE_BUILD_COMPONENT "Build TCHC cache acquisition component" OFF)
option(NATIVE_TEXTURE_CACHE_BUILD_PROBES "Build cache acquisition observation probes" OFF)
if(NATIVE_TEXTURE_CACHE_BUILD_PROBES AND NOT NATIVE_TEXTURE_CACHE_BUILD_COMPONENT)
  message(FATAL_ERROR "cache probes require NATIVE_TEXTURE_CACHE_BUILD_COMPONENT")
endif()
if(NATIVE_TEXTURE_CACHE_BUILD_COMPONENT AND NOT NATIVE_TEXTURE_ENTRY_BUILD_COMPONENT)
  message(FATAL_ERROR "cache component requires NATIVE_TEXTURE_ENTRY_BUILD_COMPONENT")
endif()
if(NATIVE_TEXTURE_CACHE_BUILD_COMPONENT)
  add_library(native_texture_cache STATIC TchcTexture16.cpp)
  target_compile_features(native_texture_cache PUBLIC cxx_std_17)
  target_include_directories(native_texture_cache PUBLIC ${CMAKE_CURRENT_LIST_DIR}/..)
  target_compile_options(native_texture_cache PRIVATE
    $<$<CXX_COMPILER_ID:Clang,AppleClang,GNU>:-Wall;-Wextra;-Werror>
    $<$<CXX_COMPILER_ID:MSVC>:/W4;/WX>)
  target_link_libraries(native_texture_cache PRIVATE native_texture_entry)
  if(NATIVE_TEXTURE_CACHE_BUILD_PROBES)
    set(NT_CACHE_TEST_DIR ${CMAKE_CURRENT_LIST_DIR}/../../../tests/native_texture)
    foreach(_nt_src cache_resource_probe.cpp cache_resource_safety_probe.cpp cache_resource_empty.cpp)
      if(NOT EXISTS ${NT_CACHE_TEST_DIR}/${_nt_src})
        message(FATAL_ERROR "cache test file missing: ${NT_CACHE_TEST_DIR}/${_nt_src}")
      endif()
    endforeach()
    add_executable(native_cache_resource_probe ${NT_CACHE_TEST_DIR}/cache_resource_probe.cpp)
    target_link_libraries(native_cache_resource_probe PRIVATE native_texture_cache)
    add_executable(native_cache_resource_safety_probe ${NT_CACHE_TEST_DIR}/cache_resource_safety_probe.cpp)
    target_link_libraries(native_cache_resource_safety_probe PRIVATE native_texture_cache)
    add_executable(native_cache_resource_empty_probe ${NT_CACHE_TEST_DIR}/cache_resource_probe.cpp ${NT_CACHE_TEST_DIR}/cache_resource_empty.cpp)
    target_compile_features(native_cache_resource_empty_probe PRIVATE cxx_std_17)
    target_include_directories(native_cache_resource_empty_probe PRIVATE ${CMAKE_CURRENT_LIST_DIR}/..)
    if(APPLE)
      foreach(_nt_tgt native_cache_resource_probe native_cache_resource_safety_probe native_cache_resource_empty_probe)
        target_link_options(${_nt_tgt} PRIVATE
          "-Wl,-map,${CMAKE_CURRENT_BINARY_DIR}/${_nt_tgt}.linkmap")
      endforeach()
    endif()
  endif()
endif()
