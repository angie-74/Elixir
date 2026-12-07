// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#include "update/mac_deployment.h"

#define JSON_NOEXCEPTION 1
#include <nlohmann/json.hpp>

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

}
