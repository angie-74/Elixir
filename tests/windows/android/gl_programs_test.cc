#include "android/egl_cache.h"
#include "android/gl_programs.h"
#include "graphics/bundled_drivers.h"
#include "android/gles_dispatch.h"

#include <cstdlib>
#include <filesystem>
#include <string>

#include <gtest/gtest.h>

namespace {
using namespace elixir::android;
namespace fs = std::filesystem;

template <typename Fn>
Fn Host(const char* name) {
  return reinterpret_cast<Fn>(gles::Resolve(name));
}

template <typename Result, typename... Args>
Result Call(const char* name, Args... args) {
  using Fn = Result (ELIXIR_SYSV *)(Args...);
  const auto override = gles::ProgramThunk(name);
  if (!override) {
    ADD_FAILURE() << name;
    return Result();
  }
  return reinterpret_cast<Fn>(override)(args...);
}

TEST(GlProgramRouting, LeavesDefaultAndUnrelatedEntriesAlone) {
  EXPECT_EQ(gles::ProgramThunk(nullptr), nullptr);
  EXPECT_EQ(gles::ProgramThunk("glDrawArrays"), nullptr);
  const char* opt = std::getenv("ELIXIR_GL_PROGRAM_CACHE");
  if (!opt || std::strcmp(opt, "1")) {
    EXPECT_EQ(gles::ProgramThunk("glLinkProgram"), nullptr);
    return;
  }
  for (auto name : {"glBindAttribLocation", "glCompileShader", "glCreateProgram", "glDeleteProgram",
                    "glDeleteShader", "glGetProgramiv", "glGetShaderiv", "glLinkProgram", "glProgramBinary",
                    "glProgramParameteri", "glShaderBinary", "glShaderSource", "glTransformFeedbackVaryings"})
    EXPECT_NE(gles::ProgramThunk(name), nullptr) << name;
}

class GlPrograms : public ::testing::Test {
 protected:
  void* display = nullptr;
  void* context = nullptr;
  void* surface = nullptr;
  fs::path directory;

  void SetUp() override {
    if (!gles::ProgramThunk("glLinkProgram") || (!std::getenv("ELIXIR_ANGLE_DIR") &&
        !elixir::graphics::HasProvider(elixir::graphics::Provider::Angle))) GTEST_SKIP();
    using GetDisplay = void* (ELIXIR_SYSV *)(void*);
    display = reinterpret_cast<GetDisplay>(FindEglEntryPoint("eglGetDisplay"))(nullptr);
    ASSERT_NE(display, nullptr);
    ASSERT_TRUE(Host<unsigned (*)(void*, int*, int*)>("eglInitialize")(display, nullptr, nullptr));
    int count = 0;
    void* config = nullptr;
    const int attrs[]{0x3033, 1, 0x3040, 0x40, 0x3038};
    ASSERT_TRUE(Host<unsigned (*)(void*, const int*, void**, int, int*)>("eglChooseConfig")(
        display, attrs, &config, 1, &count));
    ASSERT_EQ(count, 1);
    const int es3[]{0x3098, 3, 0x3038};
    context = Host<void* (*)(void*, void*, void*, const int*)>("eglCreateContext")(display, config, nullptr, es3);
    ASSERT_NE(context, nullptr);
    const int size[]{0x3057, 1, 0x3056, 1, 0x3038};
    surface = Host<void* (*)(void*, void*, const int*)>("eglCreatePbufferSurface")(display, config, size);
    ASSERT_NE(surface, nullptr);
    ASSERT_TRUE(Host<unsigned (*)(void*, void*, void*, void*)>("eglMakeCurrent")(display, surface, surface, context));
    directory = fs::temp_directory_path() / ("elixir-gles-" + std::to_string(GetCurrentProcessId()) +
                                              "-" + std::to_string(GetTickCount64()));
    ASSERT_TRUE(fs::create_directory(directory));
    ConfigureEglCache(directory);
    Open();
  }

  void Open() {
    InstallEglCache(display, "test", "ES3", nullptr);
    ASSERT_TRUE(ProgramCacheAvailable());
    gles::RegisterProgramContext(context, nullptr);
  }

