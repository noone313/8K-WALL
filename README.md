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
- Microsoft Edge [WebView2 Runtime](https://developer.microsoft.com/microsoft-edge/webview2/) for Web wallpapers. The installer deploys its official bootstrapper and installs the Runtime if it is missing; internet access is needed for that installation. The WebView2 loader and C++ runtime are statically linked into the app.

## Build

Open `LiveWallpaperMVP.sln`, select `Release` and `x64`, then build the solution. NuGet restores the pinned WebView2 SDK package.

To build from a Visual Studio Developer PowerShell:

```powershell
msbuild LiveWallpaperMVP.vcxproj /restore /p:Configuration=Release /p:Platform=x64
```

Build outputs, local settings, logs, and editor backups are not tracked in Git.

## Signed releases

The Inno Setup installer is a per-user setup EXE (not MSI), installed at `{localappdata}\LiveWallpaperMVP` so the app can write `settings.json` beside itself. It installs the Microsoft WebView2 Runtime if missing; this requires internet access. See [installer/LiveWallpaperMVP.iss](./installer/LiveWallpaperMVP.iss).

For local signing, use [scripts/Sign-Release.ps1](./scripts/Sign-Release.ps1). To create a test-only self-signed PFX and sign both the app and an already-built installer:

```powershell
.\scripts\Sign-Release.ps1 `
    -ExecutablePath .\dist\LiveWallpaperMVP.exe `
    -InstallerPath .\dist\LiveWallpaperMVP-1.0.3-win-x64-setup.exe `
    -CreateTestCertificate
```

The script prompts for a PFX password and stores the test PFX under Local AppData, outside the repository. Self-signed certificates are not trusted on other computers; Windows may report `NotTrusted` or `UnknownError` for the untrusted chain, which the script distinguishes from a missing or invalid signature. Only use the test installer with a certificate you generated and control; installing a self-signed certificate explicitly trusts that publisher for the current Windows user and is not appropriate for public releases.

For public releases, obtain an Authenticode code-signing certificate from a trusted CA. The CA verifies the publisher identity. A PFX must contain the private key and be exportable for this workflow; if the CA uses a hardware token or cloud-only key, use its signing integration instead. To sign locally with a CA-issued PFX:

```powershell
.\scripts\Sign-Release.ps1 `
    -ExecutablePath .\dist\LiveWallpaperMVP.exe `
    -InstallerPath .\dist\LiveWallpaperMVP-1.0.3-win-x64-setup.exe `
    -PfxPath C:\secure\publisher.pfx
```

The script prompts for the PFX password, imports the certificate into the current user's Personal (`CurrentUser\My`) store, signs with SHA-256 and a timestamp, then runs `signtool verify /pa /all /v` and `Get-AuthenticodeSignature` on both files. A trusted signature should report `Valid`. Never put the PFX or password in the repository. For isolated self-signed tests only, export the public `.cer` and import it into the test machine's user stores:

```powershell
Import-Certificate -FilePath .\LiveWallpaperMVP-test.cer -CertStoreLocation Cert:\CurrentUser\Root
Import-Certificate -FilePath .\LiveWallpaperMVP-test.cer -CertStoreLocation Cert:\CurrentUser\TrustedPublisher
```

Remove it from both stores after testing. Never trust an unknown certificate or disable SmartScreen/antivirus. Trusted CA chains are normally installed automatically.

For an automatically installed test certificate, the local signing script creates `LiveWallpaperMVP-Test.cer` beside the PFX and outside the repository. The test installer includes that public certificate only when the GitHub workflow is signing with a self-signed PFX; it adds the certificate to the current user's `Root` and `TrustedPublisher` stores during installation. This trust is test-only and must not be used with an unknown or production publisher.

The workflow at [.github/workflows/signed-release.yml](./.github/workflows/signed-release.yml) builds `Release|x64`, signs and verifies both executables, and publishes them when a new `vMAJOR.MINOR.PATCH` tag is pushed. Before tagging, add these repository Actions secrets under **Settings → Secrets and variables → Actions**:

- `WINDOWS_PFX_BASE64`: base64 contents of the trusted CA-issued PFX.
- `WINDOWS_PFX_PASSWORD`: password for that PFX.

Encode the PFX locally and paste it directly into the secret field; do not save the base64 value in the repository:

```powershell
$pfxBase64 = [Convert]::ToBase64String([IO.File]::ReadAllBytes("C:\secure\publisher.pfx"))
Set-Clipboard -Value $pfxBase64
Remove-Variable pfxBase64
```

Clear the clipboard after pasting. The workflow extracts the PFX to the runner's temporary directory and deletes it in an `always()` cleanup step. It uses `http://timestamp.digicert.com` by default; set the Actions variable `SIGNING_TIMESTAMP_URL` if your CA specifies another RFC 3161 timestamp service. Restrict who can push `v*` tags because those runs use the signing secrets.

After adding the secrets, create a new tag (do not reuse an existing release tag), for example `v1.0.3`, to start the build and publish the signed EXE and installer. Windows SmartScreen may still warn about a new publisher or a file with little reputation. Check the displayed publisher and the **Digital Signatures** tab; do not disable protection.

## Web wallpapers

In Settings, choose a local package folder containing `index.html`, enable **تشغيل خلفية الويب**, and save. The selected package is used on every display.

Web packages must be stored on a local fixed or removable drive. Keep assets inside the package and reference them with relative URLs. External navigation, network resources, pop-ups, downloads, and permissions are blocked; WebView2's default Chromium sandbox remains enabled.

## License

This project is distributed under the MIT License. See [LICENSE](./LICENSE).
