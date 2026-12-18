#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace elixir::arm64::elf {

struct Segment {
  std::uint64_t address = 0;
  std::uint64_t size = 0;
  bool readable = false;
  bool writable = false;
  bool executable = false;
};

struct TlsLayout {
  std::uint64_t address = 0;
  std::size_t file_size = 0;
  std::size_t size = 0;
  std::size_t alignment = 1;
  std::size_t skew = 0;
};

struct Symbol {
  std::string name;
  std::string version;
  std::string library;
  std::uint64_t size = 0;
  std::uint8_t type = 0;
  bool weak = false;
  bool tls() const noexcept { return type == 6; }
};

struct Resolution {
  std::uint64_t address = 0;
  std::uint64_t tls_module = 0;
  std::uint64_t tls_offset = 0;
  std::int64_t tp_offset = 0;
};

struct LinkOptions {
  std::function<Resolution(const Symbol&)> resolve;
  std::function<std::uint64_t(std::uint64_t)> invoke_resolver;
  std::uint64_t tls_module = 1;
  std::int64_t tp_offset = 0;
  std::uint64_t tlsdesc_resolver = 0;
  std::uint64_t tlsdesc_weak_resolver = 0;
};

class Image final {
 public:
  static std::unique_ptr<Image> Open(const std::filesystem::path& path, std::string* error);
  static std::unique_ptr<Image> Map(std::string_view bytes, std::string* error);
  ~Image();
  Image(const Image&) = delete;
  Image& operator=(const Image&) = delete;

  bool Relocate(const LinkOptions& options, std::string* error);
  std::uint64_t Find(std::string_view name, std::string_view version = {}) const;
  Resolution Lookup(std::string_view name, std::string_view version = {}) const;
  bool CopyTls(void* block, std::size_t capacity) const;
  bool Contains(std::uint64_t address, std::size_t size = 1) const noexcept;
  bool Executable(std::uint64_t address, std::size_t size = 4) const noexcept;
  const std::string& soname() const noexcept;
  const std::vector<std::string>& needed() const noexcept;
  const std::vector<Symbol>& imports() const noexcept;
  const std::vector<Segment>& segments() const noexcept;
  const TlsLayout& tls() const noexcept;
  std::uint64_t load_bias() const noexcept;
  std::uint64_t base() const noexcept;
  std::size_t size() const noexcept;
  const std::vector<std::uint64_t>& constructors() const noexcept;
  const std::vector<std::uint64_t>& destructors() const noexcept;

 private:
  struct Impl;
  Image();
  std::unique_ptr<Impl> impl_;
};

}
