#include "core/apk_component.h"
#include "core/json.h"
#include "core/roblox_download.h"
#include "core/sha256.h"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>

namespace fs = std::filesystem;
using namespace elixir::launcher;
static int checks = 0;

void Check(bool valid, const char* stage, const ApkResult* result = nullptr) {
  if (!valid) {
    std::cerr << "FAIL " << stage << '\n';
    if (result) std::cerr << result->log;
    throw std::runtime_error(stage);
  }
  std::cout << "ok " << ++checks << "  " << stage << std::endl;
}

std::string Text(const fs::path& file) {
  std::ifstream stream(file, std::ios::binary);
  if (!stream) throw std::runtime_error("missing fixture");
  return std::string(std::istreambuf_iterator<char>(stream), {});
}

std::string Hash(const fs::path& file) {
  std::string digest;
  std::wstring error;
  if (!Sha256File(file.wstring(), &digest, &error)) throw std::runtime_error("hash failed");
  return digest;
}

bool Clean(const fs::path& root) {
  for (const auto& entry : fs::recursive_directory_iterator(root)) {
    const auto name = entry.path().filename().string();
    if (name.find("signer.json") != std::string::npos || name.find(".installing-") != std::string::npos ||
        name.find(".extracting-") != std::string::npos || name.find(".old-") != std::string::npos) return false;
  }
  return true;
}

