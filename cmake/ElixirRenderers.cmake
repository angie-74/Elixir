option(ELIXIR_BUNDLE_RENDERERS "Include the x64 graphics providers in the Windows launcher" ON)
set(ELIXIR_DRIVER_ARCHIVES "${CMAKE_BINARY_DIR}/driver-archives" CACHE PATH "Cache for verified provider packages")

add_library(elixir_renderers STATIC src/graphics/bundled_drivers.cc src/graphics/dxil_provider.cc)
elixir_target(elixir_renderers)
target_link_libraries(elixir_renderers PRIVATE winhttp bcrypt zlibstatic shell32 ole32)

if(ELIXIR_BUNDLE_RENDERERS)
  find_program(ELIXIR_DRIVER_NODE node REQUIRED)
  set(_render_dir "${CMAKE_BINARY_DIR}/renderers")
  set(_render_pack "${CMAKE_SOURCE_DIR}/tools/pack_renderers.mjs")
  set(_render_notice "${CMAKE_SOURCE_DIR}/third_party/mesa-notices.txt")
  set(_render_files "")
  set(_render_resources "")
  foreach(id RANGE 150 157)
    list(APPEND _render_files "${_render_dir}/${id}.bin")
    string(APPEND _render_resources "${id} RCDATA \"${_render_dir}/${id}.bin\"\n")
  endforeach()
  add_custom_command(OUTPUT ${_render_files}
    COMMAND "${ELIXIR_DRIVER_NODE}" "${_render_pack}" "${CMAKE_COMMAND}"
            "${ELIXIR_DRIVER_ARCHIVES}" "${_render_dir}" "${_render_notice}"
    DEPENDS "${_render_pack}" "${_render_notice}"
    VERBATIM)
  add_custom_target(elixir_driver_files DEPENDS ${_render_files})
  set(ELIXIR_DRIVER_RESOURCES "${CMAKE_BINARY_DIR}/graphics_drivers.rc")
  file(GENERATE OUTPUT "${ELIXIR_DRIVER_RESOURCES}" CONTENT "${_render_resources}")
  set_source_files_properties("${ELIXIR_DRIVER_RESOURCES}" PROPERTIES OBJECT_DEPENDS "${_render_files}")
endif()

function(elixir_embed_renderers target)
  if(ELIXIR_BUNDLE_RENDERERS)
    target_sources(${target} PRIVATE "${ELIXIR_DRIVER_RESOURCES}")
    add_dependencies(${target} elixir_driver_files)
  endif()
endfunction()
