#include "arm64/elf/image.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <unordered_map>
#include <utility>

namespace elixir::arm64::elf {
namespace {
using U64 = std::uint64_t;
using U32 = std::uint32_t;
using U16 = std::uint16_t;
using U8 = std::uint8_t;
using I64 = std::int64_t;

constexpr U64 kMaxSpan = U64{2} << 30;
constexpr U64 kMaxAlignment = U64{16} << 20;
constexpr U64 kMaxSymbols = U64{1} << 20;
constexpr U64 kMaxRelocations = U64{1} << 24;
constexpr U64 kMaxAddress = U64{1} << 48;
constexpr U16 kAbsolute = 0xfff1;
constexpr U32 kRelative = 1027;
constexpr U32 kIRelative = 1032;
constexpr U32 kTlsModule = 1028;
constexpr U32 kTlsOffset = 1029;
constexpr U32 kTpOffset = 1030;
constexpr U32 kTlsDesc = 1031;

struct Header {
  U8 ident[16];
  U16 type, machine;
  U32 version;
  U64 entry, phoff, shoff;
  U32 flags;
  U16 ehsize, phentsize, phnum, shentsize, shnum, shstrndx;
};

struct Program {
  U32 type, flags;
  U64 offset, vaddr, paddr, filesz, memsz, align;
};

struct Entry {
  U64 tag, value;
};

struct Dynsym {
  U32 name;
  U8 info, other;
  U16 section;
  U64 value, size;
};

struct Rela {
  U64 offset, info, addend;
};

struct Need {
  U16 version, count;
  U32 file, aux, next;
};

struct NeedAux {
  U32 hash;
  U16 flags, index;
  U32 name, next;
};

struct Definition {
  U16 version, flags, index, count;
  U32 hash, aux, next;
};

static_assert(sizeof(Header) == 64 && sizeof(Program) == 56 && sizeof(Entry) == 16);
static_assert(sizeof(Dynsym) == 24 && sizeof(Rela) == 24 && sizeof(U64) == sizeof(void*));
static_assert(sizeof(Need) == 16 && sizeof(NeedAux) == 16 && sizeof(Definition) == 20);

[[noreturn]] void Fail(const std::string& reason) {
  throw std::runtime_error("ARM64 ELF: " + reason);
}

void Require(bool condition, const char* message) {
  if (!condition) Fail(message);
}

U64 Plus(U64 a, U64 b) {
  Require(b <= UINT64_MAX - a, "address overflow");
  return a + b;
}

U64 AlignUp(U64 value, U64 alignment) {
  return Plus(value, alignment - 1) & ~(alignment - 1);
}

bool Range(U64 offset, U64 size, U64 extent) {
  return offset <= extent && size <= extent - offset;
}

template <class T>
T Decode(const void* data) {
  T out;
  std::memcpy(&out, data, sizeof(out));
  return out;
}

struct FileView {
  HANDLE file = INVALID_HANDLE_VALUE;
  HANDLE mapping = nullptr;
  const char* view = nullptr;

  ~FileView() {
    if (view) UnmapViewOfFile(view);
    if (mapping) CloseHandle(mapping);
    if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
  }

  std::string_view Open(const std::filesystem::path& path) {
    file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) Fail("cannot open library, Windows error " + std::to_string(GetLastError()));
    LARGE_INTEGER size{};
    Require(GetFileSizeEx(file, &size) && size.QuadPart >= 64 && static_cast<U64>(size.QuadPart) <= kMaxSpan,
            "invalid file size");
    mapping = CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
    Require(mapping != nullptr, "cannot open read-only file mapping");
    view = static_cast<const char*>(MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0));
    Require(view != nullptr, "cannot read library");
    return {view, static_cast<std::size_t>(size.QuadPart)};
  }
};

class PackedReader {
 public:
  explicit PackedReader(const std::vector<U8>& bytes) : cursor_(bytes.data()), end_(bytes.data() + bytes.size()) {
    Require(bytes.size() >= 4 && std::memcmp(cursor_, "APS2", 4) == 0, "invalid Android packed relocation signature");
    cursor_ += 4;
  }

