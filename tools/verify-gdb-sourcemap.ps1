param(
    [string]$CliPath = '',
    [string]$CompilerPath = '',
    [string]$GdbPath = '',
    [switch]$KeepTemporary
)

$ErrorActionPreference = 'Stop'
$repoRoot = Split-Path -Parent $PSScriptRoot

function Resolve-ToolPath {
    param(
        [string]$Value,
        [string]$Description
    )
    if ([string]::IsNullOrWhiteSpace($Value)) {
        return ''
    }
    if (-not [IO.Path]::IsPathRooted($Value)) {
        $Value = Join-Path (Get-Location).Path $Value
    }
    $fullPath = [IO.Path]::GetFullPath($Value)
    if (-not (Test-Path -LiteralPath $fullPath -PathType Leaf)) {
        throw "$Description not found: $fullPath"
    }
    return $fullPath
}

function ConvertTo-GdbPath {
    param([string]$Path)
    return $Path.Replace([char]92, [char]47)
}

function Get-AsciiSafePath {
    param([string]$Path)
    if ($Path -notmatch '[^\x00-\x7F]') {
        return $Path
    }
    if (-not ('CrystalNativePath' -as [type])) {
        Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
using System.Text;

public static class CrystalNativePath {
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    private static extern uint GetShortPathName(
        string longPath,
        StringBuilder shortPath,
        uint bufferLength);

    public static string GetShortPath(string path) {
        StringBuilder buffer = new StringBuilder(32768);
        uint length = GetShortPathName(path, buffer, (uint)buffer.Capacity);
        if (length == 0 || length >= buffer.Capacity) {
            throw new InvalidOperationException(
                "GetShortPathName failed with Win32 error " + Marshal.GetLastWin32Error());
        }
        return buffer.ToString();
    }
}
'@
    }
    $shortPath = [CrystalNativePath]::GetShortPath($Path)
    if ($shortPath -match '[^\x00-\x7F]') {
        throw "temporary path has no ASCII-safe short form: $shortPath"
    }
    return $shortPath
}

if ([string]::IsNullOrWhiteSpace($CliPath)) {
    $candidates = @(
        (Join-Path $repoRoot 'build\windows-x64-debug\crystal-cpp-ide.exe'),
        (Join-Path $repoRoot 'build\windows-x64-release\crystal-cpp-ide.exe')
    )
    $CliPath = $candidates | Where-Object { Test-Path -LiteralPath $_ -PathType Leaf } | Select-Object -First 1
    if ([string]::IsNullOrWhiteSpace($CliPath)) {
        throw 'Crystal CLI was not found; pass -CliPath explicitly'
    }
}
$CliPath = Resolve-ToolPath -Value $CliPath -Description 'Crystal CLI'

if ([string]::IsNullOrWhiteSpace($CompilerPath)) {
    if (-not [string]::IsNullOrWhiteSpace($env:CRYSTAL_CXX)) {
        $CompilerPath = $env:CRYSTAL_CXX
    } else {
        $mingwRoot = if (-not [string]::IsNullOrWhiteSpace($env:CRYSTAL_MINGW_ROOT)) {
            $env:CRYSTAL_MINGW_ROOT
        } else {
            'O:\environment\mingw64'
        }
        $CompilerPath = Join-Path $mingwRoot 'bin\g++.exe'
    }
}
$CompilerPath = Resolve-ToolPath -Value $CompilerPath -Description 'G++ compiler'

if ([string]::IsNullOrWhiteSpace($GdbPath)) {
    $GdbPath = Join-Path (Split-Path -Parent $CompilerPath) 'gdb.exe'
}
$GdbPath = Resolve-ToolPath -Value $GdbPath -Description 'GDB'

$zhong = [string][char]0x4E2D
$wen = [string][char]0x6587
$zhan = [string][char]0x6808
$zhen = [string][char]0x5E27
$xiang = [string][char]0x9879
$mu = [string][char]0x76EE
$projectDirectoryName = "${zhong}${wen} ${xiang}${mu}"
$sourceFileName = "${zhong}${wen} ${zhan}${zhen}.cpp"

$tempBase = Get-AsciiSafePath (
    [IO.Path]::GetFullPath([IO.Path]::GetTempPath()).TrimEnd([char]92, [char]47))
$tempPrefix = $tempBase + [IO.Path]::DirectorySeparatorChar
$workRoot = Join-Path $tempBase ('crystal-gdb-sourcemap-' + [Guid]::NewGuid().ToString('N'))
$fullRoot = [IO.Path]::GetFullPath($workRoot)
if (-not $fullRoot.StartsWith($tempPrefix, [StringComparison]::OrdinalIgnoreCase)) {
    throw "temporary directory escaped the system temp root: $fullRoot"
}

