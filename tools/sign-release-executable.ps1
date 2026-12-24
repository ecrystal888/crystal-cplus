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
try {
    if (-not $certificate.HasPrivateKey) {
        throw 'signing certificate does not contain a private key'
    }
    if ($AllowSelfSignedPreview) {
        $publicPath = (Resolve-Path -LiteralPath (
            Split-Path -Parent $SelfSignedPublicCertificatePath)).Path
        $publicCertificatePath =
            Join-Path $publicPath (Split-Path -Leaf $SelfSignedPublicCertificatePath)
        Export-Certificate -Cert $certificate -FilePath $publicCertificatePath -Type CERT | Out-Null
    }
    $signArguments = @(
        'sign',
        '/sha1', $certificate.Thumbprint,
        '/fd', 'SHA256'
    )
    if (-not $AllowSelfSignedPreview) {
        $signArguments += @('/tr', $TimestampServer, '/td', 'SHA256')
    }
    $signArguments += $exePath
    & $signTool.FullName @signArguments
    if ($LASTEXITCODE -ne 0) {
        throw "signtool failed with exit code $LASTEXITCODE"
    }
    $signature = Get-AuthenticodeSignature -LiteralPath $exePath
    if ($null -eq $signature.SignerCertificate -or
        $signature.SignerCertificate.Thumbprint -ne $certificate.Thumbprint) {
        throw 'Authenticode signer certificate does not match the signing certificate'
    }
    if ($AllowSelfSignedPreview) {
        $previewStatuses = @('Valid', 'NotTrusted', 'UnknownError')
        if ($previewStatuses -notcontains [string]$signature.Status) {
            throw "Self-signed preview signature verification failed: $($signature.Status)"
        }
        Write-Output "Preview signature verified; trust status: $($signature.Status)"
    }
    elseif ($signature.Status -ne 'Valid') {
        throw "Authenticode verification failed: $($signature.Status)"
    }
    Write-Output "Signed executable: $exePath"
    Write-Output "Signer thumbprint: $($certificate.Thumbprint)"
}
finally {
    Remove-Item -LiteralPath (
        "Cert:\CurrentUser\My\$($certificate.Thumbprint)") -Force -ErrorAction SilentlyContinue
}