  U64 Next() {
    U64 result = 0;
    for (unsigned shift = 0; shift < 64; shift += 7) {
      Require(cursor_ != end_, "truncated Android packed relocation");
      const U8 byte = *cursor_++;
      Require(shift < 63 || byte == 0 || byte == 0x7f, "invalid signed LEB128 relocation value");
      result |= static_cast<U64>(byte & 0x7f) << shift;
      if (!(byte & 0x80)) {
        if ((byte & 0x40) && shift < 57) result |= UINT64_MAX << (shift + 7);
        return result;
      }
    }
    Fail("signed LEB128 overflow");
  }

  template <class Apply>
  void Walk(Apply apply) {
    U64 count = Next();
    Require(count <= kMaxRelocations, "excessive packed relocation count");
    Rela relocation{Next(), 0, 0};
    while (count) {
      const auto group = Next();
      const auto flags = Next();
      Require(group != 0 && group <= count && flags <= 15 && (flags & 12) != 4, "invalid APS2 relocation group");
      const bool same_info = flags & 1;
      const bool same_offset_delta = flags & 2;
      const bool same_addend_delta = flags & 4;
      const bool has_addend = flags & 8;
      const auto delta = same_offset_delta ? Next() : 0;
      if (same_info) relocation.info = Next();
      if (!has_addend) relocation.addend = 0;
      if (same_addend_delta) relocation.addend += Next();
      for (U64 i = 0; i < group; ++i) {
        relocation.offset += same_offset_delta ? delta : Next();
        if (!same_info) relocation.info = Next();
        if (has_addend && !same_addend_delta) relocation.addend += Next();
        apply(relocation);
      }
      count -= group;
    }
    Require(cursor_ == end_, "unexpected APS2 trailing data");
  }

 private:
  const U8* cursor_;
  const U8* end_;
};

struct Version {
  std::string name;
  std::string library;
};

struct Record {
  Dynsym raw{};
  std::string name;
  U16 version = 0;
  std::size_t import = SIZE_MAX;
  U64 indirect = 0;
  bool tls() const { return (raw.info & 15) == 6; }
  bool ifunc() const { return (raw.info & 15) == 10; }
};

}

struct Image::Impl {
  void* allocation = nullptr;
  U64 start = 0;
  U64 span = 0;
  U64 bias = 0;
  U64 page = 0;
  TlsLayout tls;
  std::string soname;
  std::vector<Segment> segments;
  std::vector<std::string> needed;
  std::vector<Symbol> imports;
  std::unordered_map<U64, U64> dynamic;
  std::unordered_map<U16, Version> versions;
  std::unordered_multimap<std::string_view, std::size_t> exports;
  std::vector<Record> symbols;
  std::vector<U64> initializers, finalizers;
  std::vector<U64> relr;
  std::vector<Rela> rela, plt;
  std::vector<U8> packed;
  std::vector<Program> relro;
  U64 module = 0;
  I64 tp = 0;
  bool attempted = false;
  bool linked = false;

  ~Impl() {
    if (allocation) VirtualFree(allocation, 0, MEM_RELEASE);
  }

  const Segment* SegmentAt(U64 address, U64 bytes) const noexcept {
    for (const auto& segment : segments) {
      if (address >= segment.address && Range(address - segment.address, bytes, segment.size)) return &segment;
    }
    return nullptr;
  }

  U64 Tag(U64 tag, U64 fallback = 0) const {
    const auto it = dynamic.find(tag);
    return it == dynamic.end() ? fallback : it->second;
  }

  const U8* Read(U64 offset, U64 size) const {
    const auto address = Plus(bias, offset);
    Require(SegmentAt(address, size) != nullptr, "data lies outside a loadable segment");
    return reinterpret_cast<const U8*>(address);
  }

