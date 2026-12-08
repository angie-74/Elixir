// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#include "update/mac_deployment.h"

#define JSON_NOEXCEPTION 1
#include <nlohmann/json.hpp>
#include <zlib.h>

#include <algorithm>
#include <set>

#include "update/zip_archive.h"

namespace elixir::update {
namespace {

constexpr std::string_view kUploadPrefix = "version-";
constexpr std::size_t kUploadDigits = 16;
constexpr std::string_view kAppSuffix = ".app";

bool Fail(std::string* why, std::string text) {
  if (why != nullptr) *why = std::move(text);
  return false;
}

bool PlainVersion(std::string_view text) {
  if (text.empty() || text.size() > 40 || text.front() == '.' || text.back() == '.') return false;
  return std::all_of(text.begin(), text.end(), [](char c) { return (c >= '0' && c <= '9') || c == '.'; }) &&
         text.find("..") == std::string_view::npos;
}

bool PlainName(std::string_view text) {
  if (text.empty() || text.size() > 128 || text == "." || text == "..") return false;
  return std::all_of(text.begin(), text.end(), [](unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '_' ||
           c == '-' || c == ' ';
  });
}

std::string Unescaped(std::string_view text) {
  std::string out;
  out.reserve(text.size());
  for (std::size_t i = 0; i < text.size(); ++i) {
    if (text[i] != '&') {
      out.push_back(text[i]);
      continue;
    }
    const std::string_view rest = text.substr(i);
    const auto take = [&](std::string_view entity, char c) {
      if (rest.substr(0, entity.size()) != entity) return false;
      out.push_back(c);
      i += entity.size() - 1;
      return true;
    };
    if (!take("&amp;", '&') && !take("&lt;", '<') && !take("&gt;", '>') && !take("&quot;", '"') &&
        !take("&apos;", '\'')) {
      out.push_back('&');
    }
  }
  return out;
}

std::string_view Trimmed(std::string_view text) {
  while (!text.empty() && (text.front() == ' ' || text.front() == '\t' || text.front() == '\r' || text.front() == '\n')) {
    text.remove_prefix(1);
  }
  while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r' || text.back() == '\n')) {
    text.remove_suffix(1);
  }
  return text;
}

}

const char* MacArchitectureName(MacArchitecture architecture) {
  return architecture == MacArchitecture::kIntel ? "Intel (x86-64)" : "Apple Silicon (ARM64)";
}

MachCpu MacArchitectureCpu(MacArchitecture architecture) {
  return architecture == MacArchitecture::kIntel ? MachCpu::kX86_64 : MachCpu::kArm64;
}

const std::vector<std::string>& MacVersionHosts() {
  static const std::vector<std::string> hosts = {"clientsettingscdn.roblox.com"};
  return hosts;
}

const std::vector<std::string>& MacArchiveHosts() {
  static const std::vector<std::string> hosts = {"setup.rbxcdn.com"};
  return hosts;
}

std::string MacClientVersionUrl(MacProduct product) {
  return std::string("https://clientsettingscdn.roblox.com/v2/client-version/") +
         (product == MacProduct::kPlayer ? "MacPlayer" : "MacStudio");
}

