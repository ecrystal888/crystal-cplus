$ErrorActionPreference = 'Stop'

$redpandaMingw = if ($env:REDPANDA_MINGW_ROOT) { $env:REDPANDA_MINGW_ROOT } else { 'O:\environment\mingw64' }
$redpandaNinja = if ($env:REDPANDA_NINJA_ROOT) { $env:REDPANDA_NINJA_ROOT } else { 'O:\environment\ninja' }
$redpandaCmake = if ($env:REDPANDA_CMAKE_ROOT) { $env:REDPANDA_CMAKE_ROOT } else { 'O:\environment\cmake' }

$env:REDPANDA_MINGW_ROOT = $redpandaMingw
$env:REDPANDA_NINJA_ROOT = $redpandaNinja
$env:REDPANDA_CMAKE_ROOT = $redpandaCmake
$env:REDPANDA_CXX = Join-Path $redpandaMingw 'bin\g++.exe'

$required = @(
    $env:REDPANDA_CXX,
    (Join-Path $redpandaNinja 'ninja.exe'),
    (Join-Path $redpandaCmake 'bin\cmake.exe')
)

foreach ($tool in $required) {
    if (-not (Test-Path -LiteralPath $tool -PathType Leaf)) {
        throw "Required development tool is missing: $tool"
    }
}

$prepend = @(
    (Join-Path $redpandaCmake 'bin'),
    $redpandaNinja,
    (Join-Path $redpandaMingw 'bin'),
    'O:\environment\gh\bin',
    'O:\environment\git\cmd'
)
$env:PATH = (($prepend -join ';') + ';' + $env:PATH)

Write-Host "GCC: $(& $env:REDPANDA_CXX --version | Select-Object -First 1)"
Write-Host "CMake: $(& (Join-Path $redpandaCmake 'bin\cmake.exe') --version | Select-Object -First 1)"
Write-Host "Ninja: $(& (Join-Path $redpandaNinja 'ninja.exe') --version)"
