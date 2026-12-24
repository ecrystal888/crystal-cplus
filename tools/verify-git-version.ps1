param(
    [string]$Manifest = (Join-Path $PSScriptRoot '..\config\components.lock.json'),
    [string]$GitExecutable
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

if ([string]::IsNullOrWhiteSpace($GitExecutable)) {
    if (-not [string]::IsNullOrWhiteSpace($env:CRYSTAL_GIT_ROOT)) {
        $candidate = Join-Path $env:CRYSTAL_GIT_ROOT 'cmd\git.exe'
        if (Test-Path -LiteralPath $candidate -PathType Leaf) {
            $GitExecutable = $candidate
        }
    }
    if ([string]::IsNullOrWhiteSpace($GitExecutable)) {
        $git = Get-Command git.exe -ErrorAction SilentlyContinue
        if ($git) {
            $GitExecutable = $git.Source
        }
    }
}
if ([string]::IsNullOrWhiteSpace($GitExecutable) -or
    -not (Test-Path -LiteralPath $GitExecutable -PathType Leaf)) {
    throw 'Git executable was not found; install the manifest-locked Git for Windows version'
}

$manifestData = Get-Content -Raw -Encoding UTF8 -LiteralPath (
    (Resolve-Path -LiteralPath $Manifest).Path) | ConvertFrom-Json
$expected = @($manifestData.components | Where-Object name -eq 'git-for-windows') |
    Select-Object -First 1
if (-not $expected) {
    throw 'git-for-windows is missing from the component manifest'
}

$versionText = (& $GitExecutable --version | Out-String).Trim()
if ($LASTEXITCODE -ne 0) {
    throw "Cannot query Git version: $GitExecutable"
}
$match = [regex]::Match(
    $versionText,
    '^git version ([0-9]+\.[0-9]+\.[0-9]+\.windows\.[0-9]+)$')
if (-not $match.Success) {
    throw "Unexpected Git version output: $versionText"
}
$actual = $match.Groups[1].Value
if ($actual -ne [string]$expected.version) {
    throw "Unexpected Git version: expected $($expected.version), got $actual"
}

Write-Output "Locked Git verified: $actual"