  template <class T>
  T Read(U64 offset) const {
    return Decode<T>(Read(offset, sizeof(T)));
  }

  template <class T>
  void Table(std::vector<T>& out, U64 at, U64 bytes) const {
    if (!bytes) return;
    Require(at && bytes % sizeof(T) == 0 && bytes / sizeof(T) <= kMaxRelocations, "invalid relocation table");
    const auto* src = Read(at, bytes);
    out.resize(bytes / sizeof(T));
    std::memcpy(out.data(), src, bytes);
  }

  std::string String(U64 index) const {
    const auto total = Tag(10);
    Require(index < total, "bad string index");
    const auto* text = reinterpret_cast<const char*>(Read(Plus(Tag(5), index), total - index));
    const auto* end = static_cast<const char*>(std::memchr(text, 0, total - index));
    Require(end != nullptr, "unterminated dynamic string");
    return {text, end};
  }

  void Parse(std::string_view bytes);
  void ReadSymbols();
  void ReadVersions();
  U64 SymbolCount() const;
  void Link(const LinkOptions& options);
  void BuildInitializers();
  void Seal();
  Resolution Local(const Record& record) const;
};


void Image::Impl::Parse(std::string_view bytes) {
  Require(bytes.size() >= sizeof(Header) && bytes.size() <= kMaxSpan, "invalid ELF length");
  auto header = Decode<Header>(bytes.data());
  Require(std::memcmp(header.ident, "\x7f" "ELF\x02\x01\x01", 7) == 0 && header.version == 1 &&
              header.type == 3 && header.machine == 183 && header.ehsize == sizeof(Header),
          "expected a little-endian AArch64 ELF64 shared object");
  Require(header.phentsize == sizeof(Program) && header.phnum > 0 && header.phnum <= 1024 &&
              Range(header.phoff, sizeof(Program) * header.phnum, bytes.size()), "invalid program headers");

  SYSTEM_INFO sys{};
  GetSystemInfo(&sys);
  page = sys.dwPageSize;
  U64 alignment = page;
  std::vector<Program> loads;
  Program dyn{}, tls_header{};
  for (std::size_t i = 0; i < header.phnum; ++i) {
    const auto ph = Decode<Program>(bytes.data() + header.phoff + i * sizeof(Program));
    Require(Range(ph.vaddr, ph.memsz, kMaxAddress) && Range(ph.offset, ph.filesz, bytes.size()),
            "program header outside ELF bounds");
    if (ph.type == 3) Fail("ELF executable is not a shared library");
    if (ph.type == 0x6474e552) {
      if (ph.memsz) relro.push_back(ph);
      continue;
    }
    if (ph.type == 2) {
      Require(!dyn.type && ph.filesz <= ph.memsz && ph.filesz % sizeof(Entry) == 0 &&
                  ph.filesz / sizeof(Entry) <= 65536, "invalid dynamic table");
      dyn = ph;
      continue;
    }
    if (ph.type != 1 && ph.type != 7) continue;
    Require(ph.filesz <= ph.memsz && ph.align <= kMaxAlignment && (ph.align & (ph.align - 1)) == 0,
            "invalid segment size or alignment");
    if (ph.type == 7) {
      Require(!tls_header.type, "duplicate TLS segment");
      tls_header = ph;
      continue;
    }
    if (ph.memsz == 0) continue;
    const U64 align = std::max(ph.align, page);
    Require((ph.vaddr & (align - 1)) == (ph.offset & (align - 1)), "misaligned load segment");
    Require((ph.flags & 3) != 3, "writable executable segments unsupported");
    alignment = std::max(alignment, align);
    loads.push_back(ph);
  }
  Require(!loads.empty() && dyn.type, "missing load segments or dynamic table");
  std::sort(loads.begin(), loads.end(), [](const auto& a, const auto& b) { return a.vaddr < b.vaddr; });
  const auto low = loads.front().vaddr & ~(page - 1);
  const auto high = AlignUp(loads.back().vaddr + loads.back().memsz, page);
  span = high - low;
  Require(span && span <= kMaxSpan, "image address range too large");
  allocation = VirtualAlloc(nullptr, span + alignment, MEM_RESERVE, PAGE_NOACCESS);
  Require(allocation != nullptr, "cannot reserve the image address range");
  const auto region = reinterpret_cast<U64>(allocation);
  start = region + ((low - region) & (alignment - 1));
  Require(start >= low, "unsupported image base");
  bias = start - low;
  U64 previous = low;
  for (const auto& ph : loads) {
    Require((ph.vaddr & ~(page - 1)) >= previous, "overlapping load segments");
    previous = ph.vaddr + ph.memsz;
    const auto address = bias + ph.vaddr;
    auto* data = reinterpret_cast<void*>(address);
    Require(VirtualAlloc(data, ph.memsz, MEM_COMMIT, PAGE_READWRITE) != nullptr, "cannot commit image memory");
    std::memcpy(data, bytes.data() + ph.offset, ph.filesz);
    segments.push_back({address, ph.memsz, (ph.flags & 4) != 0, (ph.flags & 2) != 0, (ph.flags & 1) != 0});
    if (!(ph.flags & 2)) {
      DWORD old;
      Require(VirtualProtect(data, ph.memsz, PAGE_READONLY, &old) != 0, "cannot protect read-only segment");
    }
  }

  if (tls_header.memsz) {
    Require(tls_header.memsz <= kMaxSpan, "invalid TLS size");
    const auto align = std::max<U64>(1, tls_header.align);
    if (tls_header.filesz) Read(tls_header.vaddr, tls_header.filesz);
    tls = {bias + tls_header.vaddr, tls_header.filesz, tls_header.memsz, align, tls_header.vaddr & (align - 1)};
  }

  std::vector<U64> dependencies;
  const auto* data = Read(dyn.vaddr, dyn.filesz);
  bool end = false;
  for (U64 off = 0; off < dyn.filesz; off += sizeof(Entry)) {
    const auto entry = Decode<Entry>(data + off);
    if (!entry.tag) {
      end = true;
      break;
    }
    if (entry.tag == 1) dependencies.push_back(entry.value);
    else dynamic.emplace(entry.tag, entry.value);
  }
  Require(end && Tag(5) && Tag(6) && Tag(10) && Tag(11) == sizeof(Dynsym), "invalid dynamic tables");
  Require(!(Tag(0x6ffffffb) & 0x08000000), "PIE program is not a shared library");
  Require(!dynamic.count(22) && !(Tag(30) & 4), "text relocations are unsupported");
  Require(!Tag(18) && !Tag(0x60000010), "AArch64 requires RELA-format relocations");
  Read(Tag(5), Tag(10));
  if (Tag(14)) soname = String(Tag(14));
  for (auto index : dependencies) needed.push_back(String(index));
  ReadVersions();
  ReadSymbols();

  Require(Tag(9, sizeof(Rela)) == sizeof(Rela) && (!Tag(2) || Tag(20) == 7), "bad RELA or PLT format");
  Require(Tag(37, 8) == 8 && Tag(0x6fffe003, 8) == 8, "bad RELR entry size");
  Require(!Tag(35) || !Tag(0x6fffe001), "duplicate RELR tables");
  Table(relr, Tag(36, Tag(0x6fffe000)), Tag(35, Tag(0x6fffe001)));
  Table(rela, Tag(7), Tag(8));
  Table(packed, Tag(0x60000011), Tag(0x60000012));
  Table(plt, Tag(23), Tag(2));
}

