$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
Set-StrictMode -Version Latest
Add-Type -AssemblyName System.IO.Compression
Add-Type -AssemblyName System.IO.Compression.FileSystem

$repositoryRoot = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$updater = Join-Path $PSScriptRoot 'update-component.ps1'
$manifest = Join-Path $repositoryRoot 'config\components.lock.json'
$tempRoot = (Resolve-Path -LiteralPath $env:TEMP).Path.TrimEnd('\')
$testRoot = Join-Path $tempRoot (
    'crystal-component-update-test-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $testRoot | Out-Null

function Invoke-Updater([string[]]$Arguments, [switch]$SuppressError) {
    if ($SuppressError) {
        $previousErrorAction = $ErrorActionPreference
        try {
            $ErrorActionPreference = 'Continue'
            & powershell.exe -NoProfile -ExecutionPolicy Bypass -File $updater @Arguments 2>$null | Out-Null
            return $LASTEXITCODE
        }
        finally {
            $ErrorActionPreference = $previousErrorAction
        }
    } else {
        & powershell.exe -NoProfile -ExecutionPolicy Bypass -File $updater @Arguments |
            Out-Host
    }
    return $LASTEXITCODE
}

function New-VersionEvidencePackage([string]$Path) {
    $stream = [IO.File]::Open(
        $Path,
        [IO.FileMode]::CreateNew,
        [IO.FileAccess]::ReadWrite,
        [IO.FileShare]::None)
    try {
        $zip = [IO.Compression.ZipArchive]::new(
            $stream,
            [IO.Compression.ZipArchiveMode]::Create,
            $false)
        try {
            $entry = $zip.CreateEntry('mingw64/version_info.txt')
            $writer = New-Object IO.StreamWriter(
                $entry.Open(),
                (New-Object Text.UTF8Encoding($false)))
            try {
                $lines = @(
                    'winlibs synthetic package',
                    '- GCC 99.0.0',
                    '- MinGW-w64 15.0.0 (linked with ucrt)',
                    '- GDB 19.1',
                    '- GNU Make 4.5'
                )
                $writer.Write(($lines -join [Environment]::NewLine))
            }
            finally {
                $writer.Dispose()
            }
        }
        finally {
            $zip.Dispose()
        }
    }
    finally {
        $stream.Dispose()
    }
}

try {
    $fakePackage = Join-Path $testRoot 'fake-ninja.zip'
    [IO.File]::WriteAllText(
        $fakePackage,
        'synthetic component update package',
        (New-Object Text.UTF8Encoding($false)))
    $fakeHash = (Get-FileHash -Algorithm SHA256 -LiteralPath $fakePackage).Hash.ToLowerInvariant()
    $candidateRoot = Join-Path $testRoot 'candidate'

    $prepareArguments = @(
        '-Name', 'ninja',
        '-Version', '1.13.2',
        '-OfficialSource', 'https://github.com/ninja-build/ninja/releases/tag/v1.13.2',
        '-PackageSource', 'https://github.com/ninja-build/ninja/releases/download/v1.13.2/ninja-win.zip',
        '-PackageSha256', $fakeHash,
        '-PackageFile', $fakePackage,
        '-AllowNonLatest',
        '-OutputRoot', $candidateRoot
    )
    if ((Invoke-Updater $prepareArguments) -ne 0) {
        throw 'Candidate preparation failed'
    }

    $candidateManifest = @(
        Get-ChildItem -LiteralPath $candidateRoot -Recurse -Filter 'components.lock.json'
    ) | Select-Object -First 1
    if (-not $candidateManifest) {
        throw 'Candidate manifest was not created'
    }
    $candidateData = Get-Content -Raw -Encoding UTF8 -LiteralPath $candidateManifest.FullName |
        ConvertFrom-Json
    $ninja = @($candidateData.components | Where-Object name -eq 'ninja') |
        Select-Object -First 1
    if ([string]$ninja.updateStatus -ne 'pending-validation') {
        throw 'Candidate component was not marked pending validation'
    }
    if ([string]$ninja.sha256 -ne $fakeHash) {
        throw 'Candidate SHA-256 does not match the verified package'
    }

    $activeCopy = Join-Path $testRoot 'components.lock.json'
    Copy-Item -LiteralPath $manifest -Destination $activeCopy
    $promoteArguments = @(
        '-Promote',
        '-CandidateManifest', $candidateManifest.FullName,
        '-Manifest', $activeCopy
    )
    if ((Invoke-Updater $promoteArguments) -ne 0) {
        throw 'Candidate promotion failed'
    }
    $promoted = Get-Content -Raw -Encoding UTF8 -LiteralPath $activeCopy | ConvertFrom-Json
    $promotedNinja = @($promoted.components | Where-Object name -eq 'ninja') |
        Select-Object -First 1
    if ($promotedNinja.PSObject.Properties.Name -contains 'updateStatus') {
        throw 'Pending marker survived promotion'
    }

    $mismatchRoot = Join-Path $testRoot 'mismatch'
    $mismatchArguments = @(
        '-Name', 'ninja',
        '-Version', '1.13.2',
        '-OfficialSource', 'https://github.com/ninja-build/ninja/releases/tag/v1.13.2',
        '-PackageSource', 'https://github.com/ninja-build/ninja/releases/download/v1.13.2/ninja-win.zip',
        '-PackageSha256', ('0' * 64),
        '-PackageFile', $fakePackage,
        '-AllowNonLatest',
        '-OutputRoot', $mismatchRoot
    )
    if ((Invoke-Updater $mismatchArguments -SuppressError) -eq 0) {
        throw 'SHA-256 mismatch was accepted'
    }

    $unapprovedHostArguments = @(
        '-Name', 'ninja',
        '-Version', '1.13.2',
        '-OfficialSource', 'https://github.com/ninja-build/ninja/releases/tag/v1.13.2',
        '-PackageSource', 'https://example.invalid/ninja-win.zip',
        '-PackageSha256', $fakeHash,
        '-PackageFile', $fakePackage,
        '-AllowNonLatest',
        '-OutputRoot', (Join-Path $testRoot 'unapproved-host')
    )
    if ((Invoke-Updater $unapprovedHostArguments -SuppressError) -eq 0) {
        throw 'An unapproved package host was accepted'
    }

    $oversizedPackage = Join-Path $testRoot 'oversized.zip'
    [IO.File]::WriteAllBytes($oversizedPackage, (New-Object byte[] 2048))
    $oversizedHash = (Get-FileHash -Algorithm SHA256 -LiteralPath $oversizedPackage).Hash.ToLowerInvariant()
    $oversizedArguments = @(
        '-Name', 'ninja',
        '-Version', '1.13.2',
        '-OfficialSource', 'https://github.com/ninja-build/ninja/releases/tag/v1.13.2',
        '-PackageSource', 'https://github.com/ninja-build/ninja/releases/download/v1.13.2/ninja-win.zip',
        '-PackageSha256', $oversizedHash,
        '-PackageFile', $oversizedPackage,
        '-AllowNonLatest',
        '-MaxDownloadBytes', '1024',
        '-OutputRoot', (Join-Path $testRoot 'oversized-output')
    )
    if ((Invoke-Updater $oversizedArguments -SuppressError) -eq 0) {
        throw 'A package over the configured size limit was accepted'
    }

    $unsupportedBundleArguments = @(
        '-Name', 'gdb',
        '-Version', '99.0',
        '-OfficialSource', 'https://sourceware.org/gdb/download/',
        '-BundledBy', 'gcc',
        '-OutputRoot', (Join-Path $testRoot 'unsupported-bundle')
    )
    if ((Invoke-Updater $unsupportedBundleArguments -SuppressError) -eq 0) {
        throw 'A bundled component version was accepted without parent evidence'
    }

    $bundlePackage = Join-Path $testRoot 'winlibs-99.0.0.zip'
    New-VersionEvidencePackage $bundlePackage
    $bundleHash = (Get-FileHash -Algorithm SHA256 -LiteralPath $bundlePackage).Hash.ToLowerInvariant()
    $bundleRoot = Join-Path $testRoot 'bundle-candidate'
    $bundleArguments = @(
        '-Name', 'gcc',
        '-Version', '99.0.0',
        '-OfficialSource', 'https://gcc.gnu.org/releases.html',
        '-PackageSource', 'https://example.test/winlibs-99.0.0.zip',
        '-PackageSha256', $bundleHash,
        '-PackageFile', $bundlePackage,
        '-IncludeBundled',
        '-AllowNonLatest',
        '-AllowCustomSource',
        '-OutputRoot', $bundleRoot
    )
    if ((Invoke-Updater $bundleArguments) -ne 0) {
        throw 'Verified parent package candidate preparation failed'
    }
    $bundleManifest = @(
        Get-ChildItem -LiteralPath $bundleRoot -Recurse -Filter 'components.lock.json'
    ) | Select-Object -First 1
    $bundleData = Get-Content -Raw -Encoding UTF8 -LiteralPath $bundleManifest.FullName |
        ConvertFrom-Json
    $expectedBundled = @{
        'mingw-w64' = '15.0.0'
        'gdb' = '19.1'
        'make' = '4.5'
    }
    foreach ($entry in $expectedBundled.GetEnumerator()) {
        $bundled = @($bundleData.components | Where-Object name -eq $entry.Key) |
            Select-Object -First 1
        if ([string]$bundled.version -ne $entry.Value -or
            [string]$bundled.updateStatus -ne 'pending-validation') {
            throw "Bundled version was not extracted from package evidence: $($entry.Key)"
        }
    }
    $bundleActiveCopy = Join-Path $testRoot 'bundle-active.json'
    Copy-Item -LiteralPath $manifest -Destination $bundleActiveCopy
    $bundlePromoteArguments = @(
        '-Promote',
        '-CandidateManifest', $bundleManifest.FullName,
        '-Manifest', $bundleActiveCopy
    )
    if ((Invoke-Updater $bundlePromoteArguments) -ne 0) {
        throw 'Verified parent package promotion failed'
    }
}
finally {
    if (Test-Path -LiteralPath $testRoot) {
        $resolved = (Resolve-Path -LiteralPath $testRoot).Path
        if ($resolved.StartsWith($tempRoot + '\', [StringComparison]::OrdinalIgnoreCase)) {
            Remove-Item -LiteralPath $resolved -Recurse -Force
        }
    }
}

Write-Output 'Component updater verification passed'
