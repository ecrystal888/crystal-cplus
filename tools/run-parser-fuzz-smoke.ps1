param(
    [string]$ProbePath,
    [int]$Iterations = 20,
    [int]$TimeoutMilliseconds = 2000,
    [long]$MemoryLimitBytes = 64MB
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

if (-not (Test-Path -LiteralPath $ProbePath -PathType Leaf)) {
    throw "Parser fuzz probe was not found: $ProbePath"
}
if ($Iterations -lt 1 -or $Iterations -gt 100) {
    throw 'Iterations must be between 1 and 100'
}

$tokens = @('{', '}', '[', ']', '"', '\\', ':', ',', '=', '(', ')', '$', "`0")
$seeds = [ordered]@{
    project = '{"schemaVersion":1,"name":"Probe","targets":[{"name":"app","type":"executable","sourceFiles":["main.cpp"]}]}'
    toolchain = '{"schemaVersion":1,"defaultToolchainId":"probe","toolchains":[{"id":"probe","name":"Probe","root":"C:/MinGW","source":"user","enabled":true}]}'
    json = '{"schemaVersion":1,"targets":[],"nested":[true,false,null,{"value":12.5}]}'
    mi = '*stopped,reason="breakpoint-hit",frame={func="main",line="7"}'
}

function New-MutatedText {
    param([string]$Seed, [int]$Iteration)
    $random = [Random]::new(7919 + $Iteration * 104729)
    $characters = $Seed.ToCharArray()
    $mutations = 1 + $random.Next(16)
    for ($index = 0; $index -lt $mutations; $index++) {
        $token = $tokens[$random.Next($tokens.Count)]
        $position = 0
        if ($characters.Length -gt 0) {
            $position = $random.Next($characters.Length + 1)
        }
        $text = -join $characters
        $characters = ($text.Insert($position, $token)).ToCharArray()
        if ($characters.Length -gt 4096) {
            break
        }
    }
    return -join $characters
}

$tempRoot = Join-Path ([IO.Path]::GetTempPath()) (
    'crystal-parser-fuzz-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $tempRoot | Out-Null
$casePath = Join-Path $tempRoot 'case.bin'
$executed = 0

try {
    foreach ($kind in $seeds.Keys) {
        $cases = [Collections.Generic.List[string]]::new()
        $cases.Add('')
        $cases.Add($seeds[$kind])
        $cases.Add((('[' * 160) + ('0,' * 80) + ('0' * 32) + (']' * 160)))
        $cases.Add((('{"a":' * 96) + '0' + ('}' * 96)))
        $cases.Add((('(' * 1024) + '"' + ('a' * 1024) + '"'))
        for ($iteration = 0; $iteration -lt $Iterations; $iteration++) {
            $cases.Add((New-MutatedText -Seed $seeds[$kind] -Iteration $iteration))
        }

        foreach ($case in $cases) {
            $bytes = [Text.Encoding]::UTF8.GetBytes($case)
            if ($bytes.Length -gt 1MB) {
                throw 'Generated fuzz case exceeded the 1 MiB file limit'
            }
            [IO.File]::WriteAllBytes($casePath, $bytes)
            $quotedPath = '"' + $casePath + '"'
            $process = Start-Process -FilePath $ProbePath `
                -ArgumentList @($kind, $quotedPath) -PassThru -WindowStyle Hidden
            $deadline = [DateTime]::UtcNow.AddMilliseconds($TimeoutMilliseconds)
            $failure = $null
            while (-not $process.HasExited) {
                $process.Refresh()
                if ($process.WorkingSet64 -gt $MemoryLimitBytes) {
                    $failure = "memory limit exceeded for $kind"
                    break
                }
                if ([DateTime]::UtcNow -ge $deadline) {
                    $failure = "timeout for $kind"
                    break
                }
                Start-Sleep -Milliseconds 20
            }
            if ($null -ne $failure) {
                if (-not $process.HasExited) {
                    $process.Kill()
                    $process.WaitForExit()
                }
                throw $failure
            }
            if ($process.ExitCode -ne 0) {
                throw "$kind parser probe failed with exit code $($process.ExitCode)"
            }
            $executed++
        }
    }
    Write-Output "Parser fuzz smoke passed: $executed isolated cases, 1 MiB input cap, 64 MiB memory cap, ${TimeoutMilliseconds} ms timeout."
}
finally {
    Remove-Item -LiteralPath $casePath -Force -ErrorAction SilentlyContinue
    Remove-Item -LiteralPath $tempRoot -Force -ErrorAction SilentlyContinue
}
