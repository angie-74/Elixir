#include "core/config.h"

#include <gtest/gtest.h>

namespace elixir::launcher {
namespace {

Json AppRecord(const char* abi, int code) {
  Json app = Json::MakeObject();
  app.Set("package", "com.roblox.client");
  app.Set("version_code", code);
  app.Set("version_name", "2." + std::to_string(code));
  app.Set("install_dir", "apps/" + std::to_string(code));
  if (abi) app.Set("abi", abi);
  return app;
}

Json OldProfile() {
  Json root = Json::MakeObject();
  root.Set("schema", 2);
  root.Set("installed", AppRecord("arm64-v8a", 91));
  root.Set("performance", Json::MakeObject()).Set("high_priority", true);
  auto& source = root.Set("roblox", Json::MakeObject());
  source.Set("abi", "arm64-v8a");
  source.Set("allow_unofficial_apks", true);
  source.Set("check_for_new_version", false);
  source.Set("auto_update", true);
  source.Set("last_check", 101);
  source.Set("previous", AppRecord("arm64-v8a", 90));
  source.Set("previous_snapshot", "wrong-snapshot");
  return root;
}

TEST(LauncherConfigMigration, RestoresTheX64InstallAndItsOwnRollbackAndUpdateState) {
  Json old = OldProfile();
  Json source = *old.Find("roblox");
  auto& slot = source.Set("alternate", Json::MakeObject());
  slot.Set("installed", AppRecord("x86_64", 17)).Set("local_sha256", std::string(64, 'f'));
  slot.Set("previous", AppRecord("x86_64", 16));
  slot.Set("previous_snapshot", "saved-x64");
  slot.Set("auto_update", false);
  slot.Set("last_check", 79);
  old.Set("roblox", source);
  const auto config = ConfigFromJson(old, nullptr);
  EXPECT_EQ(config.roblox.abi, "x86_64");
  EXPECT_EQ(config.installed.abi, "x86_64");
  EXPECT_EQ(config.installed.version_code, 17);
  EXPECT_EQ(config.installed.install_dir, "apps/17");
  EXPECT_EQ(config.installed.local_sha256, std::string(64, 'f'));
  EXPECT_EQ(config.roblox.previous.version_code, 16);
  EXPECT_EQ(config.roblox.previous_snapshot, "saved-x64");
  EXPECT_FALSE(config.roblox.auto_update);
  EXPECT_EQ(config.roblox.last_check, 79);
  EXPECT_FALSE(config.roblox.check_for_new_version);
  EXPECT_TRUE(config.roblox.allow_unofficial_apks);
  EXPECT_TRUE(config.performance.high_priority);
  const auto saved = ConfigToJson(config);
  EXPECT_EQ(saved.Find("roblox")->Find("alternate"), nullptr);
  EXPECT_EQ(saved.Dump().find("arm64-v8a"), std::string::npos);
  EXPECT_EQ(SerializeConfig(ConfigFromJson(saved, nullptr)), SerializeConfig(config));
}

TEST(LauncherConfigMigration, NoMatchingInstallNeverPromotesAnOldRollback) {
  Json old = OldProfile();
  const auto missing = ConfigFromJson(old, nullptr);
  EXPECT_FALSE(missing.installed.present());
  EXPECT_FALSE(missing.roblox.previous.present());
  EXPECT_TRUE(missing.roblox.previous_snapshot.empty());
  EXPECT_EQ(missing.roblox.last_check, 0);
  EXPECT_TRUE(missing.roblox.allow_unofficial_apks);

  for (const auto& invalid : {AppRecord("arm64-v8a", 14), AppRecord("x86_64", 0), AppRecord("other", 11)}) {
    Json source = *old.Find("roblox");
    auto& slot = source.Set("alternate", Json::MakeObject());
    slot.Set("installed", invalid);
    slot.Set("previous", AppRecord("x86_64", 12));
    slot.Set("previous_snapshot", "orphan");
    old.Set("roblox", source);
    const auto config = ConfigFromJson(old, nullptr);
    EXPECT_FALSE(config.installed.present());
    EXPECT_FALSE(config.roblox.previous.present());
    EXPECT_TRUE(config.roblox.previous_snapshot.empty());
  }
}

TEST(LauncherConfigMigration, KeepsLegacyX64AndDiscardsWrongArchitectureHistory) {
  Json root = Json::MakeObject();
  root.Set("installed", AppRecord(nullptr, 19));
  auto& source = root.Set("roblox", Json::MakeObject());
  source.Set("previous", AppRecord("arm64-v8a", 18));
  source.Set("previous_snapshot", "incompatible");
  source.Set("alternate", Json::MakeObject()).Set("installed", AppRecord("arm64-v8a", 20));
  auto config = ConfigFromJson(root, nullptr);
  EXPECT_EQ(config.installed.abi, "x86_64");
  EXPECT_EQ(config.installed.version_code, 19);
  EXPECT_FALSE(config.roblox.previous.present());
  EXPECT_TRUE(config.roblox.previous_snapshot.empty());
  EXPECT_FALSE(config.roblox.allow_unofficial_apks);
  config.installed.abi = "arm64-v8a";
  EXPECT_FALSE(config.installed.present());
  EXPECT_EQ(ConfigToJson(config).Find("installed"), nullptr);
  root.Set("installed", AppRecord("x86_64", 1)).Set("abi", 42);
  EXPECT_FALSE(ConfigFromJson(root, nullptr).installed.present());
}

}
}
