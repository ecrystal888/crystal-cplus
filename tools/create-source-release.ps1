param(
    [string]$RepositoryRoot = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path,
    [string]$Commit = 'HEAD',
    [string]$Version = '0.4.0-preview',
    [string]$OutputDirectory = (Join-Path (Join-Path $PSScriptRoot '..') 'out\release'),
    [switch]$RequireCleanSource
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$git = Get-Command git.exe -ErrorAction Stop
$root = (Resolve-Path -LiteralPath $RepositoryRoot).Path
if ($RequireCleanSource) {
    $status = & $git.Source -C $root status --porcelain --untracked-files=normal
    if ($LASTEXITCODE -ne 0 -or $status) {
        throw 'Source archive requires a clean Git worktree'
    }
}
$fullCommit = (& $git.Source -C $root rev-parse --verify "$Commit^{commit}").Trim()
if ($LASTEXITCODE -ne 0 -or $fullCommit -notmatch '^[0-9a-f]{40}$') {
    throw "Cannot resolve source commit: $Commit"
}
$commitTime = (& $git.Source -C $root show -s --format=%ct $fullCommit).Trim()
if ($LASTEXITCODE -ne 0 -or $commitTime -notmatch '^[0-9]+$') {
    throw "Cannot resolve commit timestamp: $fullCommit"
}

New-Item -ItemType Directory -Force -Path $OutputDirectory | Out-Null
$archiveName = "crystal-cpp-ide-core-$Version-source.zip"
$archivePath = Join-Path $OutputDirectory $archiveName
$prefix = "crystal-cpp-ide-core-$Version-source/"
if (Test-Path -LiteralPath $archivePath) {
    Remove-Item -LiteralPath $archivePath -Force
}
& $git.Source -C $root archive --format=zip "--prefix=$prefix" $fullCommit -o $archivePath
if ($LASTEXITCODE -ne 0 -or -not (Test-Path -LiteralPath $archivePath -PathType Leaf)) {
    throw 'Git source archive creation failed'
}

$hash = (Get-FileHash -Algorithm SHA256 -LiteralPath $archivePath).Hash.ToLowerInvariant()
[IO.File]::WriteAllText(
    "$archivePath.sha256",
    "$hash  $archiveName$([Environment]::NewLine)",
    (New-Object Text.UTF8Encoding($false)))
$record = [ordered]@{
    schemaVersion = 1
    version = $Version
    sourceCommit = $fullCommit
    commitTime = [DateTimeOffset]::FromUnixTimeSeconds([long]$commitTime).UtcDateTime.ToString(
        'yyyy-MM-ddTHH:mm:ssZ',
        [Globalization.CultureInfo]::InvariantCulture)
    archive = $archiveName
    archiveSha256 = $hash
}
[IO.File]::WriteAllText(
    (Join-Path $OutputDirectory 'SOURCE-RELEASE.json'),
    (($record | ConvertTo-Json -Depth 8) + [Environment]::NewLine),
    (New-Object Text.UTF8Encoding($false)))

Write-Output "Source archive: $archivePath"
Write-Output "Source SHA-256: $hash"
