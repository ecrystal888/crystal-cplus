param(
    [string]$Manifest = (Join-Path $PSScriptRoot '..\config\components.lock.json'),
    [switch]$Json,
    [string]$Component
)

$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$headers = @{ 'User-Agent' = 'Crystal-Cpp-IDE-Components-Check' }

function Get-LatestGitHubTag([string]$Repository) {
    $release = Invoke-RestMethod -Headers $headers -Uri "https://api.github.com/repos/$Repository/releases/latest"
    return $release.tag_name -replace '^v', ''
}

function Normalize-GitForWindows([string]$Tag) {
    if ($Tag -match '^v([0-9]+\.[0-9]+\.[0-9]+)\.windows\.([0-9]+)$') {
        return "$($Matches[1]).windows.$($Matches[2])"
    }
    return $Tag
}

$componentData = Get-Content -Raw -Encoding UTF8 -LiteralPath $Manifest | ConvertFrom-Json
$checkedAt = [DateTime]::UtcNow.ToString('yyyy-MM-ddTHH:mm:ssZ')
$latest = @{}

$gccPage = (Invoke-WebRequest -UseBasicParsing -Uri 'https://gcc.gnu.org/releases.html').Content
$gccVersions = [regex]::Matches($gccPage, 'GCC\s+([0-9]+\.[0-9]+)') |
    ForEach-Object { $_.Groups[1].Value } |
    Sort-Object -Unique |
    Sort-Object { [version]$_ } -Descending
$latest['gcc'] = $gccVersions | Select-Object -First 1

$gdbPage = (Invoke-WebRequest -UseBasicParsing -Uri 'https://sourceware.org/gdb/download/').Content
$latest['gdb'] = [regex]::Match($gdbPage, 'The most recent release[^0-9]*([0-9]+\.[0-9]+)').Groups[1].Value

$makePage = (Invoke-WebRequest -UseBasicParsing -Uri 'https://ftp.gnu.org/gnu/make/').Content
$latest['make'] = [regex]::Matches($makePage, 'make-([0-9]+\.[0-9]+(?:\.[0-9]+)?)\.tar\.gz') |
    ForEach-Object { $_.Groups[1].Value } |
    Sort-Object -Unique |
    Sort-Object { [version]$_ } -Descending |
    Select-Object -First 1

$mingwTags = Invoke-RestMethod -Headers $headers -Uri (
    'https://api.github.com/repos/mingw-w64/mingw-w64/tags?per_page=100')
$latest['mingw-w64'] = $mingwTags |
    ForEach-Object {
        if ($_.name -match '^v([0-9]+\.[0-9]+\.[0-9]+)$') {
            $Matches[1]
        }
    } |
    Sort-Object { [version]$_ } -Descending |
    Select-Object -First 1

$latest['cmake'] = Get-LatestGitHubTag 'Kitware/CMake'
$latest['ninja'] = Get-LatestGitHubTag 'ninja-build/ninja'
$latest['git-for-windows'] = Normalize-GitForWindows (Get-LatestGitHubTag 'git-for-windows/git')
$latest['github-mcp-server'] = Get-LatestGitHubTag 'github/github-mcp-server'
$latest['github-cli'] = Get-LatestGitHubTag 'cli/cli'
$latest['nlohmann-json'] = Get-LatestGitHubTag 'nlohmann/json'

function ConvertFrom-QtRepoDirectory([string]$Name) {
    $digits = $Name.Substring(4)
    if ($digits.Length -eq 4) {
        $minor = $digits.Substring(1, 2)
        $patch = $digits.Substring(3, 1)
    } elseif ($digits.Length -eq 3) {
        $minor = $digits.Substring(1, 1)
        $patch = $digits.Substring(2, 1)
    } else {
        return $null
    }
    return "6.$minor.$patch"
}

$qtPage = (Invoke-WebRequest -UseBasicParsing -Uri 'https://download.qt.io/online/qtsdkrepository/windows_x86/desktop/').Content
$qtVersions = [regex]::Matches($qtPage, 'href="qt6_([0-9]{3,4})/"') |
    ForEach-Object { ConvertFrom-QtRepoDirectory ('qt6_' + $_.Groups[1].Value) } |
    Where-Object { $_ } |
    Sort-Object -Unique |
    Sort-Object { [version]$_ } -Descending
$latest['qt'] = $qtVersions | Select-Object -First 1

$rows = foreach ($manifestComponent in $componentData.components) {
    if (-not [string]::IsNullOrWhiteSpace($Component) -and
        $manifestComponent.name -ne $Component) {
        continue
    }
    if (-not $latest.ContainsKey($manifestComponent.name)) {
        continue
    }
    $current = [string]$manifestComponent.version
    $available = [string]$latest[$manifestComponent.name]
    $isGcc = $manifestComponent.name -eq 'gcc'
    $upToDate = if ($isGcc) {
        $current.StartsWith($available + '.')
    } else {
        $current -eq $available
    }
    [pscustomobject]@{
        Component = $manifestComponent.name
        Current = $current
        Latest = $available
        Status = if ($upToDate) { 'current' } else { 'OUTDATED' }
        Source = if ($manifestComponent.PSObject.Properties.Name -contains 'packageSource') {
            [string]$manifestComponent.packageSource
        } else {
            [string]$manifestComponent.officialSource
        }
        CheckedAt = $checkedAt
    }
}
if (@($rows).Count -eq 0) {
    throw "Component is not present in the manifest or checker: $Component"
}

if ($Json) {
    [ordered]@{
        checkedAt = $checkedAt
        policy = [string]$componentData.policy
        components = @($rows | ForEach-Object {
            [ordered]@{
                name = $_.Component
                current = $_.Current
                latest = $_.Latest
                status = $_.Status
                source = $_.Source
                checkedAt = $_.CheckedAt
            }
        })
    } | ConvertTo-Json -Depth 8
} else {
    $rows | Format-Table -AutoSize
}
if ($rows.Status -contains 'OUTDATED') {
    exit 1
}