try {
    $sourceDirectory = Join-Path $fullRoot $projectDirectoryName
    $sourcePath = Join-Path $sourceDirectory $sourceFileName
    $originalExecutable = Join-Path $sourceDirectory 'gdb-sourcemap.exe'
    New-Item -ItemType Directory -Path $sourceDirectory -Force | Out-Null

    $utf8NoBom = New-Object System.Text.UTF8Encoding($false)
    $sourceText = @'
int CrystalFrame(int value) {
    int doubled = value * 2;
    return doubled;
}
int main() {
    return CrystalFrame(21) == 42 ? 0 : 1;
}
'@
    $sourceText = $sourceText + [Environment]::NewLine
    [IO.File]::WriteAllText($sourcePath, $sourceText, $utf8NoBom)

    $buildOutput = & $CliPath build $sourcePath --output $originalExecutable --config debug --compiler $CompilerPath
    $buildExitCode = $LASTEXITCODE
    if ($buildExitCode -ne 0) {
        throw "Crystal debug build failed with exit code $buildExitCode`n$($buildOutput -join "`n")"
    }
    if (-not (Test-Path -LiteralPath $originalExecutable -PathType Leaf)) {
        throw 'Crystal debug build did not produce the expected executable'
    }
    $debugExecutableText = [Text.Encoding]::ASCII.GetString(
        [IO.File]::ReadAllBytes($originalExecutable))
    if ($debugExecutableText.Contains('crystal-cpp-ide-')) {
        throw 'Debug executable contains a Crystal staging path prefix'
    }

    # GDB for MinGW 18.1 opens executables through narrow Windows path APIs. Keep
    # the executable on an ASCII staging path while preserving Unicode source
    # identities in the DWARF line table.
    $gdbStageDirectory = Join-Path $fullRoot 'gdb-stage'
    $gdbExecutable = Join-Path $gdbStageDirectory 'program.exe'
    New-Item -ItemType Directory -Path $gdbStageDirectory -Force | Out-Null
    Copy-Item -LiteralPath $originalExecutable -Destination $gdbExecutable -Force

    $gdbScriptPath = Join-Path $fullRoot 'sourcemap-commands.gdb'
    $toolchainBin = Split-Path -Parent $CompilerPath
    $gdbPathEntries = @($toolchainBin) + @($env:PATH -split ';' | Where-Object { $_ })
    $gdbSearchPath = ($gdbPathEntries | ForEach-Object {
        $_.Replace([char]92, [char]47).TrimEnd([char]47)
    }) -join ';'
    $gdbLines = @(
        'set pagination off',
        'set confirm off',
        'set host-charset UTF-8',
        'set charset UTF-8',
        ('file "' + (ConvertTo-GdbPath $gdbExecutable) + '"'),
        'info sources',
        ('set environment PATH "' + $gdbSearchPath + '"'),
        ('break "' + $sourceFileName + ':2"'),
        'run',
        'bt',
        'info source',
        'info frame'
    )
    [IO.File]::WriteAllText(
        $gdbScriptPath,
        ($gdbLines -join "`n") + "`n",
        $utf8NoBom)

    $processInfo = New-Object System.Diagnostics.ProcessStartInfo
    $processInfo.FileName = $GdbPath
    $processInfo.Arguments = '--batch --quiet --nx -x "' + $gdbScriptPath + '"'
    $processInfo.WorkingDirectory = $fullRoot
    $processInfo.UseShellExecute = $false
    $processInfo.RedirectStandardOutput = $true
    $processInfo.RedirectStandardError = $true
    $processInfo.StandardOutputEncoding = $utf8NoBom
    $processInfo.StandardErrorEncoding = $utf8NoBom
    $processInfo.CreateNoWindow = $true

    $process = [System.Diagnostics.Process]::Start($processInfo)
    $stdoutTask = $process.StandardOutput.ReadToEndAsync()
    $stderrTask = $process.StandardError.ReadToEndAsync()
    if (-not $process.WaitForExit(60000)) {
        & (Join-Path $env:SystemRoot 'System32\taskkill.exe') /PID $process.Id /T /F | Out-Null
        $process.WaitForExit(5000) | Out-Null
        throw 'GDB did not exit within 60 seconds'
    }
    $stdout = $stdoutTask.Result
    $stderr = $stderrTask.Result
    $combined = $stdout + "`n" + $stderr

    $gdbSourcePath = ConvertTo-GdbPath $sourcePath
    $gdbSourceDirectory = ConvertTo-GdbPath $sourceDirectory
    $checks = [ordered]@{
        'breakpoint resolved' = $combined.Contains('Breakpoint 1 at')
        'breakpoint source line' = $combined.Contains($gdbSourcePath + ', line 2')
        'breakpoint hit' = $combined.Contains(
            "Thread 1 hit Breakpoint 1, CrystalFrame (value=21) at $gdbSourcePath:2")
        'main frame source line' = $combined.Contains(
            "main () at $gdbSourcePath:6")
        'current source file' = $combined.Contains(
            "Current source file is $gdbSourcePath")
        'compilation directory' = $combined.Contains(
            "Compilation directory is $gdbSourceDirectory")
        'no staging path leak' = -not $combined.Contains('crystal-cpp-ide-')
    }
    $failedChecks = @()
    foreach ($entry in $checks.GetEnumerator()) {
        if (-not $entry.Value) {
            $failedChecks += $entry.Key
        }
    }
    if ($process.ExitCode -ne 0 -or $failedChecks.Count -gt 0) {
        $details = @()
        $details += "GDB exit code: $($process.ExitCode)"
        if ($failedChecks.Count -gt 0) {
            $details += 'failed checks: ' + ($failedChecks -join ', ')
        }
        $details += '--- GDB stdout ---'
        $details += $stdout
        $details += '--- GDB stderr ---'
        $details += $stderr
        throw ($details -join "`n")
    }

    Write-Output 'GDB SourceMap acceptance passed (Unicode breakpoint, stack frames, compilation directory, bounded source identity).'
    if (-not [string]::IsNullOrWhiteSpace($stderr)) {
        Write-Output 'GDB source-listing warning was non-fatal; the IDE uses GDB file/line identities and reads source files through its own Unicode-aware layer.'
    }
} finally {
    if (-not $KeepTemporary -and (Test-Path -LiteralPath $fullRoot)) {
        $resolvedRoot = [IO.Path]::GetFullPath($fullRoot)
        if ($resolvedRoot.StartsWith($tempPrefix, [StringComparison]::OrdinalIgnoreCase)) {
            Remove-Item -LiteralPath $resolvedRoot -Recurse -Force
        }
    } elseif ($KeepTemporary) {
        Write-Output "Temporary verification directory kept: $fullRoot"
    }
}
