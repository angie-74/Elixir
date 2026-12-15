// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#include "elixir_runtime/host_main.h"

#if defined(ELIXIR_HAS_WEBVIEW)
#include <string_view>
#include "webview/webview_host_windows.h"
#endif

int wmain(int argc, wchar_t** argv) {
#if defined(ELIXIR_HAS_WEBVIEW)
  if (argc >= 2 && std::wstring_view(argv[1]) == elixir::kWebViewModeFlag) return elixir::WebViewHostMain(argc, argv);
#endif
  return ElixirRuntimeHostMain(argc, argv);
}
