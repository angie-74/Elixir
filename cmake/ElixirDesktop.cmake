find_program(ELIXIR_CARGO cargo HINTS "$ENV{USERPROFILE}/.cargo/bin" REQUIRED)
find_program(ELIXIR_NODE node REQUIRED)
get_filename_component(_node_bin "${ELIXIR_NODE}" DIRECTORY)
find_file(ELIXIR_NPM_CLI npm-cli.js HINTS "${_node_bin}/node_modules/npm/bin"
  "$ENV{APPDATA}/npm/node_modules/npm/bin" REQUIRED)
set(_desktop "${ELIXIR_LAUNCHER_DIR}/desktop")
set(_desktop_dir "${CMAKE_BINARY_DIR}/desktop")
set(_client "${_desktop_dir}/client")
set(_desktop_exe "${_desktop_dir}/publish/Elixir.Desktop.exe")
set(ELIXIR_TAURI_TARGET_DIR "${_desktop_dir}/target" CACHE PATH "Cargo build directory for Elixir Desktop")

set(_desktop_packages "${_desktop}/package.json" "${_desktop}/package-lock.json")
set(_npm_stamp "${_client}/node_modules/.elixir-installed")
add_custom_command(
  OUTPUT "${_npm_stamp}"
  COMMAND "${CMAKE_COMMAND}" -E make_directory "${_client}"
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different ${_desktop_packages} "${_client}"
  COMMAND "${CMAKE_COMMAND}" -E chdir "${_client}" "${ELIXIR_NODE}" "${ELIXIR_NPM_CLI}"
    ci --include=dev --no-fund --no-audit
  COMMAND "${CMAKE_COMMAND}" -E touch "${_npm_stamp}"
  DEPENDS ${_desktop_packages}
  VERBATIM)

file(GLOB _desktop_config CONFIGURE_DEPENDS
  "${_desktop}/index.html" "${_desktop}/tsconfig*.json" "${_desktop}/vite.config.*")
file(GLOB_RECURSE _desktop_web CONFIGURE_DEPENDS "${_desktop}/src/*" "${_desktop}/public/*")
add_custom_command(
  OUTPUT "${_client}/dist/index.html"
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different ${_desktop_config} "${_client}"
  COMMAND "${CMAKE_COMMAND}" -E copy_directory "${_desktop}/src" "${_client}/src"
  COMMAND "${CMAKE_COMMAND}" -E copy_directory "${_desktop}/public" "${_client}/public"
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${ELIXIR_BRANDING_DIR}/elixir-icon-256.png" "${_client}/public/elixir.png"
  COMMAND "${CMAKE_COMMAND}" -E chdir "${_client}" "${ELIXIR_NODE}" "${ELIXIR_NPM_CLI}" run build
  DEPENDS "${_npm_stamp}" ${_desktop_config} ${_desktop_web} "${ELIXIR_BRANDING_DIR}/elixir-icon-256.png"
  VERBATIM)

set(_tauri "${_desktop}/src-tauri")
set(_tauri_config "${_tauri}/Cargo.toml" "${_tauri}/Cargo.lock" "${_tauri}/build.rs" "${_tauri}/tauri.conf.json")
file(GLOB_RECURSE _tauri_sources CONFIGURE_DEPENDS "${_tauri}/src/*" "${_tauri}/capabilities/*.json")
add_custom_command(
  OUTPUT "${_desktop_exe}"
  COMMAND "${CMAKE_COMMAND}" -E make_directory "${_client}/src-tauri/icons" "${_desktop_dir}/publish"
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different ${_tauri_config} "${_client}/src-tauri"
  COMMAND "${CMAKE_COMMAND}" -E copy_directory "${_tauri}/src" "${_client}/src-tauri/src"
  COMMAND "${CMAKE_COMMAND}" -E copy_directory "${_tauri}/capabilities" "${_client}/src-tauri/capabilities"
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${ELIXIR_ICON_ICO}" "${_client}/src-tauri/icons/icon.ico"
  COMMAND "${CMAKE_COMMAND}" -E chdir "${_client}/src-tauri" "${ELIXIR_CARGO}"
    build --release --locked --target-dir "${ELIXIR_TAURI_TARGET_DIR}"
  COMMAND "${CMAKE_COMMAND}" -E copy "${ELIXIR_TAURI_TARGET_DIR}/release/elixir-desktop.exe" "${_desktop_exe}"
  DEPENDS "${_client}/dist/index.html" ${_tauri_sources} ${_tauri_config} "${ELIXIR_ICON_ICO}"
  VERBATIM)
add_custom_target(elixir_desktop DEPENDS "${_desktop_exe}")
add_dependencies(elixir_desktop elixir_branding)
