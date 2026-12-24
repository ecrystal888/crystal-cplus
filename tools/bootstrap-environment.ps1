param(
    [string]$InstallRoot = $(if ($env:CRYSTAL_ENV_ROOT) { $env:CRYSTAL_ENV_ROOT } else { 'O:\environment' }),
    [string]$DownloadRoot = $(if ($env:CRYSTAL_DOWNLOAD_ROOT) { $env:CRYSTAL_DOWNLOAD_ROOT } else { Join-Path $env:TEMP 'crystal-cpp-ide-downloads' }),
    [string]$Manifest = (Join-Path $PSScriptRoot '..\config\components.lock.json')
)

$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$manifestData = Get-Content -Raw -Encoding UTF8 -LiteralPath $Manifest | ConvertFrom-Json

function Get-Component([string]$Name) {
    $component = $manifestData.components | Where-Object name -eq $Name | Select-Object -First 1
    if (-not $component) {
        throw "Component is missing from manifest: $Name"
    }
    return $component
}

function Get-VerifiedArchive($Component) {
    New-Item -ItemType Directory -Force -Path $DownloadRoot | Out-Null
    $fileName = [IO.Path]::GetFileName(([Uri]$Component.packageSource).AbsolutePath)
    $archive = Join-Path $DownloadRoot $fileName
    if (-not (Test-Path -LiteralPath $archive)) {
        Write-Host "Downloading $($Component.name) $($Component.version)..."
        Invoke-WebRequest -UseBasicParsing -Uri $Component.packageSource -OutFile $archive
    }
    $actual = (Get-FileHash -Algorithm SHA256 -LiteralPath $archive).Hash.ToLowerInvariant()
    if ($actual -ne $Component.sha256.ToLowerInvariant()) {
        throw "SHA-256 mismatch for $fileName. Expected $($Component.sha256), got $actual"
    }
    return $archive
}

function Assert-BundledVersion(
    [string]$ComponentName,
    [string]$VersionFile,
    [string]$Pattern) {
    $component = Get-Component $ComponentName
    if (-not (Test-Path -LiteralPath $VersionFile -PathType Leaf)) {
        throw "Bundled version evidence is missing: $VersionFile"
    }
    $text = Get-Content -Raw -Encoding UTF8 -LiteralPath $VersionFile
    $match = [regex]::Match($text, $Pattern)
    if (-not $match.Success) {
        throw "Bundled version evidence does not contain $ComponentName"
    }
    $actual = $match.Groups[1].Value
    if ($actual -ne [string]$component.version) {
        throw "Unexpected bundled $ComponentName version: expected $($component.version), got $actual"
    }
}

New-Item -ItemType Directory -Force -Path $InstallRoot | Out-Null

$gcc = Get-Component 'gcc'
$gccOutput = Join-Path $InstallRoot 'mingw64\bin\g++.exe'
if (-not (Test-Path -LiteralPath $gccOutput)) {
    $archive = Get-VerifiedArchive $gcc
    Write-Host 'Extracting GCC/MinGW...'
    & tar.exe -xf $archive -C $InstallRoot
    if ($LASTEXITCODE -ne 0) {
        throw 'Failed to extract GCC/MinGW archive'
    }
}
$gccVersion = & $gccOutput --version | Select-Object -First 1
if ($gccVersion -notmatch [regex]::Escape($gcc.version)) {
    throw "Unexpected GCC version: $gccVersion"
}
$bundleVersionFile = Join-Path $InstallRoot 'mingw64\version_info.txt'
Assert-BundledVersion 'mingw-w64' $bundleVersionFile '- MinGW-w64\s+([0-9]+(?:\.[0-9]+)+)'
Assert-BundledVersion 'gdb' $bundleVersionFile '- GDB\s+([0-9]+(?:\.[0-9]+)+)'
Assert-BundledVersion 'make' $bundleVersionFile '- GNU Make\s+([0-9]+(?:\.[0-9]+)+)'

$cmake = Get-Component 'cmake'
$cmakeRoot = Join-Path $InstallRoot 'cmake'
$cmakeOutput = Join-Path $cmakeRoot 'bin\cmake.exe'
if (-not (Test-Path -LiteralPath $cmakeOutput)) {
    $archive = Get-VerifiedArchive $cmake
    Write-Host 'Extracting CMake...'
    & tar.exe -xf $archive -C $InstallRoot
    if ($LASTEXITCODE -ne 0) {
        throw 'Failed to extract CMake archive'
    }
    $extracted = Join-Path $InstallRoot ("cmake-$($cmake.version)-windows-x86_64")
    if (-not (Test-Path -LiteralPath $extracted)) {
        throw "Expected extracted CMake directory is missing: $extracted"
    }
    Move-Item -LiteralPath $extracted -Destination $cmakeRoot
}
$cmakeVersion = & $cmakeOutput --version | Select-Object -First 1
if ($cmakeVersion -notmatch [regex]::Escape($cmake.version)) {
    throw "Unexpected CMake version: $cmakeVersion"
}

$ninja = Get-Component 'ninja'
$ninjaRoot = Join-Path $InstallRoot 'ninja'
$ninjaOutput = Join-Path $ninjaRoot 'ninja.exe'
if (-not (Test-Path -LiteralPath $ninjaOutput)) {
    $archive = Get-VerifiedArchive $ninja
    New-Item -ItemType Directory -Force -Path $ninjaRoot | Out-Null
    Write-Host 'Extracting Ninja...'
    & tar.exe -xf $archive -C $ninjaRoot
    if ($LASTEXITCODE -ne 0) {
        throw 'Failed to extract Ninja archive'
    }
}
$ninjaVersion = & $ninjaOutput --version
if ($ninjaVersion -ne $ninja.version) {
    throw "Unexpected Ninja version: $ninjaVersion"
}

$gitVerifier = Join-Path $PSScriptRoot 'verify-git-version.ps1'
$resolvedManifest = (Resolve-Path -LiteralPath $Manifest).Path
& $gitVerifier -Manifest $resolvedManifest

Write-Host "Environment ready at $InstallRoot"
