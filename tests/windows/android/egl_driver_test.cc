#include "android/android_internal.h"
#include "android/egl_driver.h"
#include "graphics/bundled_drivers.h"
#include <array>
#include <cstdlib>
#include <cstdio>
#include <string_view>
#include <gtest/gtest.h>

namespace {
using namespace elixir::android;
using elixir::abi::SysvFn;

template <class T>
auto E(const char* name) {
  return reinterpret_cast<SysvFn<T>>(FindEglEntryPoint(name));
}

template <class T>
auto G(const char* name) {
  return reinterpret_cast<SysvFn<T>>(FindGlesEntryPoint(name));
}

TEST(EglDriver, RejectsUnknownAndForeignHandles) {
  auto lookup = E<void*(const char*)>("eglGetProcAddress");
  ASSERT_NE(lookup, nullptr);
  EXPECT_EQ(lookup("glNoSuchProcedure"), nullptr);
  EXPECT_EQ(lookup("glGetVkProcAddrNV"), nullptr);
  EXPECT_EQ(lookup("glBufferData"), FindGlesEntryPoint("glBufferData"));
  EXPECT_EQ(lookup("eglSwapInterval"), FindEglEntryPoint("eglSwapInterval"));
  auto create = E<void*(void*, void*, void*, const int*)>("eglCreateWindowSurface");
  EXPECT_EQ(create(nullptr, nullptr, reinterpret_cast<void*>(1), nullptr), nullptr);
  EXPECT_EQ(E<int()>("eglGetError")(), 0x300b);
  EXPECT_EQ(E<int()>("eglGetError")(), 0x3000);
}

TEST(EglDriver, NativeWindowShaderBufferAndReset) {
  if (!std::getenv("ELIXIR_ANGLE_DIR") && !std::getenv("ELIXIR_GLES_DIR") &&
      !elixir::graphics::HasProvider(elixir::graphics::Provider::Angle)) GTEST_SKIP();
  const auto start = GetTickCount64();
  auto display = E<void*(void*)>("eglGetDisplay")(nullptr);
  ASSERT_NE(display, nullptr);
  HWND hwnd = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 128, 128, nullptr, nullptr, nullptr, nullptr);
  ASSERT_TRUE(hwnd);
  auto window = CreateNativeWindow(hwnd, 128, 128);
  ASSERT_TRUE(window);
  for (int iteration = 0; iteration < 2; ++iteration) {
    int major, minor;
    ASSERT_TRUE(E<unsigned(void*, int*, int*)>("eglInitialize")(display, &major, &minor));
    const int attrs[] = {0x3033, 4, 0x3040, 0x40, 0x3024, 8, 0x3023, 8, 0x3022, 8, 0x3038};
    void* config = nullptr;
    int count = 0;
    ASSERT_TRUE(E<unsigned(void*, const int*, void**, int, int*)>("eglChooseConfig")(display, attrs, &config, 1, &count));
    ASSERT_EQ(count, 1);
    const int ctx[] = {0x3098, 3, 0x3038};
    void* context = E<void*(void*, void*, void*, const int*)>("eglCreateContext")(display, config, nullptr, ctx);
    ASSERT_NE(context, nullptr);
    const int back_buffer[] = {0x3086, 0x3084, 0x3038};
    void* surface = E<void*(void*, void*, void*, const int*)>("eglCreateWindowSurface")(
        display, config, window, iteration ? back_buffer : nullptr);
    ASSERT_NE(surface, nullptr) << E<int()>("eglGetError")();
    const auto current = E<unsigned(void*, void*, void*, void*)>("eglMakeCurrent");
    ASSERT_TRUE(current(display, surface, surface, context));
    std::printf("GL %s ready %llu ms\n", G<const char*(unsigned)>("glGetString")(0x1f01), GetTickCount64() - start);
    G<void(float, float, float, float)>("glClearColor")(0.25f, 0.5f, 0.75f, 1.0f);
    G<void(unsigned)>("glClear")(0x4000);
    std::array<unsigned char, 4> pixel{};
    G<void(int, int, int, int, unsigned, unsigned, void*)>("glReadPixels")(1, 1, 1, 1, 0x1908, 0x1401, pixel.data());
    EXPECT_NEAR(pixel[0], 64, 1);
    EXPECT_NEAR(pixel[1], 128, 1);
    EXPECT_NEAR(pixel[2], 191, 1);
    unsigned buffer = 0;
    G<void(int, unsigned*)>("glGenBuffers")(1, &buffer);
    G<void(unsigned, unsigned)>("glBindBuffer")(0x8892, buffer);
    G<void(unsigned, intptr_t, void*, unsigned)>("glBufferData")(0x8892, 256, nullptr, 0x88e8);
    auto mapped = G<void*(unsigned, intptr_t, intptr_t, unsigned)>("glMapBufferRange")(0x8892, 0, 256, 0xa);
    ASSERT_NE(mapped, nullptr);
    std::memset(mapped, 0x4e, 256);
    EXPECT_TRUE(G<unsigned char(unsigned)>("glUnmapBuffer")(0x8892));
    G<void(int, unsigned*)>("glDeleteBuffers")(1, &buffer);
    auto program = G<unsigned()>("glCreateProgram")();
    for (unsigned type : {0x8b31u, 0x8b30u}) {
      const auto shader = G<unsigned(unsigned)>("glCreateShader")(type);
      const char* source = type == 0x8b31 ? "#version 300 es\nvoid main(){gl_Position=vec4(1.0);}" :
          "#version 300 es\nprecision mediump float;out vec4 color;void main(){color=vec4(0.5);}";
      G<void(unsigned, int, const char**, const int*)>("glShaderSource")(shader, 1, &source, nullptr);
      G<void(unsigned)>("glCompileShader")(shader);
      G<void(unsigned, unsigned)>("glAttachShader")(program, shader);
      G<void(unsigned)>("glDeleteShader")(shader);
    }
    G<void(unsigned)>("glLinkProgram")(program);
    int linked = 0;
    G<void(unsigned, unsigned, int*)>("glGetProgramiv")(program, 0x8b82, &linked);
    EXPECT_TRUE(linked);
    G<void(unsigned)>("glDeleteProgram")(program);
    ASSERT_EQ(G<unsigned()>("glGetError")(), 0u);
    const auto interval = E<unsigned(void*, int)>("eglSwapInterval");
    const auto swap = E<unsigned(void*, void*)>("eglSwapBuffers");
    ASSERT_NE(interval, nullptr);
    ASSERT_TRUE(swap(display, surface));
    if (std::string_view(SelectedEglDriver()) == "angle-vulkan") {
      int minimum = -1;
      ASSERT_TRUE(E<unsigned(void*, void*, int, int*)>("eglGetConfigAttrib")(display, config, 0x303b, &minimum));
      EXPECT_EQ(minimum, 0);
      EXPECT_FALSE(interval(nullptr, 1));
      EXPECT_EQ(E<int()>("eglGetError")(), 0x3008);
      ASSERT_TRUE(interval(display, 1));
      ASSERT_TRUE(swap(display, surface));
      ASSERT_TRUE(current(display, nullptr, nullptr, nullptr));
      ASSERT_TRUE(current(display, surface, surface, context));
      ASSERT_TRUE(swap(display, surface));
      ASSERT_TRUE(interval(display, 0));
      ASSERT_TRUE(swap(display, surface));
      EXPECT_EQ(E<int()>("eglGetError")(), 0x3000);
    }
    ASSERT_TRUE(current(display, nullptr, nullptr, nullptr));
    EXPECT_TRUE(E<unsigned(void*, void*)>("eglDestroySurface")(display, surface));
    EXPECT_TRUE(E<unsigned(void*, void*)>("eglDestroyContext")(display, context));
    EXPECT_TRUE(E<unsigned(void*)>("eglTerminate")(display));
  }
  DestroyNativeWindow(window);
  DestroyWindow(hwnd);
}
}
