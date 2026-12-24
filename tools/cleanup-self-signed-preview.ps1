$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$subject = 'CN=Crystal Cpp IDE Self Signed Preview'

function Remove-PreviewCertificates {
    param([Parameter(Mandatory = $true)][string]$StorePath)
    $removed = 0
    $certificates = @(
        Get-ChildItem -LiteralPath $StorePath -ErrorAction SilentlyContinue |
            Where-Object { $_.Subject -eq $subject }
    )
    foreach ($previewCertificate in $certificates) {
        Remove-Item -LiteralPath "$StorePath\$($previewCertificate.Thumbprint)" -Force -ErrorAction Stop
        $removed++
    }
    return $removed
}

$privateRemoved = Remove-PreviewCertificates -StorePath 'Cert:\CurrentUser\My'
$trustedRemaining = @(
    Get-ChildItem -LiteralPath 'Cert:\CurrentUser\Root' -ErrorAction SilentlyContinue |
        Where-Object { $_.Subject -eq $subject }
).Count
Write-Output "Removed $privateRemoved preview private certificate(s) from CurrentUser\My."
Write-Output "$trustedRemaining preview root certificate(s) remain in CurrentUser\Root and expire automatically."
