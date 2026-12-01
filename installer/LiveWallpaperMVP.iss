#ifndef AppVersion
  #define AppVersion "1.0.0"
#endif

[Setup]
AppId={{A8C3E1D4-7B2F-4E91-9A1C-4D5F6E7A8B9C}
AppName=LiveWallpaperMVP
AppVersion={#AppVersion}
AppPublisherURL=https://github.com/noone313/8K-WALL
AppSupportURL=https://github.com/noone313/8K-WALL/issues
DefaultDirName={localappdata}\Programs\LiveWallpaperMVP
DefaultGroupName=LiveWallpaperMVP
DisableProgramGroupPage=yes
ArchitecturesAllowed=x64os
ArchitecturesInstallIn64BitMode=x64os
PrivilegesRequired=lowest
OutputDir=..\dist
OutputBaseFilename=LiveWallpaperMVP-{#AppVersion}-win-x64-setup
SetupIconFile=..\assets\LiveWallpaperMVP.ico
UninstallDisplayIcon={app}\LiveWallpaperMVP.exe
Compression=lzma2
SolidCompression=yes
WizardStyle=modern

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"
Name: "arabic"; MessagesFile: "compiler:Languages\Arabic.isl"

[Tasks]
Name: "desktopicon"; Description: "Create a desktop shortcut"; GroupDescription: "Additional shortcuts:"; Flags: unchecked

[Files]
Source: "..\dist\LiveWallpaperMVP.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\LICENSE"; DestDir: "{app}"; DestName: "LICENSE.txt"; Flags: ignoreversion
Source: "..\dist\MicrosoftEdgeWebView2Setup.exe"; DestDir: "{tmp}"; Check: not IsWebView2RuntimeInstalled

[Icons]
Name: "{autoprograms}\LiveWallpaperMVP"; Filename: "{app}\LiveWallpaperMVP.exe"
Name: "{autodesktop}\LiveWallpaperMVP"; Filename: "{app}\LiveWallpaperMVP.exe"; Tasks: desktopicon

[Code]
const
  WebView2RuntimeClientId = '{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}';

function HasRuntimeVersion(const RootKey: Integer; const SubKey: String): Boolean;
var
  Version: String;
begin
  Result :=
    RegQueryStringValue(RootKey, SubKey, 'pv', Version) and
    (Version <> '') and
    (Version <> '0.0.0.0');
end;

function IsWebView2RuntimeInstalled: Boolean;
begin
  Result :=
    HasRuntimeVersion(
      HKLM64,
      'SOFTWARE\WOW6432Node\Microsoft\EdgeUpdate\Clients\' + WebView2RuntimeClientId
    ) or
    HasRuntimeVersion(
      HKCU,
      'Software\Microsoft\EdgeUpdate\Clients\' + WebView2RuntimeClientId
    );
end;

procedure CurStepChanged(CurStep: TSetupStep);
var
  ResultCode: Integer;
begin
  if (CurStep = ssPostInstall) and not IsWebView2RuntimeInstalled then
  begin
    if not Exec(
      ExpandConstant('{tmp}\MicrosoftEdgeWebView2Setup.exe'),
      '/silent /install',
      '',
      SW_HIDE,
      ewWaitUntilTerminated,
      ResultCode
    ) or (ResultCode <> 0) or not IsWebView2RuntimeInstalled then
    begin
      MsgBox(
        'The WebView2 Runtime could not be installed. Video wallpapers will still work, but Web wallpapers require the Microsoft Edge WebView2 Runtime. Install it from https://developer.microsoft.com/microsoft-edge/webview2/.',
        mbInformation,
        MB_OK
      );
    end;
  end;
end;
