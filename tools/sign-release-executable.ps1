param(
    [Parameter(Mandatory = $true)]
    [string]$Executable,
    [Parameter(Mandatory = $true)]
    [string]$PfxPath,
    [string]$TimestampServer = 'http://timestamp.digicert.com',
    [switch]$AllowSelfSignedPreview,
    [string]$SelfSignedPublicCertificatePath
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$exePath = (Resolve-Path -LiteralPath $Executable).Path
$pfx = (Resolve-Path -LiteralPath $PfxPath).Path
if (-not (Test-Path -LiteralPath $exePath -PathType Leaf) -or
    -not (Test-Path -LiteralPath $pfx -PathType Leaf)) {
    throw 'Signing input file is missing'
}
if ($AllowSelfSignedPreview -ne
    (-not [string]::IsNullOrWhiteSpace($SelfSignedPublicCertificatePath))) {
    throw 'Self-signed preview requires both the preview switch and public certificate path'
}

$signTool = Get-Command signtool.exe -ErrorAction SilentlyContinue
if (-not $signTool) {
    $candidates = @(
        Get-ChildItem -Path 'C:\Program Files (x86)\Windows Kits\10\bin' -Recurse -Filter signtool.exe |
            Where-Object { $_.FullName -match '\\x64\\signtool\.exe$' } |
            Sort-Object FullName -Descending
    )
    if ($candidates.Count -eq 0) {
        throw 'signtool.exe was not found in the Windows SDK'
    }
    $signTool = $candidates[0]
}

Import-Module PKI
$securePassword = New-Object Security.SecureString
if (-not [string]::IsNullOrEmpty($env:CRYSTAL_SIGNING_PFX_PASSWORD)) {
    $securePassword = ConvertTo-SecureString $env:CRYSTAL_SIGNING_PFX_PASSWORD -AsPlainText -Force
}
$certificate = Import-PfxCertificate -FilePath $pfx -CertStoreLocation Cert:\CurrentUser\My -Password $securePassword
if (-not $certificate) {
    throw 'PFX import failed'
}
$trustedPreviewThumbprint = $null
try {
    if (-not $certificate.HasPrivateKey) {
        throw 'signing certificate does not contain a private key'
    }
    $hasCodeSigningUsage = $false
    foreach ($extension in $certificate.Extensions) {
        if ($extension.Oid.Value -eq '2.5.29.37') {
            $usageExtension =
                [Security.Cryptography.X509Certificates.X509EnhancedKeyUsageExtension]$extension
            foreach ($usage in $usageExtension.EnhancedKeyUsageList) {
                if ($usage.Value -eq '1.3.6.1.5.5.7.3.3') {
                    $hasCodeSigningUsage = $true
                    break
                }
            }
        }
    }
    if (-not $hasCodeSigningUsage) {
        throw 'signing certificate does not contain the Code Signing EKU 1.3.6.1.5.5.7.3.3'
    }
    if ($AllowSelfSignedPreview) {
        $publicPath = (Resolve-Path -LiteralPath (
            Split-Path -Parent $SelfSignedPublicCertificatePath)).Path
        $publicCertificatePath =
            Join-Path $publicPath (Split-Path -Leaf $SelfSignedPublicCertificatePath)
        Export-Certificate -Cert $certificate -FilePath $publicCertificatePath -Type CERT | Out-Null
        Import-Certificate -FilePath $publicCertificatePath -CertStoreLocation Cert:\CurrentUser\Root | Out-Null
        $trustedPreviewThumbprint = $certificate.Thumbprint
    }
    $signArguments = @(
        'sign',
        '/sha1', $certificate.Thumbprint,
        '/fd', 'SHA256',
        '/tr', $TimestampServer,
        '/td', 'SHA256',
        $exePath
    )
    & $signTool.FullName @signArguments
    if ($LASTEXITCODE -ne 0) {
        throw "signtool failed with exit code $LASTEXITCODE"
    }
    $signature = Get-AuthenticodeSignature -LiteralPath $exePath
    if ($signature.Status -ne 'Valid') {
        throw "Authenticode verification failed: $($signature.Status)"
    }
    Write-Output "Signed executable: $exePath"
    Write-Output "Signer thumbprint: $($certificate.Thumbprint)"
}
finally {
    if ($null -ne $trustedPreviewThumbprint) {
        Remove-Item -LiteralPath (
            "Cert:\CurrentUser\Root\$trustedPreviewThumbprint") -Force -ErrorAction SilentlyContinue
    }
    Remove-Item -LiteralPath (
        "Cert:\CurrentUser\My\$($certificate.Thumbprint)") -Force -ErrorAction SilentlyContinue
}