U64 Image::Impl::SymbolCount() const {
  const U64 sysv = Tag(4);
  if (sysv) return Read<U32>(Plus(sysv, 4));
  const U64 gnu = Tag(0x6ffffef5);
  Require(gnu, "missing dynamic hash table");
  const auto header = Read<std::array<U32, 4>>(gnu);
  const U64 buckets = header[0], first = header[1], words = header[2];
  Require(buckets && buckets <= kMaxSymbols && first <= kMaxSymbols && words && !(words & (words - 1)),
          "invalid GNU hash table");
  const auto at = Plus(gnu, 16 + words * 8);
  const auto* table = Read(at, buckets * 4);
  U64 last = 0;
  for (U64 i = 0; i < buckets; ++i) {
    const auto bucket = Decode<U32>(table + i * 4);
    Require(!bucket || (bucket >= first && bucket < kMaxSymbols), "invalid GNU hash bucket");
    last = std::max<U64>(last, bucket);
  }
  if (!last) return first;
  for (U64 i = last; i < kMaxSymbols; ++i) {
    if (Read<U32>(Plus(at, 4 * (buckets + i - first))) & 1u) return i + 1;
  }
  Fail("unterminated GNU hash chain");
}

void Image::Impl::ReadVersions() {
  U64 pos = Tag(0x6ffffffe);
  U64 count = Tag(0x6fffffff);
  Require(count <= 0x7fff && (!count || pos), "invalid version requirements");
  for (U64 i = 0; i < count; ++i) {
    const auto need = Read<Need>(pos);
    Require(need.version == 1 && need.count && need.aux, "invalid ELF version requirement");
    const auto library = String(need.file);
    U64 aux = Plus(pos, need.aux);
    for (U16 j = 0; j < need.count; ++j) {
      const auto entry = Read<NeedAux>(aux);
      const U16 index = entry.index & 0x7fff;
      Require(index > 1 && versions.emplace(index, Version{String(entry.name), library}).second,
              "invalid or duplicate version index");
      if (j + 1 < need.count) {
        Require(entry.next, "truncated required version list");
        aux = Plus(aux, entry.next);
      }
    }
    if (i + 1 < count) {
      Require(need.next, "truncated version requirement list");
      pos = Plus(pos, need.next);
    }
  }

  pos = Tag(0x6ffffffc);
  count = Tag(0x6ffffffd);
  Require(count <= 0x7fff && (!count || pos), "invalid version definitions");
  for (U64 i = 0; i < count; ++i) {
    const auto definition = Read<Definition>(pos);
    Require(definition.version == 1 && definition.aux && definition.count, "bad version definition");
    const U16 index = definition.index & 0x7fff;
    if (index > 1) {
      const auto name = Read<U32>(Plus(pos, definition.aux));
      Require(versions.emplace(index, Version{String(name), {}}).second, "duplicate defined version");
    }
    if (i + 1 < count) {
      Require(definition.next, "truncated version definition list");
      pos = Plus(pos, definition.next);
    }
  }
}

