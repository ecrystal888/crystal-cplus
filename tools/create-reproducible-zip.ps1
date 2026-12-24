param(
    [Parameter(Mandatory = $true)]
    [string]$SourceDirectory,
    [Parameter(Mandatory = $true)]
    [string]$OutputArchive
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
Add-Type -AssemblyName System.IO.Compression
Add-Type -AssemblyName System.IO.Compression.FileSystem

$source = (Resolve-Path -LiteralPath $SourceDirectory).Path.TrimEnd('\', '/')
$sourceLeaf = Split-Path -Leaf $source
if ([string]::IsNullOrWhiteSpace($sourceLeaf)) {
    throw "Source directory has no usable name: $source"
}

$parent = Split-Path -Parent $OutputArchive
if (-not (Test-Path -LiteralPath $parent -PathType Container)) {
    New-Item -ItemType Directory -Path $parent | Out-Null
}
if (Test-Path -LiteralPath $OutputArchive) {
    Remove-Item -LiteralPath $OutputArchive -Force
}

$fixedTime = [DateTimeOffset]::new(1980, 1, 1, 0, 0, 0, [TimeSpan]::Zero)
$stream = [IO.File]::Open(
    $OutputArchive,
    [IO.FileMode]::CreateNew,
    [IO.FileAccess]::ReadWrite,
    [IO.FileShare]::None)
try {
    $archive = [IO.Compression.ZipArchive]::new(
        $stream,
        [IO.Compression.ZipArchiveMode]::Create,
        $false)
    try {
        $rootEntry = $archive.CreateEntry("$sourceLeaf/", [IO.Compression.CompressionLevel]::NoCompression)
        $rootEntry.LastWriteTime = $fixedTime

        $directories = @(
            Get-ChildItem -LiteralPath $source -Recurse -Directory |
                Sort-Object FullName)
        foreach ($directory in $directories) {
            $relative = $directory.FullName.Substring($source.Length).TrimStart('\', '/')
            $entryName = "$sourceLeaf/$($relative.Replace('\', '/'))/"
            $entry = $archive.CreateEntry(
                $entryName,
                [IO.Compression.CompressionLevel]::NoCompression)
            $entry.LastWriteTime = $fixedTime
        }

        $files = @(
            Get-ChildItem -LiteralPath $source -Recurse -File |
                Sort-Object FullName)
        foreach ($file in $files) {
            $relative = $file.FullName.Substring($source.Length).TrimStart('\', '/')
            $entryName = "$sourceLeaf/$($relative.Replace('\', '/'))"
            $entry = $archive.CreateEntry(
                $entryName,
                [IO.Compression.CompressionLevel]::Optimal)
            $entry.LastWriteTime = $fixedTime
            $input = [IO.File]::OpenRead($file.FullName)
            try {
                $output = $entry.Open()
                try {
                    $input.CopyTo($output)
                }
                finally {
                    $output.Dispose()
                }
            }
            finally {
                $input.Dispose()
            }
        }
    }
    finally {
        $archive.Dispose()
    }
}
finally {
    $stream.Dispose()
}
