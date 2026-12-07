# Copyright 2026 Elixir Project Authors
# Licensed under the Apache License, Version 2.0

option(ELIXIR_WITH_MAC "Build the host for Roblox's macOS Intel client" OFF)
if(NOT ELIXIR_WITH_MAC)
  return()
endif()
if(NOT TARGET elixir_vulkan)
  message(FATAL_ERROR "ELIXIR_WITH_MAC needs ELIXIR_WITH_VULKAN")
endif()

set(ELIXIR_SDL3_SOURCE_DIR "" CACHE PATH "An SDL 3 source tree, 3.4 or newer")
if(NOT ELIXIR_SDL3_SOURCE_DIR)
  include(FetchContent)
  FetchContent_Declare(
    elixir_sdl3_source
    URL https://github.com/libsdl-org/SDL/releases/download/release-3.4.22/SDL3-3.4.22.tar.gz
    URL_HASH SHA256=60311d7eb782ba4db8dcf29c01c25e04071973a464a31dd96016dcdbe3ec9427
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
  )
  FetchContent_GetProperties(elixir_sdl3_source)
  if(NOT elixir_sdl3_source_POPULATED)
    FetchContent_Populate(elixir_sdl3_source)
  endif()
  set(ELIXIR_SDL3_SOURCE_DIR "${elixir_sdl3_source_SOURCE_DIR}")
endif()
if(NOT EXISTS "${ELIXIR_SDL3_SOURCE_DIR}/src/dynapi/SDL_dynapi_procs.h")
  message(FATAL_ERROR "ELIXIR_SDL3_SOURCE_DIR is not an SDL 3 source tree: ${ELIXIR_SDL3_SOURCE_DIR}")
endif()

set(SDL_SHARED OFF CACHE BOOL "" FORCE)
set(SDL_STATIC ON CACHE BOOL "" FORCE)
set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
set(SDL_TESTS OFF CACHE BOOL "" FORCE)
set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SDL_INSTALL OFF CACHE BOOL "" FORCE)
set(SDL_GPU OFF CACHE BOOL "" FORCE)
set(SDL_CAMERA OFF CACHE BOOL "" FORCE)
set(SDL_RENDER OFF CACHE BOOL "" FORCE)
set(SDL_STATIC_VCRT ON CACHE BOOL "" FORCE)
set(_elixir_saved_runtime "${CMAKE_MSVC_RUNTIME_LIBRARY}")
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
add_subdirectory("${ELIXIR_SDL3_SOURCE_DIR}" "${CMAKE_BINARY_DIR}/sdl3" EXCLUDE_FROM_ALL)
set(CMAKE_MSVC_RUNTIME_LIBRARY "${_elixir_saved_runtime}")

add_library(elixir_sdl_bridge STATIC src/mac/sdl_bridge.cc)
elixir_target(elixir_sdl_bridge)
target_include_directories(elixir_sdl_bridge PRIVATE "${ELIXIR_SDL3_SOURCE_DIR}/src")

add_library(elixir_mac_support STATIC
  src/mac/bridge_rules.cc src/mac/host_exports.cc src/mac/process_audio.cc src/mac/root_certificates.cc)
elixir_target(elixir_mac_support)
target_link_libraries(elixir_mac_support PUBLIC crypt32 ole32)
target_link_libraries(elixir_sdl_bridge PUBLIC SDL3::SDL3-static elixir_bionic elixir_mac_support)

add_library(elixir_mac_engine_host STATIC src/mac/engine_host.cc)
elixir_target(elixir_mac_engine_host)
target_link_libraries(elixir_mac_engine_host PUBLIC elixir_bionic elixir_vulkan elixir_sdl_bridge elixir_mac_support)

if(TARGET elixir_webview2_sdk)
  add_library(elixir_webkit_bridge STATIC src/mac/webkit_bridge.cc)
  elixir_target(elixir_webkit_bridge)
  target_link_libraries(elixir_webkit_bridge
    PUBLIC elixir_bionic elixir_sdl_bridge elixir_mac_support
    PRIVATE elixir_webview2_sdk nlohmann_json::nlohmann_json)
  target_link_libraries(elixir_mac_engine_host PUBLIC elixir_webkit_bridge)
  target_compile_definitions(elixir_mac_engine_host PUBLIC ELIXIR_MAC_HAS_WEBKIT=1)
endif()

add_executable(elixir_mac_host src/mac/host_main.cc)
elixir_target(elixir_mac_host)
target_link_libraries(elixir_mac_host PRIVATE elixir_mac_engine_host)
target_link_options(elixir_mac_host PRIVATE /STACK:33554432,33554432)

if(TARGET elixir_runtime_core)
  target_sources(elixir_runtime_core PRIVATE src/elixir_runtime/mac_client.cc src/elixir_runtime/mac_presence.cc)
  target_link_libraries(elixir_runtime_core PUBLIC elixir_mac_engine_host)
  target_compile_definitions(elixir_runtime_core PRIVATE ELIXIR_RUNTIME_HAS_MAC=1)
  if(TARGET elixir_jnivm)
    target_sources(elixir_runtime_core PRIVATE src/elixir_runtime/mac_sign_in.cc)
    target_compile_definitions(elixir_runtime_core PRIVATE ELIXIR_RUNTIME_HAS_MAC_SIGN_IN=1)
  endif()
endif()

if(BUILD_TESTING)
  elixir_gtest(elixir_mac_host_test tests/windows/mac/thread_identity_test.cc tests/windows/mac/bridge_rules_test.cc
    tests/windows/mac/host_links_test.cc)
  if(TARGET elixir_runtime_test AND TARGET elixir_roblox_experience)
    target_sources(elixir_runtime_test PRIVATE tests/windows/runtime/mac_presence_test.cc)
  endif()
  if(TARGET elixir_runtime_identity_test)
    target_sources(elixir_runtime_identity_test PRIVATE tests/windows/runtime/mac_sign_in_test.cc)
  endif()
  target_link_libraries(elixir_mac_host_test PRIVATE elixir_mac_support)
endif()