  void TearDown() override {
    if (!display) return;
    gles::ClearProgramContexts();
    ReleaseEglCache(display);
    ConfigureEglCache({});
    Host<unsigned (*)(void*, void*, void*, void*)>("eglMakeCurrent")(display, nullptr, nullptr, nullptr);
    if (surface) Host<unsigned (*)(void*, void*)>("eglDestroySurface")(display, surface);
    if (context) Host<unsigned (*)(void*, void*)>("eglDestroyContext")(display, context);
    Host<unsigned (*)(void*)>("eglTerminate")(display);
    if (directory.empty()) return;
    fs::remove(directory / "programs.bin");
    fs::remove(directory);
  }

  unsigned Shader(unsigned type, const char* body, bool query) {
    const auto id = Host<unsigned (*)(unsigned)>("glCreateShader")(type);
    const char* input[]{"#version 300 es\n", body};
    Call<void>("glShaderSource", id, 2, static_cast<const void*>(input), static_cast<const void*>(nullptr));
    Call<void>("glCompileShader", id);
    if (query) {
      int ok = 0;
      Call<void>("glGetShaderiv", id, 0x8b81u, static_cast<void*>(&ok));
      EXPECT_EQ(ok, 1);
    }
    return id;
  }

  enum class Mode { Standard, Alternate, Feedback, Attributes, Async };

  void Link(Mode mode = Mode::Standard, unsigned expected_error = 0) {
    auto program = Call<unsigned>("glCreateProgram");
    auto vertex = Shader(0x8b31, "in vec4 pos; out float foo; void main(){gl_Position=pos;foo=pos.x;}",
                         mode != Mode::Async);
    auto fragment = Shader(0x8b30, mode == Mode::Alternate ?
        "precision mediump float;out vec4 color;void main(){color=vec4(0.2);}" :
        "precision mediump float;out vec4 color;void main(){color=vec4(1.0);}", true);
    const auto attach = Host<void (*)(unsigned, unsigned)>("glAttachShader");
    attach(program, vertex);
    attach(program, fragment);
    const char* varying = "foo";
    if (mode == Mode::Feedback)
      Call<void>("glTransformFeedbackVaryings", program, 1, static_cast<const void*>(&varying), 0x8c8cu);
    if (mode == Mode::Attributes)
      Call<void>("glBindAttribLocation", program, 3u, static_cast<const void*>("pos"));
    Call<void>("glLinkProgram", program);
    int ok = 0;
    Call<void>("glGetProgramiv", program, 0x8b82u, static_cast<void*>(&ok));
    EXPECT_EQ(ok, 1);
    if (mode == Mode::Attributes)
      EXPECT_EQ(Host<int (*)(unsigned, const char*)>("glGetAttribLocation")(program, "pos"), 3);
    Call<void>("glDeleteShader", vertex);
    Call<void>("glDeleteShader", fragment);
    Call<void>("glDeleteProgram", program);
    EXPECT_EQ(Host<unsigned (*)()>("glGetError")(), expected_error);
    EXPECT_EQ(Host<unsigned (*)()>("glGetError")(), 0u);
  }
};

TEST_F(GlPrograms, PersistsVerifiedSourcesAndExcludesAmbiguousLinks) {
  const auto before = gles::ProgramCacheHits();
  Link();
  EXPECT_EQ(gles::ProgramCacheHits(), before);
  gles::ForgetProgramContext(context);
  ReleaseEglCache(display);
  Open();
  Host<void (*)(unsigned)>("glEnable")(0xffffffffu);
  Link(Mode::Standard, 0x0500u);
  EXPECT_EQ(gles::ProgramCacheHits(), before + 1);
  Link(Mode::Alternate);
  Link(Mode::Attributes);
  Link(Mode::Feedback);
  Link(Mode::Async);
  gles::ForgetProgramContext(context);
  Link();
  gles::RegisterProgramContext(context, nullptr);
  gles::RegisterProgramContext(&context, context);
  Link();
  EXPECT_EQ(gles::ProgramCacheHits(), before + 1);
}

TEST_F(GlPrograms, FollowsTheDisplayBlobCachePreference) {
  const auto before = gles::ProgramCacheHits();
  Link();
  gles::ClearProgramContexts();
  ReleaseEglCache(display);
  using Size = std::intptr_t;
  using Store = void (*)(const void*, Size, const void*, Size);
  using Read = Size (*)(const void*, Size, void*, Size);
  const auto install = +[](void*, Store, Read) {};
  InstallEglCache(display, "test", "ES3", reinterpret_cast<void*>(install));
  ASSERT_FALSE(ProgramCacheAvailable());
  gles::RegisterProgramContext(context, nullptr);
  Link();
  EXPECT_EQ(gles::ProgramCacheHits(), before);
}

}
