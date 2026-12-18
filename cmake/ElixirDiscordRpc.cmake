# Copyright 2026 Elixir Project Authors
# Licensed under the Apache License, Version 2.0
if(TARGET elixir_discord_rpc)
  return()
endif()

include(FetchContent)
if(NOT TARGET nlohmann_json::nlohmann_json)
  FetchContent_Declare(
    nlohmann_json
    URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz
    URL_HASH SHA256=d6c65aca6b1ed68e7a182f4757257b107ae403032760ed6ef121c9d55e81757d
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
  )
  set(JSON_BuildTests OFF CACHE INTERNAL "")
  set(JSON_Install OFF CACHE INTERNAL "")
  FetchContent_MakeAvailable(nlohmann_json)
endif()

find_program(ELIXIR_CARGO cargo HINTS "$ENV{USERPROFILE}/.cargo/bin" REQUIRED)
set(_rpc_root "${CMAKE_SOURCE_DIR}/src/discord_rpc")
set(_rpc_target "${CMAKE_BINARY_DIR}/discord-target")
set(_rpc_lib "${_rpc_target}/x86_64-pc-windows-msvc/release/elixir_discord_rpc.lib")
set(_rpc_manifest "${_rpc_root}/Cargo.toml")
string(ASCII 31 _rpc_sep)
set(_rpc_flags "-Ctarget-feature=+crt-static${_rpc_sep}--remap-path-prefix=${CMAKE_SOURCE_DIR}=elixir")
if(DEFINED ENV{USERPROFILE})
  string(APPEND _rpc_flags "${_rpc_sep}--remap-path-prefix=$ENV{USERPROFILE}=user")
endif()
set(_rpc_command "${CMAKE_COMMAND}" -E env "CARGO_ENCODED_RUSTFLAGS=${_rpc_flags}" "${ELIXIR_CARGO}")
set(_rpc_options --locked --target x86_64-pc-windows-msvc --manifest-path "${_rpc_manifest}" --target-dir "${_rpc_target}")
add_custom_command(
  OUTPUT "${_rpc_lib}"
  COMMAND ${_rpc_command} build --release --lib ${_rpc_options}
  DEPENDS "${_rpc_manifest}" "${_rpc_root}/Cargo.lock"
          "${_rpc_root}/src/lib.rs" "${_rpc_root}/src/pipe.rs" "${_rpc_root}/src/protocol.rs"
  WORKING_DIRECTORY "${_rpc_root}"
  VERBATIM)
add_custom_target(elixir_discord_build DEPENDS "${_rpc_lib}")
add_library(elixir_discord_rpc INTERFACE)
add_dependencies(elixir_discord_rpc elixir_discord_build)
target_link_libraries(elixir_discord_rpc INTERFACE "${_rpc_lib}" nlohmann_json::nlohmann_json
  userenv ws2_32 bcrypt ntdll advapi32 synchronization)

if(TARGET GTest::gtest_main)
  add_executable(elixir_discord_presence_test tests/windows/runtime/discord_presence_test.cc)
  elixir_target(elixir_discord_presence_test)
  target_link_libraries(elixir_discord_presence_test PRIVATE elixir_runtime_core elixir_discord_rpc GTest::gtest_main)
  add_test(NAME discord_presence COMMAND elixir_discord_presence_test)
  add_test(NAME discord_protocol COMMAND ${_rpc_command} test ${_rpc_options})
  set_tests_properties(discord_protocol PROPERTIES WORKING_DIRECTORY "${_rpc_root}")
endif()
