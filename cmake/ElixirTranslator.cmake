find_program(ELIXIR_RUSTC rustc HINTS "$ENV{USERPROFILE}/.cargo/bin" REQUIRED)
set(arm_cpu_source "${CMAKE_SOURCE_DIR}/src/arm64/cpu/rust")
set(arm_cpu_lib "${CMAKE_CURRENT_BINARY_DIR}/arm_translator.lib")
file(GLOB_RECURSE arm_cpu_files CONFIGURE_DEPENDS "${arm_cpu_source}/*.rs")
add_custom_command(
  OUTPUT "${arm_cpu_lib}"
  COMMAND "${ELIXIR_RUSTC}" --edition=2021 --crate-type=staticlib --crate-name elixir_translator
          --target x86_64-pc-windows-msvc -C opt-level=3 -C lto=fat -C codegen-units=1 -C panic=abort
          -C target-feature=+crt-static "--remap-path-prefix=${CMAKE_SOURCE_DIR}=elixir"
          "${arm_cpu_source}/lib.rs" -o "${arm_cpu_lib}"
  DEPENDS ${arm_cpu_files}
  VERBATIM)
add_custom_target(elixir_translator DEPENDS "${arm_cpu_lib}")
add_library(elixir_arm64_cpu STATIC src/arm64/cpu/machine.cc)
add_dependencies(elixir_arm64_cpu elixir_translator)
elixir_target(elixir_arm64_cpu)
target_compile_features(elixir_arm64_cpu PRIVATE cxx_std_20)
target_compile_options(elixir_arm64_cpu PRIVATE /clang:-mcx16)
target_link_libraries(elixir_arm64_cpu PRIVATE "${arm_cpu_lib}" userenv ws2_32 bcrypt ntdll advapi32 synchronization)
if(TARGET GTest::gtest_main AND EXISTS "${CMAKE_SOURCE_DIR}/tests/windows/arm64/cpu_test.cc")
  add_executable(elixir_arm64_cpu_test tests/windows/arm64/cpu_test.cc)
  elixir_target(elixir_arm64_cpu_test)
  target_link_libraries(elixir_arm64_cpu_test PRIVATE elixir_arm64_cpu GTest::gtest_main)
  add_test(NAME arm64_cpu COMMAND elixir_arm64_cpu_test)
  set(arm_test_exe "${CMAKE_CURRENT_BINARY_DIR}/elixir_translator_tests.exe")
  add_custom_command(
    OUTPUT "${arm_test_exe}"
    COMMAND "${ELIXIR_RUSTC}" --edition=2021 --test --crate-name elixir_translator_tests
            --target x86_64-pc-windows-msvc -C opt-level=2 -C overflow-checks=on
            -C target-feature=+crt-static "-Clink-arg=$<TARGET_FILE:elixir_arm64_cpu>"
            "-Clink-arg=libcpmt.lib" "--remap-path-prefix=${CMAKE_SOURCE_DIR}=elixir"
            "${arm_cpu_source}/lib.rs" -o "${arm_test_exe}"
    DEPENDS ${arm_cpu_files} elixir_arm64_cpu
    VERBATIM)
  add_custom_target(elixir_arm64_rust_test DEPENDS "${arm_test_exe}")
  add_dependencies(elixir_arm64_cpu_test elixir_arm64_rust_test)
  add_test(NAME arm64_rust COMMAND "${arm_test_exe}")
endif()
