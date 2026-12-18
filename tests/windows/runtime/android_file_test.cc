#include "elixir_runtime/guest_environment.h"

#include <windows.h>
#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <memory>
#include <utility>
#include <vector>

#include "bionic/files/files.h"
#include "bionic/vfs.h"
#include "jnivm/jnivm.h"

namespace elixir::runtime {
namespace {
namespace fs = std::filesystem;
using jnivm::FileOperation;

class AppFolders : public testing::Test {
 protected:
  void SetUp() override {
    root = fs::temp_directory_path() / (L"elixir-android-files-" + std::to_wstring(GetCurrentProcessId()) +
                                       L"-" + std::to_wstring(GetTickCount64()));
    ASSERT_TRUE(fs::create_directory(root));
    auto mounts = bionic::files::DefaultMounts("com.elixir.sample", root.generic_u8string());
    ASSERT_TRUE(bionic::files::EnsureMountDirectories(mounts));
    ASSERT_TRUE(fs::create_directory(root / "apk"));
    mounts.push_back({"/data/app/com.elixir.sample", (root / "apk").generic_u8string(), true});
    bionic::vfs::SetMounts(mounts.data(), mounts.size());
    vm = std::make_unique<jnivm::VM>();
    vm->SetEnsureDirectoryQuery(&EnsureAndroidDirectory);
    vm->SetFileQuery(&QueryAndroidFile, "com.elixir.sample");
    env = vm->GetJNIEnv();
    ASSERT_TRUE(env);
    context_class = env->FindClass("android/content/Context");
    context = env->AllocObject(context_class);
    file_class = env->FindClass("java/io/File");
    ASSERT_TRUE(file_class && context && context_class);
  }

  void TearDown() override {
    vm.reset();
    bionic::vfs::SetMounts(nullptr, 0);
    if (!root.empty()) fs::remove_all(root);
  }

  std::string Path(jobject file) {
    if (!file) return {};
    const auto get = env->GetMethodID(file_class, "getPath", "()Ljava/lang/String;");
    const auto text = static_cast<jstring>(env->CallObjectMethod(file, get));
    if (!text) return {};
    const char* utf = env->GetStringUTFChars(text, nullptr);
    std::string value = utf ? utf : "";
    if (utf) env->ReleaseStringUTFChars(text, utf);
    return value;
  }

  jobject Folder(const char* name) {
    return env->CallObjectMethod(context, env->GetMethodID(context_class, name, "()Ljava/io/File;"));
  }

  bool Query(jobject file, const char* name) {
    return env->CallBooleanMethod(file, env->GetMethodID(file_class, name, "()Z")) == JNI_TRUE;
  }

