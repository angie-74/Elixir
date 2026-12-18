<p align="center">
  <img src="assets/branding/elixir-logo.svg" alt="Elixir" width="360">
</p>

<p align="center">
  Roblox for Android on Windows, with a Tauri launcher.
</p>

## Install

Download `Elixir.exe` from the [latest release](https://github.com/angie-74/Elixir/releases/latest) and run it.
Run Elixir.exe to open Home. Choose **Install & play** to install Roblox. Run
`Elixir.exe --install` for the separate installer or to upgrade an existing installation.

Elixir needs 64-bit Windows 10 or 11 and the Microsoft Edge WebView2 Runtime. A GPU with native Vulkan support is recommended.

Leave **Settings → Graphics → Renderer** on **Automatic** to try Vulkan first. Elixir includes ANGLE for games with OpenGL ES support. Experimental Mesa Dozen uses Direct3D 12 and downloads the Microsoft shader validator once when selected. See [graphics setup](docs/rendering.md) for details.

Windows Task Manager lists the launcher as `Elixir.exe` and each Roblox game process as **Elixir Game Client** (`ElixirGameClient.exe`). The launcher extracts the matching client automatically. Keep using the single launcher download for updates.

Elixir runs the x86_64 Android client directly on x64 Windows. Use **Settings → Installation** to install Roblox or select a compatible APK. See [Android installation and storage](docs/android.md) for package requirements and folder locations.

## Desktop launcher

Home shows the selected game and a **Continue** row from Elixir history on this PC. Select a cover and press **Play**. **Library** lists your activity, play time and available servers.

**Charts** shows live categories including Top Trending, Up-and-Coming and Fun with Friends. Search for a game, select its cover to see the details, then press **Play**. Press **Ctrl+K** for local games, news and settings or choose **Search Roblox** to send a query to Roblox.

Open **Roblox profiles** at the top of Elixir and select a name. The checkmark shows which account **Play**, **Rejoin server**, **Open Roblox**, and **Friends** use for this launcher session. Check the @username if two names match. To add an account, select **Sign in with Roblox** or **Sign in with another account** and finish signing in inside Roblox.

To play on two accounts, reopen Elixir while Roblox is running, select a different saved profile, and press **Play**. Elixir opens another window for that account or uses its existing window. If you’re already playing in that window, you can choose **Join** or **Stay**. Public game links use the same selection. **Local profile** keeps pinned connections on this PC and uses the primary Roblox sign-in for play.

**Friends → Connections** shows the selected profile’s public connection count and a separate list of people pinned on this PC. Use **Find people** to look up a username or **Import** to pin user IDs or profile links. Open Roblox to see the full signed-in friends list, messages and requests. You can also browse public avatars, communities and Marketplace items in Elixir.

Use **Settings → Display** to change launcher animations or hide news on Home. Use **Settings → Installation** to manage Roblox versions. The **Fast Flags** page
includes presets, a searchable editor and JSON import. **Mods** manages local assets.

## Discord Rich Presence

1. Open the Discord desktop app and sign in.
2. In Elixir, open **Settings → Integrations → Discord** and enable **Rich Presence**. Enable **Show experience name** to share the title. Save and relaunch Roblox after changing these settings.
3. Join an experience in the primary Roblox window. Browsing and extra windows do not publish activity.
4. Check the status in **Integrations**. “Discord accepted your activity” means the desktop app acknowledged the update. “Discord accepted text-only activity” means the client retried without images and buttons.

If others still cannot see your activity, check **User Settings → Activity Privacy** in Discord, the individual game under **Registered Games**, and the server's activity privacy setting. See [Discord's activity sharing guide](https://support.discord.com/hc/en-us/articles/7931156448919-Activity-Sharing-on-Discord-FAQ). Elixir cannot change those permissions or check another person's view.

The optional Join button is available for known public servers. Private, reserved and unknown sessions never include a server join link. **Game presence** lets an experience supply custom text or images when the experience name is visible.

The Windows client uses a Rust implementation of the [Lachee Discord RPC client](https://github.com/Lachee/discord-rpc-csharp) and the [Discord IPC protocol](https://docs.discord.com/developers/topics/rpc). The transport uses local pipes and does not require a Discord account token.

## Game window

The launcher hides when the game draws its first frame and returns when you exit. The game window is called **Roblox** and loads its icon from the installed Android package. Extra windows are numbered **Roblox (2)**, **Roblox (3)** and so on. Elixir keeps its own launcher name and icon.

## Build

Elixir builds with Visual Studio 2022 Build Tools, CMake, Ninja, the Android NDK, Rust stable for MSVC, Cargo and Node.js 22.12 or later with npm. CMake stages the React frontend and Rust host in the build directory and embeds the Tauri app in the launcher.

```powershell
git clone --recursive https://github.com/angie-74/Elixir.git
cd Elixir
powershell -ExecutionPolicy Bypass -File tools\build.ps1 -Guest -Config Release
```

The program is `build\windows\Elixir.exe`.

## Credits

Elixir is built on [Mocktail](https://github.com/komaruworld/mocktail), and its launcher follows
[Fishstrap](https://github.com/fishstrap/fishstrap). The home screen takes layout inspiration from [Kuro Launcher](https://github.com/blasteur1916/kuro-launcher). The desktop uses [Phosphor Icons](https://github.com/phosphor-icons/core).

## License

Elixir is licensed under the [Apache License 2.0](LICENSE). Third-party code keeps its own licenses, listed in
[THIRD_PARTY_NOTICES.txt](THIRD_PARTY_NOTICES.txt).

Elixir is not affiliated with Roblox Corporation.
