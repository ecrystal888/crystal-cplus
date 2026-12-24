param(
    [Parameter(Mandatory = $true)]
    [string]$Archive,
    [switch]$RequireCleanSource,
    [string]$ExpectedSourceCommit
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

Add-Type -AssemblyName System.IO.Compression.FileSystem

function ConvertTo-SafeRelativePath([string]$Value) {
    if ([string]::IsNullOrWhiteSpace($Value) -or $Value.IndexOf([char]0) -ge 0) {
        throw "Package contains an empty or NUL path: $Value"
    }
    $normalized = $Value.Replace('\', '/')
    if ($normalized.StartsWith('/') -or
        $normalized -match '^[A-Za-z]:' -or
        $normalized.Contains(':')) {
        throw "Package contains an absolute or drive-qualified path: $Value"
    }
    $segments = @($normalized.Split('/'))
    foreach ($segment in $segments) {
        if ([string]::IsNullOrEmpty($segment) -or
            $segment -eq '.' -or
            $segment -eq '..' -or
            $segment.EndsWith('.') -or
            $segment.EndsWith(' ')) {
            throw "Package contains an unsafe path segment: $Value"
        }
    }
    return ($segments -join '/')
}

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
    $archiveEntries = [Collections.Generic.HashSet[string]]::new(
        [StringComparer]::OrdinalIgnoreCase)
    foreach ($entry in $zip.Entries) {
        $normalized = $entry.FullName.Replace('\', '/')
        if ($normalized.EndsWith('/')) {
            $normalized = $normalized.TrimEnd('/')
        }
        $safe = ConvertTo-SafeRelativePath $normalized
        if (-not $archiveEntries.Add($safe)) {
            throw "Package archive contains a duplicate entry: $($entry.FullName)"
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
        'docs/component-updates.md',
        'docs/development.md',
        'config/components.lock.json',
        'tools/bootstrap-environment.ps1',
        'tools/check-components.ps1',
        'tools/update-component.ps1',
        'tools/verify-git-version.ps1',
        'licenses/nlohmann-json/LICENSE.MIT',
        'licenses/gcc-runtime/COPYING.RUNTIME',
        'licenses/mingw-w64/COPYING',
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
    if (-not [string]::IsNullOrWhiteSpace($ExpectedSourceCommit)) {
        if ([string]$licenseIndex.package.sourceCommit -ne $ExpectedSourceCommit) {
            throw "Package source commit does not match the expected commit"
        }
        if ([bool]$licenseIndex.package.sourceTreeDirty) {
            throw "Expected-source verification requires a clean source tree"
        }
    }

    $indexedFiles = [Collections.Generic.HashSet[string]]::new(
        [StringComparer]::OrdinalIgnoreCase)
    foreach ($entry in $licenseIndex.files) {
        $relative = ConvertTo-SafeRelativePath ([string]$entry.path)
        if (-not $indexedFiles.Add($relative)) {
            throw "License index contains a duplicate path: $relative"
        }
    }
    $generatedMetadataFiles = @(
        'LICENSE-INDEX.json',
        'LICENSE-INDEX.md',
        'SBOM.spdx.json'
    )
    foreach ($generated in $generatedMetadataFiles) {
        if ($indexedFiles.Contains($generated)) {
            throw "License index must not index generated metadata: $generated"
        }
    }
    $actualFiles = [Collections.Generic.HashSet[string]]::new(
        [StringComparer]::OrdinalIgnoreCase)
    foreach ($file in (Get-ChildItem -LiteralPath $packageRoot -Recurse -File)) {
        $relative = $file.FullName.Substring($packageRoot.Length).TrimStart('\', '/')
        $relative = ConvertTo-SafeRelativePath $relative
        if (-not $actualFiles.Add($relative)) {
            throw "Extracted package contains a duplicate path: $relative"
        }
    }
    $expectedFiles = [Collections.Generic.HashSet[string]]::new(
        $indexedFiles,
        [StringComparer]::OrdinalIgnoreCase)
    foreach ($generated in $generatedMetadataFiles) {
        if (-not $expectedFiles.Add($generated)) {
            throw "Generated metadata path is duplicated: $generated"
        }
    }
    if (-not $expectedFiles.SetEquals($actualFiles)) {
        $unexpected = @($actualFiles | Where-Object { -not $expectedFiles.Contains($_) })
        $missing = @($expectedFiles | Where-Object { -not $actualFiles.Contains($_) })
        throw ("Package file set differs from LICENSE-INDEX.json. " +
            "Unexpected: $($unexpected -join ', '); missing: $($missing -join ', ')")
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
    $sbomFiles = [Collections.Generic.HashSet[string]]::new(
        [StringComparer]::OrdinalIgnoreCase)
    foreach ($entry in $sbom.files) {
        $fileName = [string]$entry.fileName
        if (-not $fileName.StartsWith('./')) {
            throw "SBOM file name is not relative to the package: $fileName"
        }
        $relative = ConvertTo-SafeRelativePath $fileName.Substring(2)
        if (-not $sbomFiles.Add($relative)) {
            throw "SBOM contains a duplicate path: $relative"
        }
    }
    if (-not $sbomFiles.SetEquals($indexedFiles)) {
        throw "SBOM and license index file sets differ"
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