  fs::path root;
  std::unique_ptr<jnivm::VM> vm;
  JNIEnv* env = nullptr;
  jclass context_class = nullptr, file_class = nullptr;
  jobject context = nullptr;
};

TEST_F(AppFolders, CreatesAndReusesScopedInternalAndExternalDirectories) {
  for (const auto& [method, suffix] : std::vector<std::pair<const char*, std::string>>{
           {"getDataDir", ""}, {"getFilesDir", "/files"}, {"getCacheDir", "/cache"},
           {"getCodeCacheDir", "/code_cache"}, {"getNoBackupFilesDir", "/no_backup"}}) {
    const auto file = Folder(method);
    ASSERT_TRUE(file) << method;
    EXPECT_EQ(Path(file), "/data/user/0/com.elixir.sample" + suffix);
    EXPECT_TRUE(Query(file, "exists"));
    EXPECT_TRUE(Query(file, "isDirectory"));
    EXPECT_FALSE(Query(file, "isFile"));
    EXPECT_FALSE(Query(file, "mkdirs"));
    EXPECT_EQ(Path(Folder(method)), Path(file));
  }
  auto directory = env->GetMethodID(context_class, "getDir", "(Ljava/lang/String;I)Ljava/io/File;");
  auto custom = env->CallObjectMethod(context, directory, env->NewStringUTF("snapshots"), 0);
  EXPECT_EQ(Path(custom), "/data/user/0/com.elixir.sample/app_snapshots");
  EXPECT_TRUE(fs::is_directory(root / "data/com.elixir.sample/app_snapshots"));
  EXPECT_FALSE(env->CallObjectMethod(context, directory, env->NewStringUTF("../escaped"), 0));
  EXPECT_EQ(Path(Folder("getExternalCacheDir")), "/sdcard/Android/data/com.elixir.sample/cache");
  EXPECT_EQ(Path(Folder("getObbDir")), "/sdcard/Android/obb/com.elixir.sample");
  const auto external = env->GetMethodID(context_class, "getExternalFilesDir", "(Ljava/lang/String;)Ljava/io/File;");
  jvalue type{};
  EXPECT_EQ(Path(env->CallObjectMethodA(context, external, &type)), "/sdcard/Android/data/com.elixir.sample/files");
  type.l = env->NewStringUTF("Pictures");
  EXPECT_EQ(Path(env->CallObjectMethodA(context, external, &type)), "/sdcard/Android/data/com.elixir.sample/files/Pictures");
  EXPECT_TRUE(fs::is_directory(root / "sdcard/Android/data/com.elixir.sample/files/Pictures"));
  type.l = env->NewStringUTF("../../outside");
  EXPECT_FALSE(env->CallObjectMethodA(context, external, &type));
}

TEST_F(AppFolders, DistinguishesSingleAndRecursiveCreationAndExistingFiles) {
  auto parent = Folder("getFilesDir");
  auto ctor = env->GetMethodID(file_class, "<init>", "(Ljava/io/File;Ljava/lang/String;)V");
  jobject leaf = env->NewObject(file_class, ctor, parent, env->NewStringUTF("pictures/shot"));
  EXPECT_EQ(Path(leaf), "/data/user/0/com.elixir.sample/files/pictures/shot");
  EXPECT_FALSE(Query(leaf, "mkdir"));
  EXPECT_FALSE(Query(leaf, "exists"));
  EXPECT_TRUE(Query(leaf, "mkdirs"));
  EXPECT_FALSE(Query(leaf, "mkdirs"));
  EXPECT_TRUE(Query(leaf, "isDirectory"));
  EXPECT_TRUE(fs::is_directory(root / "data/com.elixir.sample/files/pictures/shot"));
  jvalue pair[2]{};
  pair[0].l = env->NewStringUTF("/data/data/com.elixir.sample/files");
  pair[1].l = env->NewStringUTF("private");
  auto from_pair = env->NewObjectA(file_class, env->GetMethodID(file_class, "<init>",
      "(Ljava/lang/String;Ljava/lang/String;)V"), pair);
  const auto mkdir = env->GetMethodID(file_class, "mkdir", "()Z");
  EXPECT_EQ(env->CallBooleanMethodA(from_pair, mkdir, nullptr), JNI_TRUE);
  EXPECT_FALSE(Query(from_pair, "mkdir"));
  const auto disk_file = root / "data/com.elixir.sample/files/private/hello.txt";
  std::ofstream(disk_file) << "hello";
  auto from_path = env->NewObject(file_class, env->GetMethodID(file_class, "<init>", "(Ljava/lang/String;)V"),
                                  env->NewStringUTF("/data/data/com.elixir.sample/files/private/hello.txt"));
  EXPECT_TRUE(Query(from_path, "isFile"));
  EXPECT_TRUE(Query(from_path, "exists"));
  EXPECT_FALSE(Query(from_path, "isDirectory"));
  EXPECT_FALSE(Query(from_path, "mkdirs"));
}

TEST_F(AppFolders, DeclinesReadOnlyUnmappedAndEscapingTargets) {
  EXPECT_TRUE(QueryAndroidFile("/data/app/com.elixir.sample", FileOperation::kIsDirectory));
  for (const auto& guest : {"/data/app/com.elixir.sample/new", "/data/user/0/com.other.app/new",
       "/data/user/0/com.elixir.sample/../../escape", "/data/user/0/com.elixir.sample/files\\escape",
       "/data/user/0/com.elixir.sample/named:stream", "//?/C:/escape", "C:/escape", "\\\\server\\share", ""}) {
    EXPECT_FALSE(QueryAndroidFile(guest, FileOperation::kMkdirs)) << guest;
    EXPECT_FALSE(EnsureAndroidDirectory(guest)) << guest;
  }
  EXPECT_FALSE(fs::exists(root / "apk/new"));
  EXPECT_FALSE(fs::exists(root / "escape"));
  const auto link = root / "data/com.elixir.sample/link";
  const auto target = root / "apk";
  if (CreateSymbolicLinkW(link.c_str(), target.c_str(), SYMBOLIC_LINK_FLAG_DIRECTORY |
                                                        SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE)) {
    EXPECT_FALSE(QueryAndroidFile("/data/data/com.elixir.sample/link/escape", FileOperation::kMkdirs));
    EXPECT_FALSE(fs::exists(target / "escape"));
    fs::remove(link);
  }
}

}
}
