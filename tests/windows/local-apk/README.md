# Local APK regression tests

Run from an x64 Visual Studio Developer PowerShell session. Use an existing Release build of Elixir built with Ninja, Python 3, JDK 17, and an Android SDK with Build Tools, Android API 34 or newer and the NDK installed.

```powershell
.\run.ps1 -Source C:\src\Elixir -Build C:\build\Elixir -AndroidSdk C:\Android\Sdk
```

The script accepts `-NdkBin`, `-Jdk` and `-WorkRoot` to override the toolchain or temporary directory. It compiles the installer and download verification sources in a new test folder and links them against the existing build's static libraries. It prints the test folder path at startup.

The manifests and native library source come from Elixir's synthetic APK fixtures. The generator creates temporary signing keys and an isolated trust manifest. One key represents a pinned publisher and the other represents an unrecognized publisher. Neither represents Roblox. The test only verifies and extracts files in its own temporary directory. It never runs APK code, starts Roblox or accesses account data.

The suite checks explicit approval, x86_64 selection from multi-architecture packages, rejection of ARM-only packages, package identity, signature validity, certificate and file digests, changes between selection and installation, cancellation, asset recovery and preservation of the pinned installation. It also checks the normal download verification path without making a network request. Runtime isolation is outside the scope of this suite.
