// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#define FIXTURE_EXPORT __attribute__((visibility("default")))

FIXTURE_EXPORT int JNI_OnLoad(void* vm, void* reserved) {
  (void)vm;
  (void)reserved;
  return 0x00010006;
}

FIXTURE_EXPORT void Java_com_roblox_engine_jni_NativeGLInterface_nativeGameGlobalInit(void) {}
FIXTURE_EXPORT void Java_com_roblox_engine_jni_NativeGLInterface_nativeUpdateAdapterInit(void) {}
FIXTURE_EXPORT void Java_com_roblox_engine_jni_NativeGLInterface_nativeAppBridgeV2InitWithParams(void) {}
FIXTURE_EXPORT void Java_com_roblox_engine_jni_NativeGLInterface_nativeAppBridgeStartLuaAppDM(void) {}
FIXTURE_EXPORT void Java_com_roblox_engine_jni_NativeGLInterface_nativeAppBridgeV2StartAppWithParams(void) {}
FIXTURE_EXPORT void Java_com_roblox_engine_jni_NativeGLInterface_nativeAppBridgeV2UpdateSurfaceAppWithPlatformParams(void) {}
