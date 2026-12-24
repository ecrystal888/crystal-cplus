param(
    [Parameter(Mandatory = $true)]
    [string]$Archive,
    [switch]$RequireCleanSource
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

Add-Type -AssemblyName System.IO.Compression.FileSystem

$archivePath = (Resolve-Path -LiteralPath $Archive).Path
$checksumPath = "$archivePath.sha256"
if (-not (Test-Path -LiteralPath $checksumPath -PathType Leaf)) {
    throw "Package checksum file is missing: $checksumPath"
}

$checksumParts = (Get-Content -Raw -Encoding UTF8 -LiteralPath $checksumPath).Trim() -split '\s+', 2
if ($checksumParts.Count -ne 2) {
    throw "Package checksum file is malformed: $checksumPath"
}
$actualArchiveHash = (Get-FileHash -Algorithm SHA256 -LiteralPath $archivePath).Hash.ToLowerInvariant()
if ($actualArchiveHash -ne $checksumParts[0].ToLowerInvariant()) {
    throw "Package archive checksum does not match: $checksumPath"
}

$zip = [IO.Compression.ZipFile]::OpenRead($archivePath)
try {
    foreach ($entry in $zip.Entries) {
        $normalized = $entry.FullName.Replace('\', '/')
        if ($normalized.StartsWith('/') -or $normalized -match '(^|/)\.\.(/|$)') {
            throw "Package archive contains an unsafe path: $($entry.FullName)"
        }
    }
}
finally {
    $zip.Dispose()
}

$tempRoot = (Resolve-Path -LiteralPath $env:TEMP).Path.TrimEnd('\')
$extractRoot = Join-Path $tempRoot (
    'crystal-package-verify-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $extractRoot | Out-Null

try {
    Expand-Archive -LiteralPath $archivePath -DestinationPath $extractRoot
    $topDirectories = @(Get-ChildItem -LiteralPath $extractRoot -Directory)
    if ($topDirectories.Count -ne 1) {
        throw "Package archive must have exactly one top-level directory"
    }
    $packageRoot = $topDirectories[0].FullName

    $required = @(
        'bin/crystal-cpp-ide.exe',
        'LICENSE',
        'NOTICE',
        'README.md',
        'THIRD-PARTY-NOTICES.md',
        'licenses/nlohmann-json/LICENSE.MIT',
        'licenses/gcc-runtime/COPYING.RUNTIME',
        'SBOM.spdx.json',
        'LICENSE-INDEX.json',
        'LICENSE-INDEX.md'
    )
    foreach ($relative in $required) {
        $full = Join-Path $packageRoot $relative
        if (-not (Test-Path -LiteralPath $full -PathType Leaf)) {
            throw "Required package file is missing: $relative"
        }
    }

    $licenseIndex = Get-Content -Raw -Encoding UTF8 -LiteralPath (
        Join-Path $packageRoot 'LICENSE-INDEX.json') | ConvertFrom-Json
    if ($RequireCleanSource -and [bool]$licenseIndex.package.sourceTreeDirty) {
        throw "Public release package was built from a dirty source tree"
    }

    foreach ($entry in $licenseIndex.files) {
        $file = Join-Path $packageRoot ([string]$entry.path)
        if (-not (Test-Path -LiteralPath $file -PathType Leaf)) {
            throw "License-indexed file is missing: $($entry.path)"
        }
        $item = Get-Item -LiteralPath $file
        if ([long]$item.Length -ne [long]$entry.size) {
            throw "License-indexed file size changed: $($entry.path)"
        }
        $hash = (Get-FileHash -Algorithm SHA256 -LiteralPath $file).Hash.ToLowerInvariant()
        if ($hash -ne ([string]$entry.sha256).ToLowerInvariant()) {
            throw "License-indexed file hash changed: $($entry.path)"
        }
    }

    $sbom = Get-Content -Raw -Encoding UTF8 -LiteralPath (
        Join-Path $packageRoot 'SBOM.spdx.json') | ConvertFrom-Json
    if ($sbom.spdxVersion -ne 'SPDX-2.3' -or $sbom.SPDXID -ne 'SPDXRef-DOCUMENT') {
        throw "SBOM header is invalid"
    }
    if (@($sbom.files).Count -ne @($licenseIndex.files).Count) {
        throw "SBOM and license index file counts differ"
    }
    foreach ($entry in $sbom.files) {
        $relative = ([string]$entry.fileName).TrimStart('.', '/')
        $file = Join-Path $packageRoot $relative
        if (-not (Test-Path -LiteralPath $file -PathType Leaf)) {
            throw "SBOM file is missing: $relative"
        }
        $hash = (Get-FileHash -Algorithm SHA256 -LiteralPath $file).Hash.ToLowerInvariant()
        if (@($entry.checksums).Count -ne 1 -or
            $entry.checksums[0].algorithm -ne 'SHA256' -or
            $hash -ne ([string]$entry.checksums[0].checksumValue).ToLowerInvariant()) {
            throw "SBOM checksum is invalid: $relative"
        }
    }

    $exe = Join-Path $packageRoot 'bin/crystal-cpp-ide.exe'
    $versionOutput = & $exe --version
    if ($LASTEXITCODE -ne 0 -or -not ($versionOutput -match '^crystal-cpp-ide ')) {
        throw "Packaged executable version smoke test failed"
    }
}
finally {
    $resolvedExtract = (Resolve-Path -LiteralPath $extractRoot -ErrorAction SilentlyContinue).Path
    if ($resolvedExtract -and
        $resolvedExtract.StartsWith($tempRoot + '\', [StringComparison]::OrdinalIgnoreCase)) {
        Remove-Item -LiteralPath $resolvedExtract -Recurse -Force
    }
}

Write-Output "Package verification passed: $archivePath"
