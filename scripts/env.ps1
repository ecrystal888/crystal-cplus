$ErrorActionPreference = 'Stop'

$crystalMingw = if ($env:CRYSTAL_MINGW_ROOT) {
    $env:CRYSTAL_MINGW_ROOT
} elseif ($env:CRYSTAL_ENV_ROOT) {
    Join-Path $env:CRYSTAL_ENV_ROOT 'mingw64'
} else {
    'O:\environment\mingw64'
}
$crystalNinja = if ($env:CRYSTAL_NINJA_ROOT) {
    $env:CRYSTAL_NINJA_ROOT
} elseif ($env:CRYSTAL_ENV_ROOT) {
    Join-Path $env:CRYSTAL_ENV_ROOT 'ninja'
} else {
    'O:\environment\ninja'
}
$crystalCmake = if ($env:CRYSTAL_CMAKE_ROOT) {
    $env:CRYSTAL_CMAKE_ROOT
} elseif ($env:CRYSTAL_ENV_ROOT) {
    Join-Path $env:CRYSTAL_ENV_ROOT 'cmake'
} else {
    'O:\environment\cmake'
}
$crystalGit = if ($env:CRYSTAL_GIT_ROOT) {
    $env:CRYSTAL_GIT_ROOT
} elseif ($env:CRYSTAL_ENV_ROOT -and
          (Test-Path -LiteralPath (Join-Path $env:CRYSTAL_ENV_ROOT 'git'))) {
    Join-Path $env:CRYSTAL_ENV_ROOT 'git'
} elseif (Test-Path -LiteralPath 'O:\environment\git') {
    'O:\environment\git'
} else {
    ''
}
$crystalGh = if ($env:CRYSTAL_GH_ROOT) {
    $env:CRYSTAL_GH_ROOT
} elseif ($env:CRYSTAL_ENV_ROOT -and
          (Test-Path -LiteralPath (Join-Path $env:CRYSTAL_ENV_ROOT 'gh'))) {
    Join-Path $env:CRYSTAL_ENV_ROOT 'gh'
} elseif (Test-Path -LiteralPath 'O:\environment\gh') {
    'O:\environment\gh'
} else {
    ''
}

$env:CRYSTAL_MINGW_ROOT = $crystalMingw
$env:CRYSTAL_NINJA_ROOT = $crystalNinja
$env:CRYSTAL_CMAKE_ROOT = $crystalCmake
$env:CRYSTAL_GIT_ROOT = $crystalGit
$env:CRYSTAL_GH_ROOT = $crystalGh
$env:CRYSTAL_CXX = Join-Path $crystalMingw 'bin\g++.exe'

$required = @(
    $env:CRYSTAL_CXX,
    (Join-Path $crystalNinja 'ninja.exe'),
    (Join-Path $crystalCmake 'bin\cmake.exe')
)

foreach ($tool in $required) {
    if (-not (Test-Path -LiteralPath $tool -PathType Leaf)) {
        throw "Required development tool is missing: $tool"
    }
}

$prepend = @(
    (Join-Path $crystalCmake 'bin'),
    $crystalNinja,
    (Join-Path $crystalMingw 'bin')
)
if (-not [string]::IsNullOrWhiteSpace($crystalGh) -and
    (Test-Path -LiteralPath (Join-Path $crystalGh 'bin'))) {
    $prepend += (Join-Path $crystalGh 'bin')
}
if (-not [string]::IsNullOrWhiteSpace($crystalGit) -and
    (Test-Path -LiteralPath (Join-Path $crystalGit 'cmd'))) {
    $prepend += (Join-Path $crystalGit 'cmd')
}
$env:PATH = (($prepend -join ';') + ';' + $env:PATH)

Write-Host "GCC: $(& $env:CRYSTAL_CXX --version | Select-Object -First 1)"
Write-Host "CMake: $(& (Join-Path $crystalCmake 'bin\cmake.exe') --version | Select-Object -First 1)"
Write-Host "Ninja: $(& (Join-Path $crystalNinja 'ninja.exe') --version)"
