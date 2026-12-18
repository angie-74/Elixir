option(ELIXIR_ARM64 "Translate arm64-v8a Android libraries inside Elixir" ON)

if(ELIXIR_ARM64)
  file(TO_CMAKE_PATH "${ELIXIR_ARM64_TEST_DIR}" ELIXIR_ARM64_TEST_DIR)
  include(cmake/ElixirTranslator.cmake)
  add_library(elixir_arm64 STATIC
    src/arm64/android_calls.cc
    src/arm64/opensl.cc
    src/arm64/dispatch.cc
    src/arm64/bridge.cc
    src/arm64/runtime.cc
    src/arm64/jni.cc
    src/arm64/elf/image.cc
  )
  elixir_target(elixir_arm64)
  target_include_directories(elixir_arm64 PRIVATE "${CMAKE_SOURCE_DIR}/include" "${CMAKE_SOURCE_DIR}/third_party/jni/include")
  target_link_libraries(elixir_arm64 PUBLIC elixir_arm64_cpu)
  if(TARGET elixir_vulkan)
    target_sources(elixir_arm64 PRIVATE src/arm64/graphics_callbacks.cc)
    target_compile_definitions(elixir_arm64 PRIVATE ELIXIR_ARM_VULKAN=1)
    target_link_libraries(elixir_arm64 PRIVATE elixir_vulkan)
  endif()
  target_link_libraries(elixir_runtime_core PRIVATE elixir_arm64)
  target_compile_definitions(elixir_runtime_core PRIVATE ELIXIR_HAS_ARM64=1)
  foreach(target IN ITEMS elixir_launcher_core elixir_launcher_ui)
    if(TARGET ${target})
      target_compile_definitions(${target} PRIVATE ELIXIR_HAS_ARM64=1)
    endif()
  endforeach()
  if(TARGET GTest::gtest_main AND EXISTS "${CMAKE_SOURCE_DIR}/tests/windows/arm64/elf_image_test.cc" AND ELIXIR_ARM64_TEST_DIR)
    add_executable(elixir_arm64_elf_test tests/windows/arm64/elf_image_test.cc)
    elixir_target(elixir_arm64_elf_test)
    target_compile_definitions(elixir_arm64_elf_test PRIVATE ELIXIR_ARM64_TEST_DIR="${ELIXIR_ARM64_TEST_DIR}")
    target_link_libraries(elixir_arm64_elf_test PRIVATE elixir_arm64 GTest::gtest_main)
    add_test(NAME arm64_elf COMMAND elixir_arm64_elf_test)
  endif()
endif()

if(TARGET GTest::gtest_main AND ELIXIR_WITH_JNI)
  add_executable(elixir_android_file_checks tests/windows/runtime/android_file_test.cc)
  elixir_target(elixir_android_file_checks)
  target_link_libraries(elixir_android_file_checks PRIVATE elixir_runtime_core GTest::gtest_main)
  add_test(NAME android_file_checks COMMAND elixir_android_file_checks)

  if(ELIXIR_ARM64 AND ELIXIR_ARM64_TEST_DIR)
    add_executable(elixir_arm64_runtime_test tests/windows/arm64/runtime_test.cc)
    elixir_target(elixir_arm64_runtime_test)
    target_compile_definitions(elixir_arm64_runtime_test PRIVATE ELIXIR_HAS_ARM64=1
        ELIXIR_ARM64_TEST_DIR="${ELIXIR_ARM64_TEST_DIR}" ELIXIR_GUEST_RUNTIME_DIR="${ELIXIR_GUEST_RUNTIME_DIR}")
    target_link_libraries(elixir_arm64_runtime_test PRIVATE elixir_runtime_core elixir_arm64 GTest::gtest_main)
    add_test(NAME arm64_runtime COMMAND elixir_arm64_runtime_test)
    if(TARGET elixir_audio)
      add_executable(elixir_arm64_opensl_test tests/windows/arm64/opensl_test.cc)
      elixir_target(elixir_arm64_opensl_test)
      target_compile_definitions(elixir_arm64_opensl_test PRIVATE ELIXIR_ARM64_TEST_DIR="${ELIXIR_ARM64_TEST_DIR}")
      target_link_libraries(elixir_arm64_opensl_test PRIVATE elixir_arm64 elixir_audio GTest::gtest_main)
      add_test(NAME arm64_opensl COMMAND elixir_arm64_opensl_test)
    endif()
  endif()
endif()
