param(
    [Parameter(Mandatory = $true)]
    [string]$Archive,
    [Parameter(Mandatory = $true)]
    [string]$ExpectedSourceCommit,
    [string]$ReleaseRecord = (Join-Path (Split-Path -Parent $Archive) 'SOURCE-RELEASE.json')
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
Add-Type -AssemblyName System.IO.Compression.FileSystem

$archivePath = (Resolve-Path -LiteralPath $Archive).Path
$checksumParts = (Get-Content -Raw -Encoding UTF8 -LiteralPath "$archivePath.sha256").Trim() -split '\s+', 2
$actualHash = (Get-FileHash -Algorithm SHA256 -LiteralPath $archivePath).Hash.ToLowerInvariant()
if ($checksumParts.Count -ne 2 -or $checksumParts[0].ToLowerInvariant() -ne $actualHash) {
    throw 'Source archive checksum verification failed'
}
$record = Get-Content -Raw -Encoding UTF8 -LiteralPath $ReleaseRecord | ConvertFrom-Json
if ([string]$record.sourceCommit -ne $ExpectedSourceCommit -or
    [string]$record.archiveSha256 -ne $actualHash) {
    throw 'Source release record does not match the archive or expected commit'
}

$zip = [IO.Compression.ZipFile]::OpenRead($archivePath)
try {
    $entries = [Collections.Generic.HashSet[string]]::new(
        [StringComparer]::OrdinalIgnoreCase)
    foreach ($entry in $zip.Entries) {
        $name = $entry.FullName.Replace('\', '/').TrimEnd('/')
        if ([string]::IsNullOrWhiteSpace($name) -or
            $name.StartsWith('/') -or
            $name -match '^[A-Za-z]:' -or
            $name.Contains(':') -or
            $name -match '(^|/)\.\.(/|$)') {
            throw "Unsafe source archive path: $($entry.FullName)"
        }
        if (-not $entries.Add($name)) {
            throw "Duplicate source archive entry: $($entry.FullName)"
        }
    }
}
finally {
    $zip.Dispose()
}

$tempRoot = (Resolve-Path -LiteralPath $env:TEMP).Path.TrimEnd('\')
$extractRoot = Join-Path $tempRoot (
    'crystal-source-verify-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $extractRoot | Out-Null
try {
    Expand-Archive -LiteralPath $archivePath -DestinationPath $extractRoot
    $top = @(Get-ChildItem -LiteralPath $extractRoot -Directory)
    if ($top.Count -ne 1) {
        throw 'Source archive must contain one top-level directory'
    }
    $required = @(
        'CMakeLists.txt',
        'LICENSE',
        'NOTICE',
        'README.md',
        'config/components.lock.json',
        'licenses/gcc-runtime/COPYING.RUNTIME',
        'licenses/mingw-w64/COPYING'
    )
    foreach ($relative in $required) {
        if (-not (Test-Path -LiteralPath (Join-Path $top[0].FullName $relative) -PathType Leaf)) {
            throw "Required source file is missing: $relative"
        }
    }
}
finally {
    if (Test-Path -LiteralPath $extractRoot) {
        $resolved = (Resolve-Path -LiteralPath $extractRoot).Path
        if ($resolved.StartsWith($tempRoot + '\', [StringComparison]::OrdinalIgnoreCase)) {
            Remove-Item -LiteralPath $resolved -Recurse -Force
        }
    }
}

Write-Output "Source release verification passed: $actualHash"