int wmain() try {
  const auto root = fs::current_path();
  const auto fixture = root / "synthetic";
  const auto run = root / ("run-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  const auto work = run / "work";
  const auto apps = run / "apps";
  fs::create_directories(work);
  fs::create_directories(apps);
  const auto file = [&](const char* name) { return (fixture / name).wstring(); };
  const std::string official = Text(file("known.txt")), local = Text(file("unknown.txt"));
  const std::string pins_digest = Hash(file("pins.json"));
  const std::string approved = Hash(file("unknown.apk"));
  const std::string other = Hash(file("replaced.apk"));
  ApkComponent tool;
  tool.configured = tool.found = true;
  tool.path = (root / "fixture_tool.exe").wstring();
  tool.trust_manifest = file("pins.json");
  std::wstring error;
  SigningPins pins;
  Check(LoadSigningPins(tool.trust_manifest, &pins, &error) && pins.sha256.size() == 1 &&
        Sha256Equal(pins.sha256.front(), official), "synthetic trust manifest");
  const auto check = [&](const char* name, bool allow, std::string_view abi = "x86_64") {
    return ValidateApk(tool, file(name), work.wstring(), {}, nullptr, abi, allow);
  };
  const auto rejected = ValidateApk(tool, file("unknown.apk"), work.wstring(), {}, nullptr);
  Check(!rejected.ok && rejected.metadata.local_sha256.empty(), "default denies unknown signer", &rejected);
  Check(rejected.reports.size() == 1 && rejected.reports.front().signature_verified &&
        !rejected.reports.front().trusted && rejected.reports.front().certificates.size() == 1 &&
        Sha256Equal(rejected.reports.front().certificates.front(), local), "inspect validates signature without publisher trust", &rejected);
  const auto known = check("known.apk", false);
  Check(known.ok && known.metadata.local_sha256.empty() &&
        Sha256Equal(known.metadata.signer_sha256, official), "pinned publisher accepted", &known);
  const auto known_also = check("known.apk", true);
  Check(known_also.ok && known_also.metadata.local_sha256.empty(), "official flow stays official with opt-in", &known_also);
  const auto current = InstallApk(tool, known.metadata, apps.wstring(), {}, nullptr);
  Check(current.ok, "official fixture installed", &current);
  const fs::path trusted = fs::u8path(current.metadata.install_dir);
  const auto basehash = Hash(trusted / "base.apk");
  const auto meta = Hash(trusted / "elixir-install.json");
  Check(Sha256Equal(basehash, Hash(file("known.apk"))), "official file preserved");
  std::ofstream(trusted / "retained.txt") << "preserved";
  const auto a = check("unknown.apk", true);
  Check(a.ok && a.metadata.signature_verified && a.metadata.signer_status == "Unofficial APK" &&
        Sha256Equal(a.metadata.local_sha256, approved) && Sha256Equal(a.metadata.signer_sha256, local) &&
        !a.reports.front().trusted, "explicit opt-in identifies the exact file and signer", &a);
  const auto arm = check("arm.apk", true, "arm64-v8a");
  Check(!arm.ok && arm.metadata.local_sha256.empty(), "explicit ARM64 package rejected", &arm);
  Check(!check("known.apk", false, "arm64-v8a").ok && !check("unknown.apk", true, "x86").ok,
        "unsupported requested architecture rejected");
  Check(!check("known_arm.apk", false).ok && !check("known_arm.apk", true).ok,
        "trusted publisher cannot install an ARM-only APK");
  Check(PrimaryAbi({"arm64-v8a"}).empty() && PrimaryAbi({"arm64-v8a", "x86_64"}) == "x86_64" &&
        AppInstallDirectory(apps.wstring(), "com.roblox.client", 4242, "arm64-v8a").empty(),
        "only x86_64 can be selected or given an installation path");
  const auto dual = check("dual.apk", true);
  Check(dual.ok && dual.metadata.abi == "x86_64" && dual.metadata.HasSelectedEngine() &&
        dual.metadata.abis == std::vector<std::string>{"x86_64"} &&
        Sha256Equal(dual.metadata.local_sha256, Hash(file("dual.apk"))), "local multi-ABI package selects x86_64", &dual);
  const auto pinned_dual = VerifyRobloxPackage(tool, {file("known_dual.apk")}, pins, work.wstring(), {}, nullptr);
  Check(pinned_dual.ok && pinned_dual.metadata.HasSelectedEngine() && pinned_dual.metadata.local_sha256.empty(),
        "verified multi-ABI download selects x86_64", &pinned_dual);
  Check(!VerifyRobloxPackage(tool, {file("known_dual.apk")}, pins, work.wstring(), {}, nullptr, "arm64-v8a").ok,
        "download verification rejects unsupported ABI");
  for (const auto name : {"arm.apk", "wrong.apk", "broken.apk", "unsigned.apk", "base_unk.apk", "split_unk.apk",
                          "unknown.xapk", "unknown.apkm"}) {
    const auto invalid = check(name, true);
    Check(!invalid.ok && invalid.metadata.local_sha256.empty(), name, &invalid);
  }
  auto unconfigured = tool;
  unconfigured.trust_manifest = (run / "missing.json").wstring();
  Check(!ValidateApk(unconfigured, file("unknown.apk"), work.wstring(), {}, nullptr, "x86_64", true).ok,
        "missing trust manifest fails closed");
  std::ofstream(run / "invalid.json") << "{}";
  unconfigured.trust_manifest = (run / "invalid.json").wstring();
  Check(!ValidateApk(unconfigured, file("unknown.apk"), work.wstring(), {}, nullptr, "x86_64", true).ok,
        "invalid trust manifest fails closed");
  const auto multi = check("multi.apk", true);
  Check(!multi.ok && multi.metadata.local_sha256.empty(), "multi-signer file rejected with local opt-in", &multi);
  Check(!check("multi.apk", false).ok, "multi-signer file rejected by default");
  const auto split = ValidateApkFiles(tool, {file("base_known.apk"), file("split_known.apk")}, {}, nullptr);
  Check(split.ok && split.metadata.HasSelectedEngine() && split.metadata.local_sha256.empty(),
        "matching official split accepted", &split);
  Check(!ValidateApkFiles(tool, {file("base_unk.apk"), file("split_unk.apk")}, {}, nullptr).ok,
        "unknown split denied");
  Check(!ValidateApkFiles(tool, {file("base_known.apk"), file("split_unk.apk")}, {}, nullptr).ok,
        "mixed split signers denied");
  Check(!VerifyRobloxPackage(tool, {file("multi.apk")}, pins, work.wstring(), {}, nullptr).ok,
        "multi-signer file rejected on download path");
  Check(!VerifyRobloxPackage(tool, {file("unknown.apk")}, pins, work.wstring(), {}, nullptr).ok,
        "automatic download verification stays strict");
  Check(VerifyRobloxPackage(tool, {file("known.apk")}, pins, work.wstring(), {}, nullptr).ok,
        "pinned download verification still works");
  Check(!InstallApk(tool, a.metadata, apps.wstring(), {}, nullptr).ok, "missing approval denied");
  Check(!InstallApk(tool, a.metadata, apps.wstring(), {}, nullptr, "no").ok, "invalid approval denied");
  Check(!InstallApk(tool, a.metadata, apps.wstring(), {}, nullptr, other).ok, "wrong file digest denied");
  const auto selected = run / "selected APK.apk";
  fs::copy_file(file("unknown.apk"), selected);
  auto validation = ValidateApk(tool, selected.wstring(), work.wstring(), {}, nullptr, "x86_64", true);
  Check(validation.ok && Sha256Equal(validation.metadata.local_sha256, approved), "manual selection held", &validation);
  fs::copy_file(file("replaced.apk"), selected, fs::copy_options::overwrite_existing);
  Check(!InstallApk(tool, validation.metadata, apps.wstring(), {}, nullptr, approved).ok && Clean(apps),
        "same-signer replacement refused and staging cleaned");
  auto wrong_signer = a.metadata;
  wrong_signer.signer_sha256 = official;
  Check(!InstallApk(tool, wrong_signer, apps.wstring(), {}, nullptr, approved).ok && Clean(apps),
        "signer mismatch refused and temporary pin removed");
  std::atomic<bool> cancelled{false};
  const auto cancel = InstallApk(tool, a.metadata, (run / "cancelled").wstring(),
      [&](const ApkProgress& progress) { if (progress.percent >= 35) cancelled.store(true); }, &cancelled, approved);
  std::atomic<bool> late_cancelled{false};
  const auto late = InstallApk(tool, a.metadata, (run / "late").wstring(),
      [&](const ApkProgress& progress) { if (progress.percent >= 92) late_cancelled.store(true); }, &late_cancelled, approved);
  Check(!late.ok && Clean(run), "cancellation before rename leaves no temporary files");
  const auto install = InstallApk(tool, a.metadata, apps.wstring(), {}, nullptr, approved);
  Check(install.ok && Clean(apps), "approved local file installed with no transient pin", &install);
  const auto location = fs::u8path(install.metadata.install_dir);
  Check(location != trusted && location.parent_path() == trusted.parent_path() &&
        Sha256Equal(Hash(location / "base.apk"), approved), "separate installation for same version");
  Check(fs::exists(location / "lib" / "libroblox.so") && fs::exists(location / "assets" / "content" / "fixture.txt"),
        "fixture library and asset extracted");
  std::string reason;
  const auto record = Json::Parse(Text(location / "elixir-install.json"), &reason);
  Check(record && Sha256Equal(record->GetString("signer_sha256"), local) &&
        Sha256Equal(record->GetString("local_sha256"), approved), "installed record binds digest and signer");
  const auto recovery = run / "asset-recovery";
  fs::create_directory(recovery);
  fs::copy_file(location / "base.apk", recovery / "base.apk");
  Check(!EnsureInstalledAssets(tool, recovery.wstring(), nullptr).ok, "asset recovery has no implicit trust");
  Check(!EnsureInstalledAssets(tool, recovery.wstring(), nullptr, other, local).ok,
        "asset recovery checks approved digest");
  Check(!EnsureInstalledAssets(tool, recovery.wstring(), nullptr, approved, official).ok && Clean(recovery),
        "asset recovery checks exact approved signer");
  const auto recovered = EnsureInstalledAssets(tool, recovery.wstring(), nullptr, approved, local);
  Check(recovered.ok && Clean(recovery) && fs::exists(recovery / "assets" / "content" / "fixture.txt"),
        "asset recovery removes transient signer file", &recovered);
  auto unsupported = dual.metadata;
  unsupported.abi = "arm64-v8a";
  Check(!InstallApk(tool, unsupported, apps.wstring(), {}, nullptr, dual.metadata.local_sha256).ok,
        "installation rejects unsupported ABI after validation");
  const auto second = InstallApk(tool, dual.metadata, apps.wstring(), {}, nullptr, dual.metadata.local_sha256);
  const auto dual_path = fs::u8path(second.metadata.install_dir);
  Check(second.ok && dual_path != location &&
        Sha256Equal(Hash(dual_path / "lib" / "libroblox.so"), Hash(location / "lib" / "libroblox.so")),
        "multi-ABI installation extracts only the approved x86_64 engine", &second);
  Check(Sha256Equal(Hash(file("pins.json")), pins_digest) && !check("unknown.apk", false).ok,
        "no trust persists after approval");
  Check(Sha256Equal(Hash(trusted / "base.apk"), basehash) && Sha256Equal(Hash(trusted / "elixir-install.json"), meta) &&
        Text(trusted / "retained.txt") == "preserved" && Clean(run), "official install untouched and all pins removed");
  Check(!cancel.ok && Clean(run), "cancelled install leaves no staging or pin");
  std::cout << "Passed " << checks << " checks.\n";
  return 0;
} catch (const std::exception& ex) {
  std::cerr << ex.what() << '\n';
  return 1;
}