void Image::Impl::ReadSymbols() {
  const auto count = SymbolCount();
  Require(count && count <= kMaxSymbols, "invalid symbol count");
  const auto* rows = Read(Tag(6), count * sizeof(Dynsym));
  const auto* ver = Tag(0x6ffffff0) ? Read(Tag(0x6ffffff0), count * sizeof(U16)) : nullptr;
  symbols.resize(count);
  exports.reserve(count);
  for (std::size_t i = 1; i < count; ++i) {
    auto& record = symbols[i];
    record.raw = Decode<Dynsym>(rows + sizeof(Dynsym) * i);
    record.version = ver ? Decode<U16>(ver + i * sizeof(U16)) : 1;
    const auto index = record.version & 0x7fff;
    if (index > 1) Require(versions.count(index) != 0, "unknown symbol version");
    const auto& row = record.raw;
    record.name = String(row.name);
    const auto binding = row.info >> 4;
    if (!row.section) {
      if (!row.name && !binding) continue;
      record.import = imports.size();
      Symbol symbol;
      symbol.name = record.name;
      symbol.type = row.info & 15;
      symbol.size = row.size;
      symbol.weak = binding == 2;
      if (index > 1) {
        symbol.version = versions.at(index).name;
        symbol.library = versions.at(index).library;
      }
      imports.push_back(std::move(symbol));
    } else {
      if (record.tls()) Require(Range(row.value, row.size, tls.size), "symbol beyond TLS image");
      else if (row.section != kAbsolute) {
        Require(SegmentAt(Plus(bias, row.value), row.size) != nullptr, "defined symbol outside the image");
      }
      const auto visibility = row.other & 3;
      if (binding && row.name && index && (visibility == 0 || visibility == 3)) exports.emplace(record.name, i);
    }
  }
}


