// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#ifndef ELIXIR_MAC_ROOT_CERTIFICATES_H_
#define ELIXIR_MAC_ROOT_CERTIFICATES_H_

#include <cstddef>
#include <filesystem>

namespace elixir::mac {

std::size_t WriteRootCertificateBundle(const std::filesystem::path& file);

}

#endif
