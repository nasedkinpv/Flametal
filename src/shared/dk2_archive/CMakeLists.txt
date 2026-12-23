cmake_minimum_required(VERSION 3.20)
project(dk2_native_archive LANGUAGES CXX)

option(DK2_ARCHIVE_BUILD_PROBES "Build archive contract probes" OFF)

add_library(dk2_wad_member STATIC WadMember2048.cpp)
target_include_directories(dk2_wad_member PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_features(dk2_wad_member PUBLIC cxx_std_17)

if(MSVC)
  target_compile_options(dk2_wad_member PRIVATE /W4 /WX)
else()
  target_compile_options(dk2_wad_member PRIVATE -Wall -Wextra -Werror -pedantic)
endif()

if(DK2_ARCHIVE_BUILD_PROBES)
  get_filename_component(DK2_REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../.." ABSOLUTE)
  set(DK2_TEST_DIR "${DK2_REPO_ROOT}/tests/native_archive")

  add_executable(wad_member_probe ${DK2_TEST_DIR}/wad_member_probe.cpp)
  target_link_libraries(wad_member_probe PRIVATE dk2_wad_member)

  add_executable(wad_member_empty
    ${DK2_TEST_DIR}/wad_member_probe.cpp
    ${DK2_TEST_DIR}/wad_member_empty.cpp
  )
  target_link_libraries(wad_member_empty PRIVATE dk2_wad_member)

  add_executable(wad_member_safety ${DK2_TEST_DIR}/wad_member_safety.cpp)
  target_link_libraries(wad_member_safety PRIVATE dk2_wad_member)

  foreach(_probe wad_member_probe wad_member_empty wad_member_safety)
    if(MSVC)
      target_compile_options(${_probe} PRIVATE /W4 /WX)
    else()
      target_compile_options(${_probe} PRIVATE -Wall -Wextra -Werror -pedantic)
    endif()
    if(APPLE)
      target_link_options(${_probe} PRIVATE "SHELL:-Wl,-map,${CMAKE_CURRENT_BINARY_DIR}/${_probe}.map")
    endif()
  endforeach()
endif()