Resolution Image::Impl::Local(const Record& record) const {
  const auto value = record.raw.value;
  if (record.tls()) return {0, module, value, static_cast<I64>(static_cast<U64>(tp) + value)};
  if (record.ifunc()) return {record.indirect};
  return {record.raw.section == kAbsolute ? value : bias + value};
}

void Image::Impl::Link(const LinkOptions& options) {
  Require(!attempted, "image has already been linked or failed to link");
  attempted = true;
  module = options.tls_module;
  tp = options.tp_offset;
  if (tls.size) {
    Require(module != 0, "missing TLS module index");
    Require((static_cast<U64>(tp) & (tls.alignment - 1)) == tls.skew, "misaligned TLS block");
  }
  std::vector<Resolution> found(imports.size());
  std::vector<bool> resolved(imports.size());
  const auto external = [&](std::size_t i) {
    if (!resolved[i]) {
      const auto& symbol = imports[i];
      if (options.resolve) found[i] = options.resolve(symbol);
      if (!symbol.weak && !(symbol.tls() ? found[i].tls_module : found[i].address)) {
        Fail("unresolved import " + symbol.name + (symbol.version.empty() ? "" : "@" + symbol.version) +
             (symbol.library.empty() ? "" : " from " + symbol.library));
      }
      resolved[i] = true;
    }
    return found[i];
  };

  U64 remaining = kMaxRelocations;
  const auto target = [&](U64 offset, U64 length) {
    Require(remaining != 0, "too many relocations");
    --remaining;
    const U64 address = Plus(bias, offset);
    const auto* owner = SegmentAt(address, length);
    Require(owner && owner->writable, "relocation target outside writable segment");
    return reinterpret_cast<U8*>(address);
  };
  const auto relative = [&](U64 offset) {
    U8* location = target(offset, 8);
    const auto value = bias + Decode<U64>(location);
    std::memcpy(location, &value, 8);
  };
  U64 next = 0;
  bool have_cursor = false;
  for (const U64 word : relr) {
    if (!(word & 1)) {
      relative(word);
      next = Plus(word, 8);
      have_cursor = true;
    } else {
      Require(have_cursor, "RELR bitmap has no base");
      for (unsigned bit = 1; bit < 64; ++bit) {
        if (word & (U64{1} << bit)) relative(Plus(next, (bit - 1) * 8));
      }
      next = Plus(next, 63 * 8);
    }
  }

  std::vector<Rela> indirect;
  const auto apply = [&](const Rela& rel) {
    const auto type = static_cast<U32>(rel.info);
    const U64 index = rel.info >> 32;
    if (type == 0) return;
    Require(index < symbols.size(), "relocation has invalid symbol index");
    if (type == kRelative) {
      Require(index == 0, "relative relocation has a symbol");
      const U64 value = bias + rel.addend;
      std::memcpy(target(rel.offset, 8), &value, 8);
      return;
    }
    const auto& symbol = symbols[index];
    U8* location = target(rel.offset, type == kTlsDesc ? 16 : 8);
    if (type == kIRelative || (symbol.ifunc() && symbol.raw.section)) {
      Require((type == kIRelative && !index) || type == 257 || type == 1025 || type == 1026,
              "invalid indirect relocation");
      indirect.push_back(rel);
      return;
    }
    const bool is_tls = type >= kTlsModule && type <= kTlsDesc;
    Resolution value{};
    if (index) {
      Require(symbol.tls() == is_tls, "TLS symbol mismatch");
      if (symbol.raw.section) value = Local(symbol);
      else {
        Require(symbol.import < imports.size(), "invalid undefined symbol");
        value = external(symbol.import);
      }
    } else if (is_tls) {
      Require(tls.size != 0, "symbol-less TLS relocation without PT_TLS");
      value = {0, module, 0, tp};
    }
    U64 word = 0;
    switch (type) {
      case 257:
      case 1025:
      case 1026:
        word = value.address + rel.addend;
        break;
      case kTlsModule:
        word = value.tls_module;
        break;
      case kTlsOffset:
        word = value.tls_offset + rel.addend;
        break;
      case kTpOffset:
        word = static_cast<U64>(value.tp_offset) + rel.addend;
        break;
      case kTlsDesc: {
        word = value.tls_module ? options.tlsdesc_resolver : options.tlsdesc_weak_resolver;
        Require(word != 0, "TLSDESC guest resolver unavailable");
        const U64 argument = static_cast<U64>(value.tp_offset) + rel.addend;
        std::memcpy(location + 8, &argument, 8);
        break;
      }
      default:
        Fail("unsupported AArch64 relocation " + std::to_string(type));
    }
    std::memcpy(location, &word, 8);
  };
  if (!packed.empty()) PackedReader(packed).Walk(apply);
  for (const auto& entry : rela) apply(entry);
  for (const auto& entry : plt) apply(entry);

  const auto invoke = [&](U64 address) {
    const auto* code = SegmentAt(address, 4);
    Require(code && code->executable && !(address & 3), "invalid IFUNC resolver");
    Require(options.invoke_resolver != nullptr, "guest IFUNC execution is unavailable");
    const auto result = options.invoke_resolver(address);
    Require(result != 0, "guest IFUNC resolution failed");
    return result;
  };
  for (auto& record : symbols) {
    if (record.raw.section && record.ifunc()) record.indirect = invoke(Plus(bias, record.raw.value));
  }
  for (const auto& rel : indirect) {
    const auto word = static_cast<U32>(rel.info) == kIRelative
        ? invoke(bias + rel.addend) : symbols[rel.info >> 32].indirect + rel.addend;
    std::memcpy(reinterpret_cast<void*>(bias + rel.offset), &word, sizeof(word));
  }

  BuildInitializers();
  Seal();
  dynamic.clear();
  std::vector<Rela>().swap(rela);
  std::vector<Rela>().swap(plt);
  std::vector<U8>().swap(packed);
  std::vector<U64>().swap(relr);
  linked = true;
}

