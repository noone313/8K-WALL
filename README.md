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

The repository includes an Inno Setup installer and a GitHub Actions workflow at `.github/workflows/signed-release.yml`. The installer is a per-user setup EXE (not an MSI), uses a writable location under Local AppData because settings are stored beside the app, and installs the WebView2 Runtime when needed. The workflow builds both the portable EXE and setup EXE, signs and verifies both, then publishes them as assets for a new `vMAJOR.MINOR.PATCH` tag.

Before creating a release tag, add these repository Actions secrets under **Settings → Secrets and variables → Actions**:

- `WINDOWS_CODESIGN_PFX_BASE64`: base64 contents of the PFX issued by your trusted code-signing provider.
- `WINDOWS_CODESIGN_PFX_PASSWORD`: password for that PFX.

For public releases, obtain an Authenticode code-signing certificate from a trusted CA. The CA validates the publisher identity; a self-signed certificate is only for local testing. The PFX must contain the signing private key and be exportable for this workflow. If the CA provides a hardware token or cloud-only key instead, use that provider's signing integration rather than exporting or copying its private key.

Encode the PFX locally and copy the result directly into the secret field; do not save the base64 output in the repository:

```powershell
$pfxBase64 = [Convert]::ToBase64String([IO.File]::ReadAllBytes("C:\secure\publisher.pfx"))
Set-Clipboard -Value $pfxBase64
Remove-Variable pfxBase64
```

Clear the clipboard after pasting the value into GitHub Secrets.

The workflow uses `http://timestamp.digicert.com` by default. If your certificate provider specifies another RFC 3161 timestamp service, add a repository Actions variable named `SIGNING_TIMESTAMP_URL`. The PFX is written only to the runner's temporary directory and removed after signing. The workflow runs only for version tags; restrict who may create `v*` tags, since that workflow can use the signing secrets.

For local testing only, create a self-signed certificate in the current user's certificate store:

```powershell
$testCert = New-SelfSignedCertificate `
    -Type CodeSigningCert `
    -Subject "CN=LiveWallpaperMVP Test" `
    -CertStoreLocation Cert:\CurrentUser\My `
    -KeyAlgorithm RSA `
    -KeyLength 3072 `
    -HashAlgorithm SHA256 `
    -NotAfter (Get-Date).AddDays(30)

signtool sign /sha1 $testCert.Thumbprint /s My /fd SHA256 .\dist\LiveWallpaperMVP.exe
Get-AuthenticodeSignature .\dist\LiveWallpaperMVP.exe |
    Format-List Status, StatusMessage, SignerCertificate
```

A self-signed signature is not trusted on other computers; `NotTrusted` is expected unless you explicitly trust that test certificate on an isolated test machine. Do not distribute a self-signed certificate as a way to bypass Windows warnings.

If you need to test Windows trust behavior, export only the public certificate and trust it on a disposable test machine:

```powershell
Export-Certificate -Cert $testCert -FilePath .\dist\LiveWallpaperMVP-test.cer
Import-Certificate -FilePath .\dist\LiveWallpaperMVP-test.cer `
    -CertStoreLocation Cert:\CurrentUser\Root
Import-Certificate -FilePath .\dist\LiveWallpaperMVP-test.cer `
    -CertStoreLocation Cert:\CurrentUser\TrustedPublisher
```

Remove that test certificate from both stores after testing. Never import an unknown publisher's certificate or install a test root certificate on a general-purpose computer.

For a CA-issued certificate, install the PFX on the signing computer in the Personal (`CurrentUser\My`) store if signing from the certificate store. Do not put the private PFX in Trusted Root or send it to users. CA-issued roots and intermediates are normally trusted automatically; if a CA-provided intermediate is genuinely missing, verify it with the CA and install only that public intermediate in the Intermediate Certification Authorities store.

For a trusted PFX, sign files locally with SignTool and a timestamp. Enter the PFX password at the hidden prompt rather than putting it in the command or shell history:

```powershell
$signTool = Get-ChildItem "${env:ProgramFiles(x86)}\Windows Kits\10\bin\*\x64\signtool.exe" |
    Sort-Object { [version]$_.Directory.Parent.Name } -Descending |
    Select-Object -First 1 -ExpandProperty FullName

$securePassword = Read-Host "PFX password" -AsSecureString
$passwordPointer = [Runtime.InteropServices.Marshal]::SecureStringToBSTR($securePassword)
try {
    $env:CODE_SIGNING_PFX_PASSWORD =
        [Runtime.InteropServices.Marshal]::PtrToStringBSTR($passwordPointer)
    $files = @(
        ".\dist\LiveWallpaperMVP.exe",
        ".\dist\LiveWallpaperMVP-1.0.2-win-x64-setup.exe"
    )
    foreach ($file in $files) {
        & $signTool sign /f .\publisher.pfx /p $env:CODE_SIGNING_PFX_PASSWORD /fd SHA256 `
            /tr http://timestamp.digicert.com /td SHA256 $file
        if ($LASTEXITCODE -ne 0) { throw "Signing failed: $file" }
        & $signTool verify /pa /all /v $file
        if ($LASTEXITCODE -ne 0) { throw "Signature verification failed: $file" }
        Get-AuthenticodeSignature $file |
            Format-List Status, StatusMessage, SignerCertificate, TimeStamperCertificate
    }
}
finally {
    Remove-Item Env:\CODE_SIGNING_PFX_PASSWORD -ErrorAction SilentlyContinue
    [Runtime.InteropServices.Marshal]::ZeroFreeBSTR($passwordPointer)
}
```

Never put the real PFX password in a script, command history, or repository file. For a trusted certificate, `Get-AuthenticodeSignature` should report `Valid`, and `signtool verify` should exit successfully. The workflow performs these checks for both the app and installer before publishing. After the changes are pushed and both Actions secrets are configured, create a new tag (do not reuse an existing release tag):

```powershell
git push origin develop
git tag v1.0.2
git push origin v1.0.2
```

The workflow builds, signs, verifies, and publishes both files to the GitHub Release for that tag. If the CA-issued PFX is too large for GitHub's secret-size limit or the key is non-exportable, use the CA's cloud/HSM signing integration instead of committing or splitting the key.

Windows SmartScreen may still show a warning for a new publisher or a file with little reputation. Check the displayed publisher and the **Digital Signatures** tab in file Properties; do not disable SmartScreen or antivirus. A trusted CA-issued certificate normally chains to a Windows-trusted root automatically. Only install a certificate manually when you have independently verified its publisher and thumbprint; never trust an unknown certificate to suppress a warning.

## Web wallpapers

In Settings, choose a local package folder containing `index.html`, enable **تشغيل خلفية الويب**, and save. The selected package is used on every display.

Web packages must be stored on a local fixed or removable drive. Keep assets inside the package and reference them with relative URLs. External navigation, network resources, pop-ups, downloads, and permissions are blocked; WebView2's default Chromium sandbox remains enabled.

## License

This project is distributed under the MIT License. See [LICENSE](./LICENSE).
