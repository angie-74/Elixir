// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#include "mac/root_certificates.h"

#include <windows.h>
#include <wincrypt.h>

#include <cstdio>
#include <string>
#include <vector>

namespace elixir::mac {
namespace {

bool Disallowed(HCERTSTORE disallowed, PCCERT_CONTEXT certificate) {
  if (disallowed == nullptr) return false;
  PCCERT_CONTEXT found = CertFindCertificateInStore(disallowed, X509_ASN_ENCODING | PKCS_7_ASN_ENCODING, 0,
                                                    CERT_FIND_EXISTING, certificate, nullptr);
  if (found == nullptr) return false;
  CertFreeCertificateContext(found);
  return true;
}

bool StillValid(PCCERT_CONTEXT certificate) {
  FILETIME now;
  GetSystemTimeAsFileTime(&now);
  return CertVerifyTimeValidity(&now, certificate->pCertInfo) == 0;
}

bool AppendPem(PCCERT_CONTEXT certificate, std::string* out) {
  DWORD length = 0;
  if (!CryptBinaryToStringA(certificate->pbCertEncoded, certificate->cbCertEncoded,
                            CRYPT_STRING_BASE64HEADER | CRYPT_STRING_NOCR, nullptr, &length)) {
    return false;
  }
  std::vector<char> text(length);
  if (!CryptBinaryToStringA(certificate->pbCertEncoded, certificate->cbCertEncoded,
                            CRYPT_STRING_BASE64HEADER | CRYPT_STRING_NOCR, text.data(), &length)) {
    return false;
  }
  out->append(text.data(), length);
  if (out->empty() || out->back() != '\n') out->push_back('\n');
  return true;
}

}

std::size_t WriteRootCertificateBundle(const std::filesystem::path& file) {
  std::string bundle;
  std::size_t count = 0;
  HCERTSTORE disallowed = CertOpenSystemStoreW(0, L"Disallowed");
  HCERTSTORE roots = CertOpenSystemStoreW(0, L"ROOT");
  if (roots != nullptr) {
    PCCERT_CONTEXT certificate = nullptr;
    while ((certificate = CertEnumCertificatesInStore(roots, certificate)) != nullptr) {
      if (!StillValid(certificate) || Disallowed(disallowed, certificate)) continue;
      if (AppendPem(certificate, &bundle)) ++count;
    }
    CertCloseStore(roots, 0);
  }
  if (disallowed != nullptr) CertCloseStore(disallowed, 0);
  if (count == 0) return 0;
  std::error_code ignored;
  std::filesystem::create_directories(file.parent_path(), ignored);
  FILE* out = _wfopen(file.c_str(), L"wb");
  if (out == nullptr) return 0;
  const bool written = std::fwrite(bundle.data(), 1, bundle.size(), out) == bundle.size();
  std::fclose(out);
  return written ? count : 0;
}

}