bool IsMacUploadName(std::string_view name) {
  if (name.size() != kUploadPrefix.size() + kUploadDigits || name.substr(0, kUploadPrefix.size()) != kUploadPrefix) {
    return false;
  }
  const std::string_view digits = name.substr(kUploadPrefix.size());
  return std::all_of(digits.begin(), digits.end(),
                     [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

bool ParseMacClientVersion(std::string_view json, MacClientVersion* version, std::string* why) {
  if (version == nullptr) return Fail(why, "nowhere to put the result");
  *version = MacClientVersion{};
  if (json.size() > 16 * 1024) return Fail(why, "Roblox's answer is longer than a version answer can be");
  const nlohmann::json document = nlohmann::json::parse(json.begin(), json.end(), nullptr, false, true);
  if (document.is_discarded() || !document.is_object()) return Fail(why, "Roblox's answer is not a version answer");
  const auto read = [&document](const char* key) {
    const auto found = document.find(key);
    return found != document.end() && found->is_string() ? found->get<std::string>() : std::string();
  };
  const std::string number = read("version");
  const std::string upload = read("clientVersionUpload");
  if (!PlainVersion(number)) return Fail(why, "Roblox's answer has no version number");
  if (!IsMacUploadName(upload)) return Fail(why, "Roblox's answer has no usable name for the download");
  version->version = number;
  version->upload = upload;
  return true;
}

std::string MacArchiveName(const MacClientVersion& version, MacProduct product) {
  if (!IsMacUploadName(version.upload)) return {};
  return version.upload + (product == MacProduct::kPlayer ? "-RobloxPlayer.zip" : "-RobloxStudioApp.zip");
}

std::string MacArchiveUrl(const MacClientVersion& version, MacProduct product, MacArchitecture architecture) {
  const std::string name = MacArchiveName(version, product);
  if (name.empty()) return {};
  return std::string("https://setup.rbxcdn.com/mac/") +
         (architecture == MacArchitecture::kAppleSilicon ? "arm64/" : "") + name;
}

bool ReadPropertyListString(std::string_view property_list, std::string_view key, std::string* value) {
  if (value == nullptr || key.empty()) return false;
  const std::string wanted = "<key>" + std::string(key) + "</key>";
  const std::size_t at = property_list.find(wanted);
  if (at == std::string_view::npos || property_list.find(wanted, at + wanted.size()) != std::string_view::npos) {
    return false;
  }
  std::string_view rest = Trimmed(property_list.substr(at + wanted.size()));
  constexpr std::string_view open = "<string>";
  constexpr std::string_view close = "</string>";
  if (rest.substr(0, open.size()) != open) return false;
  rest.remove_prefix(open.size());
  const std::size_t end = rest.find(close);
  if (end == std::string_view::npos || rest.substr(0, end).find('<') != std::string_view::npos) return false;
  *value = Unescaped(rest.substr(0, end));
  return true;
}

bool InspectMacArchive(const std::filesystem::path& archive, MacBundle* bundle, std::string* why) {
  if (bundle == nullptr) return Fail(why, "nowhere to put the result");
  *bundle = MacBundle{};
  const mocktail::update::ZipListResult listed = mocktail::update::ListZipEntries(archive, kMacMostArchiveEntries);
  if (!listed) return Fail(why, "the archive cannot be read: " + listed.error);
  std::string app;
  std::uint64_t unpacked = 0;
  std::uint64_t files = 0;
  std::set<std::string> folded;
  for (const mocktail::update::ZipEntry& entry : listed.entries) {
    if (!mocktail::update::IsSafeWindowsExtractionPath(entry.name)) {
      return Fail(why, "the archive holds a file Windows cannot keep: " + entry.name);
    }
    std::string lowered = entry.name;
    std::transform(lowered.begin(), lowered.end(), lowered.begin(),
                   [](unsigned char c) { return static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c); });
    if (!folded.insert(std::move(lowered)).second) {
      return Fail(why, "the archive holds two files Windows cannot tell apart: " + entry.name);
    }
    const std::size_t slash = entry.name.find('/');
    const std::string top = entry.name.substr(0, slash);
    if (slash == std::string::npos && !entry.directory) {
      return Fail(why, "the archive holds a file outside an application: " + entry.name);
    }
    if (app.empty()) {
      app = top;
    } else if (top != app) {
      return Fail(why, "the archive holds more than one application: " + app + " and " + top);
    }
    if (!entry.directory) {
      ++files;
      if (entry.uncompressed_size > kMacMostUnpackedBytes - unpacked) {
        return Fail(why, "the archive unpacks to more than an application can be");
      }
      unpacked += entry.uncompressed_size;
    }
  }
  if (app.size() <= kAppSuffix.size() || app.substr(app.size() - kAppSuffix.size()) != kAppSuffix || !PlainName(app)) {
    return Fail(why, app.empty() ? "the archive is empty" : "the archive does not hold a macOS application: " + app);
  }
  const auto has = [&listed](const std::string& name) {
    return std::any_of(listed.entries.begin(), listed.entries.end(), [&name](const mocktail::update::ZipEntry& entry) {
      return !entry.directory && entry.name == name;
    });
  };
  const std::string contents = app + "/Contents/";
  const mocktail::update::ZipReadResult properties =
      mocktail::update::ReadZipEntry(archive, contents + "Info.plist", kMacMostPropertyListBytes);
  if (!properties) return Fail(why, app + " has no Info.plist that can be read: " + properties.error);
  if (properties.bytes.rfind("bplist", 0) == 0) {
    return Fail(why, app + " describes itself in a binary property list, which Elixir does not read");
  }
  std::string executable;
  if (!ReadPropertyListString(properties.bytes, "CFBundleExecutable", &executable) || !PlainName(executable)) {
    return Fail(why, app + " does not name its program");
  }
  std::string identifier;
  std::string version;
  ReadPropertyListString(properties.bytes, "CFBundleIdentifier", &identifier);
  ReadPropertyListString(properties.bytes, "CFBundleShortVersionString", &version);
  const std::string program = contents + "MacOS/" + executable;
  const auto found = std::find_if(listed.entries.begin(), listed.entries.end(),
                                  [&program](const mocktail::update::ZipEntry& entry) { return entry.name == program; });
  if (found == listed.entries.end() || found->directory) return Fail(why, app + " is missing its program, " + executable);
  const mocktail::update::ZipReadResult head = mocktail::update::ReadZipEntryStart(archive, program, kMachHeadBytes);
  if (!head) return Fail(why, executable + " cannot be read: " + head.error);
  std::string image_why;
  if (!ReadMachImage(head.bytes, found->uncompressed_size, &bundle->image, &image_why)) {
    return Fail(why, executable + " is not a macOS program: " + image_why);
  }
  for (const MachSlice& slice : bundle->image.slices) {
    if (slice.file_type != 0 && slice.file_type != kMachExecutable) {
      return Fail(why, executable + " is not a program that can be started");
    }
  }
  bundle->app = app;
  bundle->executable = executable;
  bundle->identifier = identifier.size() <= 200 ? identifier : std::string();
  bundle->version = PlainVersion(version) ? version : std::string();
  bundle->files = files;
  bundle->unpacked_bytes = unpacked;
  bundle->sealed = has(contents + "_CodeSignature/CodeResources");
  return true;
}

std::string DescribeMacBundle(const MacBundle& bundle) {
  std::string text = bundle.app;
  if (!bundle.version.empty()) text += " " + bundle.version;
  text += " (" + DescribeMachImage(bundle.image) + ", " + std::to_string(bundle.files) + " files, " +
          std::to_string(bundle.unpacked_bytes / (1024 * 1024)) + " MB";
  text += bundle.sealed ? ", with Apple's seal list)" : ", without a seal list)";
  return text;
}

namespace {

constexpr std::uint32_t kEndRecord = 0x06054b50u;
constexpr std::uint32_t kDirectoryRecord = 0x02014b50u;
constexpr std::uint32_t kLocalRecord = 0x04034b50u;
constexpr std::size_t kEndRecordBytes = 22;
constexpr std::size_t kDirectoryRecordBytes = 46;
constexpr std::size_t kLocalRecordBytes = 30;
constexpr std::size_t kLocalExtraGuess = 512;
constexpr std::uint32_t kLargeFormMark = 0xFFFFFFFFu;

std::uint16_t Little16(std::string_view bytes, std::size_t at) {
  return static_cast<std::uint16_t>(static_cast<unsigned char>(bytes[at]) |
                                    (static_cast<unsigned char>(bytes[at + 1]) << 8));
}

std::uint32_t Little32(std::string_view bytes, std::size_t at) {
  return static_cast<std::uint32_t>(Little16(bytes, at)) |
         (static_cast<std::uint32_t>(Little16(bytes, at + 2)) << 16);
}

struct RemoteEntry {
  std::string name;
  std::uint16_t flags = 0;
  std::uint16_t method = 0;
  std::uint32_t compressed = 0;
  std::uint32_t uncompressed = 0;
  std::uint32_t local_record = 0;
};

struct RemoteReads {
  const MacRangeReader& read;
  std::uint64_t total = 0;

  MacRangeAnswer Take(std::uint64_t offset, std::uint64_t size, bool from_end) {
    MacRangeAnswer answer = read(offset, size, from_end);
    total += answer.bytes.size();
    return answer;
  }
};

bool Inflated(std::string_view packed, std::size_t wanted, bool whole, std::string* out) {
  z_stream stream{};
  if (inflateInit2(&stream, -MAX_WBITS) != Z_OK) return false;
  out->assign(wanted + 1, '\0');
  stream.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(packed.data()));
  stream.avail_in = static_cast<uInt>(packed.size());
  stream.next_out = reinterpret_cast<Bytef*>(out->data());
  stream.avail_out = static_cast<uInt>(out->size());
  const int result = inflate(&stream, Z_SYNC_FLUSH);
  const std::size_t made = out->size() - stream.avail_out;
  inflateEnd(&stream);
  if (whole) {
    out->resize(std::min(made, wanted));
    return result == Z_STREAM_END && made == wanted;
  }
  out->resize(std::min(made, wanted));
  return (result == Z_OK || result == Z_STREAM_END || result == Z_BUF_ERROR) && made > 0;
}

bool PackedBytes(RemoteReads* reads, const RemoteEntry& entry, std::size_t most, std::string* packed,
                 std::string* why) {
  const std::size_t take = static_cast<std::size_t>(std::min<std::uint64_t>(entry.compressed, most));
  const std::size_t asked = kLocalRecordBytes + entry.name.size() + kLocalExtraGuess + take;
  MacRangeAnswer answer = reads->Take(entry.local_record, asked, false);
  const std::string_view record = answer.bytes;
  if (!answer.ok || record.size() < kLocalRecordBytes + entry.name.size()) {
    return Fail(why, "the start of " + entry.name + " could not be read");
  }
  if (Little32(record, 0) != kLocalRecord || Little16(record, 26) != entry.name.size() ||
      record.substr(kLocalRecordBytes, entry.name.size()) != entry.name) {
    return Fail(why, entry.name + " is not where the archive's list says");
  }
  const std::size_t start = kLocalRecordBytes + entry.name.size() + Little16(record, 28);
  if (start + take <= record.size()) {
    packed->assign(record.substr(start, take));
    return true;
  }
  answer = reads->Take(static_cast<std::uint64_t>(entry.local_record) + start, take, false);
  if (!answer.ok || answer.bytes.size() < take) return Fail(why, entry.name + " could not be read");
  packed->assign(answer.bytes, 0, take);
  return true;
}

bool EntryStart(RemoteReads* reads, const RemoteEntry& entry, std::size_t wanted, bool whole, std::size_t most,
                std::string* out, std::string* why) {
  if ((entry.flags & 1u) != 0) return Fail(why, entry.name + " is encrypted");
  if (entry.method != 0 && entry.method != Z_DEFLATED) {
    return Fail(why, entry.name + " is packed in a way Elixir does not read");
  }
  if (entry.compressed == kLargeFormMark || entry.uncompressed == kLargeFormMark ||
      entry.local_record == kLargeFormMark) {
    return Fail(why, entry.name + " is listed in the large form, which is not read from afar");
  }
  if (whole && entry.compressed > most) return Fail(why, entry.name + " is larger than it can be");
  std::string packed;
  if (!PackedBytes(reads, entry, most, &packed, why)) return false;
  if (entry.method == 0) {
    if (whole && packed.size() != wanted) return Fail(why, entry.name + " is shorter than the archive's list says");
    out->assign(packed, 0, std::min(packed.size(), wanted));
    return !out->empty();
  }
  if (!Inflated(packed, wanted, whole, out)) return Fail(why, entry.name + " could not be unpacked");
  return true;
}

}

MacRemoteArchive InspectRemoteMacArchive(const MacRangeReader& read) {
  MacRemoteArchive result;
  if (!read) {
    result.why = "there is nothing to read the archive with";
    return result;
  }
  RemoteReads reads{read};
  const auto done = [&result, &reads](MacRemoteVerdict verdict, std::string why) {
    result.verdict = verdict;
    result.why = std::move(why);
    result.bytes_read = reads.total;
    return result;
  };
  const MacRangeAnswer tail = reads.Take(0, kMacRemoteTailBytes, true);
  if (!tail.ok) {
    if (tail.status == 403 || tail.status == 404) {
      return done(MacRemoteVerdict::kGone, "the archive is no longer there (status " + std::to_string(tail.status) + ")");
    }
    return done(MacRemoteVerdict::kUnknown, "the archive's end could not be read");
  }
  const std::string_view end = tail.bytes;
  std::size_t at = std::string_view::npos;
  if (end.size() >= kEndRecordBytes) {
    for (std::size_t i = end.size() - kEndRecordBytes + 1; i-- > 0;) {
      if (Little32(end, i) == kEndRecord && i + kEndRecordBytes + Little16(end, i + 20) == end.size()) {
        at = i;
        break;
      }
    }
  }
  if (at == std::string_view::npos) return done(MacRemoteVerdict::kUnknown, "the archive has no end record");
  const std::uint16_t count = Little16(end, at + 10);
  const std::uint32_t directory_bytes = Little32(end, at + 12);
  const std::uint32_t directory_at = Little32(end, at + 16);
  if (Little16(end, at + 4) != 0 || Little16(end, at + 6) != 0 || Little16(end, at + 8) != count) {
    return done(MacRemoteVerdict::kUnknown, "the archive is in several parts");
  }
  if (count == 0xFFFFu || directory_bytes == kLargeFormMark || directory_at == kLargeFormMark) {
    return done(MacRemoteVerdict::kUnknown, "the archive is in the large form, which is not read from afar");
  }
  if (count == 0 || count > kMacMostArchiveEntries || directory_bytes < count * kDirectoryRecordBytes ||
      directory_bytes > kMacRemoteMostDirectoryBytes) {
    return done(MacRemoteVerdict::kUnknown, "the archive's list has an impossible size");
  }
  std::string directory;
  if (directory_bytes <= at && Little32(end, at - directory_bytes) == kDirectoryRecord) {
    directory.assign(end.substr(at - directory_bytes, directory_bytes));
  } else {
    const MacRangeAnswer listed = reads.Take(directory_at, directory_bytes, false);
    if (!listed.ok || listed.bytes.size() != directory_bytes) {
      return done(MacRemoteVerdict::kUnknown, "the archive's list could not be read");
    }
    directory = listed.bytes;
  }
  const std::string_view list = directory;
  std::vector<RemoteEntry> entries;
  entries.reserve(count);
  std::size_t cursor = 0;
  for (std::uint16_t i = 0; i < count; ++i) {
    if (cursor + kDirectoryRecordBytes > list.size() || Little32(list, cursor) != kDirectoryRecord) {
      return done(MacRemoteVerdict::kUnknown, "the archive's list is damaged");
    }
    const std::size_t name_bytes = Little16(list, cursor + 28);
    const std::size_t record_bytes =
        kDirectoryRecordBytes + name_bytes + Little16(list, cursor + 30) + Little16(list, cursor + 32);
    if (cursor + record_bytes > list.size()) return done(MacRemoteVerdict::kUnknown, "the archive's list is damaged");
    RemoteEntry entry;
    entry.name.assign(list.substr(cursor + kDirectoryRecordBytes, name_bytes));
    entry.flags = Little16(list, cursor + 8);
    entry.method = Little16(list, cursor + 10);
    entry.compressed = Little32(list, cursor + 20);
    entry.uncompressed = Little32(list, cursor + 24);
    entry.local_record = Little32(list, cursor + 42);
    entries.push_back(std::move(entry));
    cursor += record_bytes;
  }
  if (cursor != list.size()) return done(MacRemoteVerdict::kUnknown, "the archive's list is damaged");
  result.entries = entries.size();

  constexpr std::string_view kProperties = "/Contents/Info.plist";
  const RemoteEntry* properties = nullptr;
  for (const RemoteEntry& entry : entries) {
    if (entry.name.size() <= kProperties.size() ||
        entry.name.compare(entry.name.size() - kProperties.size(), kProperties.size(), kProperties) != 0 ||
        entry.name.find('/') != entry.name.size() - kProperties.size()) {
      continue;
    }
    if (properties != nullptr) return done(MacRemoteVerdict::kUnknown, "the archive holds more than one application");
    properties = &entry;
  }
  if (properties == nullptr) return done(MacRemoteVerdict::kUnknown, "the archive holds no macOS application");
  const std::string app = properties->name.substr(0, properties->name.size() - kProperties.size());
  if (app.size() <= kAppSuffix.size() || app.substr(app.size() - kAppSuffix.size()) != kAppSuffix || !PlainName(app)) {
    return done(MacRemoteVerdict::kUnknown, "the archive does not hold a macOS application: " + app);
  }
  for (const RemoteEntry& entry : entries) {
    if (entry.name.substr(0, entry.name.find('/')) != app) {
      return done(MacRemoteVerdict::kUnknown, "the archive holds more than " + app);
    }
  }
  if (properties->uncompressed == 0 || properties->uncompressed > kMacMostPropertyListBytes) {
    return done(MacRemoteVerdict::kUnknown, app + " has no Info.plist that can be read");
  }
  std::string why;
  std::string text;
  if (!EntryStart(&reads, *properties, properties->uncompressed, true, kMacMostPropertyListBytes, &text, &why)) {
    return done(MacRemoteVerdict::kUnknown, why);
  }
  if (text.rfind("bplist", 0) == 0) {
    return done(MacRemoteVerdict::kUnknown,
                app + " describes itself in a binary property list, which Elixir does not read");
  }
  std::string executable;
  if (!ReadPropertyListString(text, "CFBundleExecutable", &executable) || !PlainName(executable)) {
    return done(MacRemoteVerdict::kUnknown, app + " does not name its program");
  }
  std::string identifier;
  ReadPropertyListString(text, "CFBundleIdentifier", &identifier);
  const std::string program = app + "/Contents/MacOS/" + executable;
  const auto found = std::find_if(entries.begin(), entries.end(),
                                  [&program](const RemoteEntry& entry) { return entry.name == program; });
  if (found == entries.end()) {
    return done(MacRemoteVerdict::kUnknown, app + " is missing its program, " + executable);
  }
  std::string head;
  if (!EntryStart(&reads, *found, kMachHeadBytes, false, kMacRemoteProgramBytes, &head, &why)) {
    return done(MacRemoteVerdict::kUnknown, why);
  }
  std::string image_why;
  if (!ReadMachImage(head, found->uncompressed, &result.image, &image_why)) {
    return done(MacRemoteVerdict::kUnknown, executable + " is not a macOS program: " + image_why);
  }
  result.app = app;
  result.executable = executable;
  result.identifier = identifier.size() <= 200 ? identifier : std::string();
  return done(result.image.Has(MachCpu::kX86_64) ? MacRemoteVerdict::kIntel : MacRemoteVerdict::kNotIntel,
              DescribeMachImage(result.image));
}

}