void Image::Impl::BuildInitializers() {
  const auto append = [&](auto& out, U64 address) {
    if (address == 0 || address == UINT64_MAX) return;
    const auto* code = SegmentAt(address, 4);
    Require(code && code->executable && !(address & 3), "invalid initializer or finalizer address");
    out.push_back(address);
  };
  const auto array = [&](auto& out, U64 offset, U64 size) {
    if (size == 0) return;
    Require(offset && size % 8 == 0 && size / 8 <= kMaxSymbols, "invalid constructor array");
    const auto* pointers = Read(offset, size);
    for (U64 i = 0; i < size; i += 8) append(out, Decode<U64>(pointers + i));
  };
  if (Tag(12)) append(initializers, Plus(bias, Tag(12)));
  array(initializers, Tag(25), Tag(27));
  array(finalizers, Tag(26), Tag(28));
  std::reverse(finalizers.begin(), finalizers.end());
  if (Tag(13)) append(finalizers, Plus(bias, Tag(13)));
}

void Image::Impl::Seal() {
  for (const auto& range : relro) {
    const U64 begin = (bias + range.vaddr) & ~(page - 1);
    const U64 end = AlignUp(bias + range.vaddr + range.memsz, page);
    Require(begin >= start && end <= start + span && end >= begin, "RELRO outside image");
    DWORD old;
    Require(VirtualProtect(reinterpret_cast<void*>(begin), end - begin, PAGE_READONLY, &old) != 0,
            "cannot enforce RELRO");
    std::vector<Segment> split;
    const auto piece = [&](Segment segment, U64 left, U64 right, bool writable) {
      if (left >= right) return;
      segment.address = left;
      segment.size = right - left;
      segment.writable = writable;
      split.push_back(segment);
    };
    for (auto segment : segments) {
      const auto a = segment.address;
      const auto b = a + segment.size;
      const auto left = std::max(a, begin);
      const auto right = std::min(b, end);
      if (!segment.writable || right <= left) {
        split.push_back(segment);
        continue;
      }
      piece(segment, a, left, true);
      piece(segment, left, right, false);
      piece(segment, right, b, true);
    }
    segments.swap(split);
  }
}

