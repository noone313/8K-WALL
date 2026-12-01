# LiveWallpaperMVP

A native Windows live wallpaper application written in C++17. It hosts wallpapers behind the desktop icons and supports multiple displays.

## Features

- Video wallpapers powered by Media Foundation.
- Local HTML wallpapers rendered with WebView2 and DirectComposition.
- Span, clone, and per-monitor display modes.
- Settings window, system tray controls, and optional Windows startup.

## Requirements

- Windows 10 or later (Windows 11 is the primary target).
- Visual Studio with the Desktop development with C++ workload.
- MSVC v145 and Windows SDK 10.0.26100.0.
- Microsoft Edge [WebView2 Runtime](https://developer.microsoft.com/microsoft-edge/webview2/) only for Web wallpapers. The WebView2 loader and C++ runtime are statically linked, so the executable does not need separate loader or Visual C++ runtime DLLs.

## Build

Open `LiveWallpaperMVP.sln`, select `Release` and `x64`, then build the solution. NuGet restores the pinned WebView2 SDK package.

To build from a Visual Studio Developer PowerShell:

```powershell
msbuild LiveWallpaperMVP.vcxproj /restore /p:Configuration=Release /p:Platform=x64
```

Build outputs, local settings, logs, and editor backups are not tracked in Git.

## Web wallpapers

In Settings, choose a local package folder containing `index.html`, enable **تشغيل خلفية الويب**, and save. The selected package is used on every display.

Web packages must be stored on a local fixed or removable drive. Keep assets inside the package and reference them with relative URLs. External navigation, network resources, pop-ups, downloads, and permissions are blocked; WebView2's default Chromium sandbox remains enabled.

## License

This project is distributed under the MIT License. See [LICENSE](./LICENSE).
