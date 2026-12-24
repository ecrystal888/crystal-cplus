param(
    [Parameter(Mandatory = $true)]
    [string]$Archive,
    [Parameter(Mandatory = $true)]
    [string]$ExpectedSourceCommit
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
Add-Type -AssemblyName System.IO.Compression.FileSystem

$verifier = Join-Path $PSScriptRoot 'verify-release-package.ps1'
$tempRoot = (Resolve-Path -LiteralPath $env:TEMP).Path.TrimEnd('\')
$testRoot = Join-Path $tempRoot (
    'crystal-package-verifier-test-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $testRoot | Out-Null

function Update-Checksum([string]$PackagePath) {
    $checksum = (Get-FileHash -Algorithm SHA256 -LiteralPath $PackagePath).Hash.ToLowerInvariant()
    [IO.File]::WriteAllText(
        "$PackagePath.sha256",
        "$checksum  $(Split-Path -Leaf $PackagePath)$([Environment]::NewLine)",
        (New-Object Text.UTF8Encoding($false)))
}

function Add-ZipEntry([string]$PackagePath, [string]$EntryName, [string]$Content) {
    $stream = [IO.File]::Open(
        $PackagePath,
        [IO.FileMode]::Open,
        [IO.FileAccess]::ReadWrite,
        [IO.FileShare]::None)
    try {
        $zip = [IO.Compression.ZipArchive]::new(
            $stream,
            [IO.Compression.ZipArchiveMode]::Update,
            $false)
        try {
            $entry = $zip.CreateEntry($EntryName)
            $writer = New-Object IO.StreamWriter(
                $entry.Open(),
                (New-Object Text.UTF8Encoding($false)))
            try {
                $writer.Write($Content)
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
    Update-Checksum $PackagePath
}

function Invoke-Verifier(
    [string]$PackagePath,
    [string]$Commit,
    [switch]$SuppressError) {
    $previousErrorAction = $ErrorActionPreference
    try {
        if ($SuppressError) {
            $ErrorActionPreference = 'Continue'
            & powershell.exe -NoProfile -ExecutionPolicy Bypass -File $verifier -Archive $PackagePath -ExpectedSourceCommit $Commit 2>$null |
                Out-Null
        } else {
            & powershell.exe -NoProfile -ExecutionPolicy Bypass -File $verifier -Archive $PackagePath -ExpectedSourceCommit $Commit |
                Out-Host
        }
        return $LASTEXITCODE
    }
    finally {
        $ErrorActionPreference = $previousErrorAction
    }
}

try {
    $sourceArchive = (Resolve-Path -LiteralPath $Archive).Path
    $validArchive = Join-Path $testRoot 'valid.zip'
    Copy-Item -LiteralPath $sourceArchive -Destination $validArchive
    Update-Checksum $validArchive
    if ((Invoke-Verifier $validArchive $ExpectedSourceCommit) -ne 0) {
        throw 'Valid release package was rejected'
    }

    $zip = [IO.Compression.ZipFile]::OpenRead($validArchive)
    try {
        $firstEntry = $zip.Entries | Where-Object { $_.FullName -notmatch '/$' } |
            Select-Object -First 1
        if (-not $firstEntry) {
            throw 'Release package contains no files'
        }
        $topDirectory = ($firstEntry.FullName.Replace('\', '/').Split('/'))[0]
    }
    finally {
        $zip.Dispose()
    }

    $extraArchive = Join-Path $testRoot 'extra.zip'
    Copy-Item -LiteralPath $sourceArchive -Destination $extraArchive
    Add-ZipEntry $extraArchive "$topDirectory/unindexed-payload.txt" 'unexpected'
    if ((Invoke-Verifier $extraArchive $ExpectedSourceCommit -SuppressError) -eq 0) {
        throw 'Verifier accepted an unindexed payload'
    }

    $duplicateArchive = Join-Path $testRoot 'duplicate.zip'
    Copy-Item -LiteralPath $sourceArchive -Destination $duplicateArchive
    Add-ZipEntry $duplicateArchive "$topDirectory/README.md" 'duplicate'
    if ((Invoke-Verifier $duplicateArchive $ExpectedSourceCommit -SuppressError) -eq 0) {
        throw 'Verifier accepted a duplicate archive entry'
    }

    if ((Invoke-Verifier $validArchive ('0' * 40) -SuppressError) -eq 0) {
        throw 'Verifier accepted a mismatched source commit'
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

Write-Output 'Release package verifier mutation tests passed'