Image::Image() : impl_(std::make_unique<Impl>()) {}
Image::~Image() = default;

std::unique_ptr<Image> Image::Open(const std::filesystem::path& path, std::string* error) try {
  FileView view;
  return Map(view.Open(path), error);
} catch (const std::exception& e) {
  if (error) *error = e.what();
  return {};
}

std::unique_ptr<Image> Image::Map(std::string_view bytes, std::string* error) try {
  if (error) error->clear();
  std::unique_ptr<Image> image(new Image);
  image->impl_->Parse(bytes);
  return image;
} catch (const std::exception& e) {
  if (error) *error = e.what();
  return {};
}

bool Image::Relocate(const LinkOptions& options, std::string* error) try {
  if (error) error->clear();
  impl_->Link(options);
  return true;
} catch (const std::exception& e) {
  if (error) *error = e.what();
  return false;
}

Resolution Image::Lookup(std::string_view name, std::string_view version) const {
  const auto range = impl_->exports.equal_range(name);
  const Record* weak = nullptr;
  for (auto it = range.first; it != range.second; ++it) {
    const auto& record = impl_->symbols[it->second];
    const U16 index = record.version & 0x7fff;
    if (version.empty()) {
      if (record.version & 0x8000) continue;
    } else if (index <= 1 || impl_->versions.at(index).name != version) {
      continue;
    }
    if ((record.raw.info >> 4) != 2) return impl_->Local(record);
    weak = &record;
  }
  return weak ? impl_->Local(*weak) : Resolution{};
}

U64 Image::Find(std::string_view name, std::string_view version) const {
  return Lookup(name, version).address;
}

bool Image::CopyTls(void* block, std::size_t capacity) const {
  const auto& tls = impl_->tls;
  if (!impl_->linked || capacity < tls.size) return false;
  if (tls.size == 0) return true;
  if (!block) return false;
  if (tls.file_size) std::memcpy(block, reinterpret_cast<const void*>(tls.address), tls.file_size);
  std::memset(static_cast<U8*>(block) + tls.file_size, 0, tls.size - tls.file_size);
  return true;
}

bool Image::Contains(U64 address, std::size_t size) const noexcept {
  return impl_->SegmentAt(address, size) != nullptr;
}
bool Image::Executable(U64 address, std::size_t size) const noexcept {
  const auto* segment = impl_->SegmentAt(address, size);
  return segment && segment->executable;
}
const std::string& Image::soname() const noexcept { return impl_->soname; }
const std::vector<std::string>& Image::needed() const noexcept { return impl_->needed; }
const std::vector<Symbol>& Image::imports() const noexcept { return impl_->imports; }
const std::vector<Segment>& Image::segments() const noexcept { return impl_->segments; }
const TlsLayout& Image::tls() const noexcept { return impl_->tls; }
U64 Image::load_bias() const noexcept { return impl_->bias; }
U64 Image::base() const noexcept { return impl_->start; }
std::size_t Image::size() const noexcept { return impl_->span; }
const std::vector<U64>& Image::constructors() const noexcept { return impl_->initializers; }
const std::vector<U64>& Image::destructors() const noexcept { return impl_->finalizers; }

}
