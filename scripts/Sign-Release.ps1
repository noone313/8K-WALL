[CmdletBinding()]
param(
    [Parameter(Mandatory = $false)]
    [string]$ExecutablePath,

    [Parameter(Mandatory = $false)]
    [string]$InstallerPath,

    [string]$PfxPath,

    [switch]$CreateTestCertificate,
    [switch]$CreateTestCertificateOnly,

    [Security.SecureString]$PfxPassword,

    [string]$TimestampUrl = 'http://timestamp.digicert.com'
)

$ErrorActionPreference = 'Stop'
$codeSigningEku = '1.3.6.1.5.5.7.3.3'
$repositoryRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$repositoryPrefix = $repositoryRoot.TrimEnd('\', '/') + [IO.Path]::DirectorySeparatorChar

if ($CreateTestCertificate -and -not [string]::IsNullOrWhiteSpace($PfxPath)) {
    throw 'Do not combine -CreateTestCertificate with -PfxPath. The test PFX is generated outside the repository.'
}
if ($CreateTestCertificateOnly -and $CreateTestCertificate) {
    throw 'Do not combine -CreateTestCertificateOnly with -CreateTestCertificate.'
}
if ($CreateTestCertificateOnly) {
    $CreateTestCertificate = $true
}
if (-not $CreateTestCertificate -and [string]::IsNullOrWhiteSpace($PfxPath)) {
    throw 'Specify -PfxPath for a CA-issued PFX, or use -CreateTestCertificate for local testing.'
}

if ($CreateTestCertificate) {
    $signingDirectory = Join-Path $env:LOCALAPPDATA 'LiveWallpaperMVP\signing'
    $PfxPath = Join-Path $signingDirectory (
        'LiveWallpaperMVP-Test-{0}.pfx' -f (Get-Date -Format 'yyyyMMdd-HHmmss')
    )
}

$PfxPath = [IO.Path]::GetFullPath($PfxPath)
if ($PfxPath.StartsWith($repositoryPrefix, [StringComparison]::OrdinalIgnoreCase)) {
    throw 'The PFX must be stored outside the repository.'
}

if (-not $PfxPassword) {
    $PfxPassword = Read-Host 'PFX password (used only for local export/import)' -AsSecureString
}
if ($PfxPassword.Length -eq 0) {
    throw 'The PFX password cannot be empty.'
}

New-Item -ItemType Directory -Force -Path (Split-Path -Parent $PfxPath) | Out-Null

$isTestCertificate = [bool]$CreateTestCertificate
if ($CreateTestCertificate) {
    $signingCertificate = New-SelfSignedCertificate `
        -Type CodeSigningCert `
        -Subject 'CN=LiveWallpaperMVP Local Test' `
        -CertStoreLocation 'Cert:\CurrentUser\My' `
        -KeyAlgorithm RSA `
        -KeyLength 3072 `
        -HashAlgorithm SHA256 `
        -KeyExportPolicy Exportable `
        -NotAfter (Get-Date).AddDays(30)

    try {
        Export-PfxCertificate `
            -Cert $signingCertificate `
            -FilePath $PfxPath `
            -Password $PfxPassword `
            -Force | Out-Null

        $publicCertificatePath = Join-Path (Split-Path -Parent $PfxPath) 'LiveWallpaperMVP-Test.cer'
        Export-Certificate `
            -Cert $signingCertificate `
            -FilePath $publicCertificatePath `
            -Type CERT `
            -Force | Out-Null
        Write-Output "Created a public test certificate outside the repository: $publicCertificatePath"

        $distCertificatePath = Join-Path $repositoryRoot 'dist\LiveWallpaperMVP-Test.cer'
        New-Item -ItemType Directory -Force -Path (Split-Path -Parent $distCertificatePath) | Out-Null
        Copy-Item -LiteralPath $publicCertificatePath -Destination $distCertificatePath -Force
        Write-Output "Prepared the test certificate for installer embedding: $distCertificatePath"
    }
    catch {
        Remove-Item -LiteralPath "Cert:\CurrentUser\My\$($signingCertificate.Thumbprint)" -Force -ErrorAction SilentlyContinue
        throw
    }

    Write-Output "Created a test-only PFX outside the repository: $PfxPath"
    Write-Warning 'This self-signed certificate is not trusted on other computers and is not suitable for public releases.'
}
else {
    if (-not (Test-Path -LiteralPath $PfxPath -PathType Leaf)) {
        throw "PFX file was not found: $PfxPath"
    }

    $importedCertificates = @(
        Import-PfxCertificate `
            -FilePath $PfxPath `
            -CertStoreLocation 'Cert:\CurrentUser\My' `
            -Password $PfxPassword `
            -Confirm:$false
    )

    $signingCertificates = @(
        foreach ($certificate in $importedCertificates) {
            $hasCodeSigningEku = $false
            foreach ($extension in $certificate.Extensions) {
                if ($extension -is [Security.Cryptography.X509Certificates.X509EnhancedKeyUsageExtension]) {
                    foreach ($usage in $extension.EnhancedKeyUsages) {
                        if ($usage.Value -eq $codeSigningEku) {
                            $hasCodeSigningEku = $true
                        }
                    }
                }
            }

            if ($certificate.HasPrivateKey -and $hasCodeSigningEku) {
                $certificate
            }
        }
    )

    if ($signingCertificates.Count -ne 1) {
        throw "Expected exactly one private Code Signing certificate in the PFX; found $($signingCertificates.Count)."
    }
    $signingCertificate = $signingCertificates[0]
}

$now = Get-Date
if ($now -lt $signingCertificate.NotBefore -or $now -gt $signingCertificate.NotAfter) {
    throw 'The signing certificate is not currently within its validity period.'
}

if ($CreateTestCertificateOnly) {
    Write-Output "Test certificate created with thumbprint: $($signingCertificate.Thumbprint)"
    return
}

$windowsKitsBin = Join-Path ${env:ProgramFiles(x86)} 'Windows Kits\10\bin'
$signTool = Get-ChildItem -Path $windowsKitsBin -Filter signtool.exe -Recurse |
    Where-Object { $_.DirectoryName -match '\\x64$' } |
    Sort-Object { [version]$_.Directory.Parent.Name } -Descending |
    Select-Object -First 1 -ExpandProperty FullName
if (-not $signTool) {
    throw 'SignTool was not found in the Windows SDK.'
}

$filesToSign = @(
    (Resolve-Path -LiteralPath $ExecutablePath).Path,
    (Resolve-Path -LiteralPath $InstallerPath).Path
)

foreach ($file in $filesToSign) {
    & $signTool sign /sha1 $signingCertificate.Thumbprint /s My /fd SHA256 /tr $TimestampUrl /td SHA256 $file
    if ($LASTEXITCODE -ne 0) {
        throw "SignTool failed to sign: $file (exit code $LASTEXITCODE)."
    }

    $previousErrorActionPreference = $ErrorActionPreference
    try {
        $ErrorActionPreference = 'Continue'
        $verificationOutput = @(& $signTool verify /pa /all /v $file 2>&1)
        $verifyExitCode = $LASTEXITCODE
    }
    finally {
        $ErrorActionPreference = $previousErrorActionPreference
    }
    $signature = Get-AuthenticodeSignature -FilePath $file
    $signerMatches = $signature.SignerCertificate -and
        $signature.SignerCertificate.Thumbprint -eq $signingCertificate.Thumbprint

    if (-not $signerMatches) {
        throw "The embedded signer does not match the selected certificate: $file"
    }

    $verificationText = $verificationOutput -join [Environment]::NewLine
    $expectedTestChainFailure = $isTestCertificate -and
        $verifyExitCode -ne 0 -and
        $signature.Status.ToString() -in @('NotTrusted', 'UnknownError') -and
        $signature.StatusMessage -match 'not trusted by the trust provider' -and
        $signature.TimeStamperCertificate -and
        $verificationText -match 'Timestamp Verified by:'

    if ($expectedTestChainFailure) {
        Write-Warning "The self-signed file signature and timestamp are present; Windows reports the publisher chain as untrusted, as expected: $file"
    }
    elseif ($verifyExitCode -ne 0 -or $signature.Status.ToString() -ne 'Valid') {
        throw "Signature verification failed for $file (status: $($signature.Status))."
    }
    else {
        Write-Output "Verified: $file"
    }
}
