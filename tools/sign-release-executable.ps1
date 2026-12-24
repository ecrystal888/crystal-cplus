param(
    [Parameter(Mandatory = $true)]
    [string]$Executable,
    [Parameter(Mandatory = $true)]
    [string]$PfxPath,
    [string]$TimestampServer = 'http://timestamp.digicert.com'
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$exePath = (Resolve-Path -LiteralPath $Executable).Path
$pfx = (Resolve-Path -LiteralPath $PfxPath).Path
if (-not (Test-Path -LiteralPath $exePath -PathType Leaf) -or
    -not (Test-Path -LiteralPath $pfx -PathType Leaf)) {
    throw 'Signing input file is missing'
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
    $codeSigningUsage = @(
        $certificate.EnhancedKeyUsageList |
            Where-Object { $_.Value -eq '1.3.6.1.5.5.7.3.3' }
    )
    if ($codeSigningUsage.Count -eq 0) {
        throw 'signing certificate does not contain the Code Signing EKU 1.3.6.1.5.5.7.3.3'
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
    Remove-Item -LiteralPath (
        "Cert:\CurrentUser\My\$($certificate.Thumbprint)") -Force -ErrorAction SilentlyContinue
}
