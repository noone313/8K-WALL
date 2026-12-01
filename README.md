<div align="center">

# 🌌 LiveWallpaperMVP

### A lightweight native Windows app for animated desktop wallpapers

Bring your desktop to life with looping video or local web wallpapers, with support for multiple displays and Windows-friendly performance controls.

[![Windows](https://img.shields.io/badge/Windows-10%2B-0078D4?logo=windows&logoColor=white)](https://www.microsoft.com/windows)
[![C++17](https://img.shields.io/badge/C%2B%2B-17-00599C?logo=cplusplus&logoColor=white)](https://en.cppreference.com/w/cpp/17.html)
[![License: MIT](https://img.shields.io/badge/License-MIT-2ea44f.svg)](LICENSE)
[![Release workflow](https://github.com/noone313/8K-WALL/actions/workflows/signed-release.yml/badge.svg)](https://github.com/noone313/8K-WALL/actions/workflows/signed-release.yml)
[![Latest Release](https://img.shields.io/github/v/release/noone313/8K-WALL?display_name=tag)](https://github.com/noone313/8K-WALL/releases)

**Created by Baqer Ali**

[Download](https://github.com/noone313/8K-WALL/releases) · [Report a bug](https://github.com/noone313/8K-WALL/issues/new) · [Source code](https://github.com/noone313/8K-WALL)

</div>

---

## ✨ What it does

LiveWallpaperMVP is a native C++ desktop application that places an animated wallpaper behind the Windows desktop icons. It supports video playback, local HTML packages, and multi-monitor setups through a compact settings window and a system-tray menu.

## 🚀 Features

- 🎞️ **Video wallpapers** — play local MP4 or WMV files using Windows Media Foundation.
- 🌐 **Local web wallpapers** — render a local folder containing `index.html` with Microsoft Edge WebView2.
- 🖥️ **Multi-monitor layouts** — span one video across displays, clone it on each display, or choose separate videos per monitor.
- 🎛️ **Simple controls** — configure wallpapers, display layout, startup behavior, and performance options in the settings window.
- 🔋 **Performance-aware behavior** — optionally pause for full-screen apps or while on battery; reduce the target frame rate when idle.
- 🔁 **System tray and single instance** — access app controls from the notification area and avoid launching duplicate instances.
- 📐 **Modern display support** — per-monitor DPI awareness and Windows composition APIs.
- 📦 **Per-user installer** — installs under `%LOCALAPPDATA%\LiveWallpaperMVP`, avoiding administrator rights and keeping settings writable.

## 📥 Install

1. Open [GitHub Releases](https://github.com/noone313/8K-WALL/releases).
2. Download the latest `LiveWallpaperMVP-<version>-win-x64-setup.exe`.
3. Run the installer. It installs for the current Windows user.
4. Open the app's settings, choose a video or local web package, then apply your changes.

The installer checks for the **Microsoft Edge WebView2 Runtime** and offers to install Microsoft's official bootstrapper if it is missing. Internet access is needed for that installation. Web wallpapers need the Runtime; video wallpapers do not.

### ⚠️ Windows security notice

Windows SmartScreen may show a warning for new or self-signed publishers. Check that the installer came from this repository's Releases and inspect its digital signature. Do not disable SmartScreen or antivirus protection.

Self-signed certificates are for controlled testing only. Installing one into a trust store makes Windows trust that certificate for the current user; only install a certificate you created and control. Public releases should use a certificate issued by a trusted code-signing authority.

## 🧩 Web wallpaper packages

A web wallpaper is a local folder with an `index.html` entry point and its related assets:

```text
MyWallpaper/
├── index.html
├── styles.css
├── app.js
└── assets/
    └── background.webp
```

In Settings, select the folder itself—not the HTML file—and enable the web wallpaper mode. Keep package assets alongside `index.html` and refer to them using relative paths.

For safety, web packages are served from a local virtual host. External navigation, pop-up windows, downloads, and browser permission requests are blocked; WebView2's default Chromium sandbox remains enabled. Use local files and assets within the package.

## 🛠️ Build from source

### Requirements

- Windows 10 or later (x64 recommended).
- Visual Studio 2026 with **Desktop development with C++**.
- MSVC v145 and Windows SDK `10.0.26100.0`.
- NuGet access to restore the pinned WebView2 SDK package.
- Inno Setup 6 only if you want to compile the installer.

Open `LiveWallpaperMVP.sln`, select **Release | x64**, and build. From a Visual Studio Developer PowerShell:

```powershell
msbuild .\LiveWallpaperMVP.sln /restore /p:Configuration=Release /p:Platform=x64 /m
```

If `msbuild` is not on `PATH`, run it using the Visual Studio installation path. For example, locate it with `vswhere.exe`:

```powershell
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$msbuild = & $vswhere -latest -products '*' -requires Microsoft.Component.MSBuild `
    -find 'MSBuild\**\Bin\MSBuild.exe' | Select-Object -First 1
if (-not $msbuild) { throw 'MSBuild was not found. Install the Visual Studio C++ workload.' }
& $msbuild '.\LiveWallpaperMVP.sln' /restore /p:Configuration=Release /p:Platform=x64 /m
if ($LASTEXITCODE -ne 0) { throw "Build failed with exit code $LASTEXITCODE." }
```

The application binary is written to the project build output directory. Runtime settings and logs are created beside the running executable; the installer uses a writable per-user application directory.

## 🏗️ Project structure

| Path | Purpose |
| --- | --- |
| `main.cpp` | Win32 application entry point and frame/message loop |
| `MonitorManager.*` | Display enumeration, wallpaper orchestration, and multi-monitor modes |
| `WallpaperWindow.*` | Wallpaper windows and rendering coordination |
| `VideoEngine.*` | Video playback through Media Foundation |
| `WebWallpaperEngine.*` | WebView2 hosting and local web-package restrictions |
| `CompositionRenderer.*` | DirectComposition and graphics composition support |
| `Settings.*`, `SettingsWindow.*` | Persistent settings and native settings UI |
| `PerformanceManager.*` | Full-screen, battery, idle, and frame-rate policies |
| `StartupManager.*`, `TrayMenu.*` | Windows startup integration and tray actions |
| `installer/` | Inno Setup per-user installer |
| `scripts/` | Local signing helpers |
| `.github/workflows/` | Tagged Windows build, signing, verification, and release workflow |
| `third_party/nlohmann/` | Vendored JSON dependency |

## 🔏 Releases and code signing

Pushing a new tag in `vMAJOR.MINOR.PATCH` form starts the [signed Windows release workflow](.github/workflows/signed-release.yml). It builds Release x64, creates the installer, signs and verifies both executables, and publishes them to GitHub Releases.

Configure these **repository Actions secrets** at **Settings → Secrets and variables → Actions**:

- `WINDOWS_PFX_BASE64` — the PFX file encoded as one Base64 string.
- `WINDOWS_PFX_PASSWORD` — the PFX password.

The workflow writes the PFX only to the runner's temporary directory and removes it in an `always()` cleanup step. Never commit certificates, Base64 certificate data, or passwords. Restrict permission to create `v*` tags because release workflows use signing secrets.

For local test signing, use [`scripts/Sign-Release.ps1`](scripts/Sign-Release.ps1). The script can create a self-signed test certificate; it is not suitable for public trust or for eliminating SmartScreen warnings. Public distribution should use a trusted CA-issued Authenticode certificate.

## 🧰 Troubleshooting

| Issue | What to check |
| --- | --- |
| Web wallpaper does not start | Confirm WebView2 Runtime is installed and the selected local folder contains `index.html`. |
| Wallpaper appears on only one display | Review the display mode and per-monitor video assignments in Settings. |
| Build says `msbuild` is not recognized | Use Visual Studio Developer PowerShell or locate MSBuild with `vswhere.exe` as shown above. |
| Windows displays a publisher warning | Confirm the download source and signature. Self-signed test builds are not publicly trusted. |
| App fails during startup | Check `LiveWallpaperMVP.log` beside the executable and verify display/GPU drivers are up to date. |

## 🤝 Contributing

Bug reports and focused improvements are welcome. Please include your Windows version, display configuration, reproduction steps, and relevant log details. Remove personal paths or other sensitive information before posting logs.

## 📄 License

Released under the [MIT License](LICENSE).

---

<div align="center">
Made with care by <strong>Baqer Ali</strong> 💙
</div>
