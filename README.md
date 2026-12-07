<p align="center">
  <img src="assets/branding/elixir-logo.svg" alt="Elixir" width="360">
</p>

<p align="center">
  The Android and macOS versions of Roblox, running natively on Windows desktops.
</p>

## Install

Download `Elixir.exe` from the [latest release](https://github.com/angie-74/Elixir/releases/latest) and run it.
It installs itself, and Roblox is installed the first time you launch it.

Elixir needs 64-bit Windows 10 or 11 and a graphics card with Vulkan.

## Roblox's Mac client

In Installation, Platform can be set to macOS (Intel). Elixir then runs Roblox's Mac client in place of the
Android one. This is experimental. It downloads a separate engine, [Rosemary](https://github.com/microlift/rosemary)
(GPL-3.0), built for Elixir; the engine's source is published with each release as `elixir-mac-engine-source.zip`.

## Build

Elixir builds with Visual Studio 2022 Build Tools, CMake, Ninja and the Android NDK:

```powershell
git clone --recursive https://github.com/angie-74/Elixir.git
cd Elixir
powershell -ExecutionPolicy Bypass -File tools\build.ps1 -Guest -Config Release
```

The program is `build\windows\Elixir.exe`. Add `-Define ELIXIR_WITH_MAC=ON` to build with the Mac client's support.

## Credits

Elixir is built on [Mocktail](https://github.com/komaruworld/mocktail), and its launcher follows
[Fishstrap](https://github.com/fishstrap/fishstrap). The Credits and Licenses tabs in Elixir list everything else.

## License

Elixir is licensed under the [Apache License 2.0](LICENSE). Third-party code keeps its own licenses, listed in
[THIRD_PARTY_NOTICES.txt](THIRD_PARTY_NOTICES.txt). The engine for the Mac client is a separate program under the
GPL-3.0 and is not part of `Elixir.exe`.

Elixir is not affiliated with Roblox Corporation.
