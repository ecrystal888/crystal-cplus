param(
    [Parameter(Mandatory = $true)]
    [string]$InstallRoot,
    [Parameter(Mandatory = $true)]
    [string]$Version,
    [Parameter(Mandatory = $true)]
    [string]$SourceCommit,
    [Parameter(Mandatory = $true)]
    [string]$SourceDirty,
    [Parameter(Mandatory = $true)]
    [string]$SourceDateEpoch,
    [Parameter(Mandatory = $true)]
    [string]$ComponentManifest
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$root = (Resolve-Path -LiteralPath $InstallRoot).Path
$manifestPath = (Resolve-Path -LiteralPath $ComponentManifest).Path
$manifest = Get-Content -Raw -Encoding UTF8 -LiteralPath $manifestPath | ConvertFrom-Json

$epoch = 315532800L
$parsedEpoch = 0L
if ([long]::TryParse($SourceDateEpoch, [ref]$parsedEpoch) -and
    $parsedEpoch -ge 0) {
    $epoch = $parsedEpoch
}
$created = [DateTimeOffset]::FromUnixTimeSeconds($epoch).UtcDateTime.ToString(
    'yyyy-MM-ddTHH:mm:ssZ',
    [Globalization.CultureInfo]::InvariantCulture)

function Get-Sha256Hex([string]$Path) {
    return (Get-FileHash -Algorithm SHA256 -LiteralPath $Path).Hash.ToLowerInvariant()
}

function Get-StableId([string]$Prefix, [string]$Value) {
    $sha = [Security.Cryptography.SHA256]::Create()
    try {
        $bytes = $sha.ComputeHash([Text.Encoding]::UTF8.GetBytes($Value))
        $hex = -join ($bytes | ForEach-Object { $_.ToString('x2') })
        return "$Prefix-$($hex.Substring(0, 16))"
    }
    finally {
        $sha.Dispose()
    }
}

function Write-Utf8Lf([string]$Path, [string]$Text) {
    $lf = [string][char]10
    $cr = [string][char]13
    $normalized = $Text.Replace($cr + $lf, $lf).Replace($cr, $lf)
    [IO.File]::WriteAllText(
        $Path,
        $normalized,
        (New-Object Text.UTF8Encoding($false)))
}

$generatedNames = @(
    'SBOM.spdx.json',
    'LICENSE-INDEX.json',
    'LICENSE-INDEX.md'
)

$installedFiles = @()
foreach ($file in (Get-ChildItem -LiteralPath $root -Recurse -File | Sort-Object FullName)) {
    $relative = $file.FullName.Substring($root.Length).TrimStart('\', '/')
    $relative = $relative -replace '\\', '/'
    if ($generatedNames -contains $relative) {
        continue
    }
    $installedFiles += [pscustomobject]@{
        RelativePath = $relative
        FullPath = $file.FullName
        Size = [long]$file.Length
        Sha256 = Get-Sha256Hex $file.FullName
    }
}

if ($installedFiles.Count -eq 0) {
    throw "Release install root contains no files: $root"
}

$rootPackageId = 'SPDXRef-Package-Crystal-Cpp-IDE'
$spdxFiles = @()
$spdxRelationships = @(
    [ordered]@{
        spdxElementId = 'SPDXRef-DOCUMENT'
        relationshipType = 'DESCRIBES'
        relatedSpdxElement = $rootPackageId
    }
)

foreach ($file in $installedFiles) {
    $fileId = Get-StableId 'SPDXRef-File' $file.RelativePath
    $spdxFiles += [ordered]@{
        SPDXID = $fileId
        fileName = "./$($file.RelativePath)"
        checksums = @(
            [ordered]@{
                algorithm = 'SHA256'
                checksumValue = $file.Sha256
            }
        )
        fileTypes = @('OTHER')
        licenseConcluded = 'NOASSERTION'
        copyrightText = 'NOASSERTION'
    }
    $spdxRelationships += [ordered]@{
        spdxElementId = $rootPackageId
        relationshipType = 'CONTAINS'
        relatedSpdxElement = $fileId
    }
}

$spdxPackages = @(
    [ordered]@{
        SPDXID = $rootPackageId
        name = 'Crystal C++ IDE Core'
        versionInfo = $Version
        downloadLocation = 'NOASSERTION'
        filesAnalyzed = $false
        licenseConcluded = 'GPL-3.0-or-later'
        licenseDeclared = 'GPL-3.0-or-later'
        copyrightText = 'Copyright (c) 2026 Crystal C++ IDE project authors'
        comment = "Source commit: $SourceCommit; source tree dirty: $SourceDirty"
    }
)

$licenseIndexComponents = @()
$knownLicenses = @{
    'nlohmann-json' = 'MIT'
    'gcc' = 'GPL-3.0-or-later'
    'mingw-w64' = 'ZPL-2.1'
    'qt' = 'NOASSERTION'
}

foreach ($component in $manifest.components) {
    $componentId = Get-StableId 'SPDXRef-Package' ([string]$component.name)
    $downloadLocation = 'NOASSERTION'
    $officialSource = 'NOASSERTION'
    if ($component.PSObject.Properties.Name -contains 'officialSource') {
        $officialSource = [string]$component.officialSource
    }
    if ($component.PSObject.Properties.Name -contains 'packageSource') {
        $downloadLocation = [string]$component.packageSource
    }
    elseif ($component.PSObject.Properties.Name -contains 'officialSource') {
        $downloadLocation = $officialSource
    }

    $checksums = @()
    if ($component.PSObject.Properties.Name -contains 'sha256') {
        $checksums += [ordered]@{
            algorithm = 'SHA256'
            checksumValue = ([string]$component.sha256).ToLowerInvariant()
        }
    }
    elseif ($component.PSObject.Properties.Name -contains 'sha1') {
        $checksums += [ordered]@{
            algorithm = 'SHA1'
            checksumValue = ([string]$component.sha1).ToLowerInvariant()
        }
    }

    $declaredLicense = 'NOASSERTION'
    if ($knownLicenses.ContainsKey([string]$component.name)) {
        $declaredLicense = $knownLicenses[[string]$component.name]
    }

    $package = [ordered]@{
        SPDXID = $componentId
        name = [string]$component.name
        versionInfo = [string]$component.version
        downloadLocation = $downloadLocation
        filesAnalyzed = $false
        licenseConcluded = 'NOASSERTION'
        licenseDeclared = $declaredLicense
        copyrightText = 'NOASSERTION'
        comment = 'Build or verification component from config/components.lock.json; inclusion in the binary package must be reviewed in LICENSE-INDEX.json.'
    }
    if ($checksums.Count -gt 0) {
        $package['checksums'] = $checksums
    }
    $spdxPackages += $package
    $spdxRelationships += [ordered]@{
        spdxElementId = $componentId
        relationshipType = 'BUILD_DEPENDENCY_OF'
        relatedSpdxElement = $rootPackageId
    }

    $licenseIndexComponents += [ordered]@{
        name = [string]$component.name
        version = [string]$component.version
        officialSource = $officialSource
        declaredLicense = $declaredLicense
        checksumAlgorithm = if ($checksums.Count -gt 0) { $checksums[0].algorithm } else { 'NOASSERTION' }
        checksum = if ($checksums.Count -gt 0) { $checksums[0].checksumValue } else { 'NOASSERTION' }
        releaseNote = if ([string]$component.name -eq 'qt') {
            'Not bundled in the current core preview. A verified official source archive SHA-256 is required before Qt integration.'
        } elseif ([string]$component.name -eq 'gcc') {
            'The compiler is a build dependency. Standard GCC Runtime Library Exception 3.1 text is bundled at licenses/gcc-runtime/COPYING.RUNTIME.'
        } elseif ([string]$component.name -eq 'mingw-w64') {
            'Runtime source exceptions are Public Domain, BSD, or LGPL as marked upstream; official v14.0.0 COPYING is bundled at licenses/mingw-w64/COPYING.'
        } elseif ([string]$component.name -eq 'nlohmann-json') {
            'Template source is incorporated into Crystal and its MIT license is bundled at licenses/nlohmann-json/LICENSE.MIT.'
        } else {
            'Build or verification tool; not an interactive runtime dependency of the installed CLI.'
        }
    }
}

$namespaceSuffix = ($SourceCommit -replace '[^A-Za-z0-9.-]', '-')
$sbom = [ordered]@{
    spdxVersion = 'SPDX-2.3'
    dataLicense = 'CC0-1.0'
    SPDXID = 'SPDXRef-DOCUMENT'
    name = "Crystal-C++-IDE-Core-$Version-windows-x64"
    documentNamespace = "https://spdx.org/spdxdocs/crystal-cpp-ide-$Version-$namespaceSuffix"
    creationInfo = [ordered]@{
        created = $created
        creators = @('Tool: Crystal release metadata generator')
        comment = "Source commit: $SourceCommit; source tree dirty: $SourceDirty"
    }
    packages = $spdxPackages
    files = $spdxFiles
    relationships = $spdxRelationships
}

$licenseIndex = [ordered]@{
    schemaVersion = 1
    package = [ordered]@{
        name = 'Crystal C++ IDE Core'
        version = $Version
        sourceCommit = $SourceCommit
        sourceTreeDirty = ($SourceDirty -eq 'true')
        projectLicense = 'GPL-3.0-or-later'
        projectLicenseFile = 'LICENSE'
        noticeFile = 'NOTICE'
    }
    files = @($installedFiles | ForEach-Object {
        [ordered]@{
            path = $_.RelativePath
            size = $_.Size
            sha256 = $_.Sha256
        }
    })
    components = $licenseIndexComponents
}

$licenseLines = @(
    '# Crystal C++ IDE Core license index',
    '',
    "- Version: $Version",
    "- Source commit: $SourceCommit",
    "- Source tree dirty: $SourceDirty",
    '- Project license: GPL-3.0-or-later; full text in LICENSE.',
    '- Project notice: NOTICE.',
    '- nlohmann/json 3.12.0: MIT; full text in licenses/nlohmann-json/LICENSE.MIT.',
    '',
    '## Components',
    ''
)
foreach ($component in $licenseIndexComponents) {
    $licenseLines += "- $($component.name) $($component.version): $($component.declaredLicense). $($component.releaseNote)"
}
$licenseLines += @(
    '',
    'The automatic index is an inventory aid, not a substitute for legal review. Components marked',
    'NOASSERTION must be resolved before a public release that distributes their files or code.',
    'Qt is not present in this core preview package.'
)

Write-Utf8Lf (Join-Path $root 'SBOM.spdx.json') (($sbom | ConvertTo-Json -Depth 20) + [Environment]::NewLine)
Write-Utf8Lf (Join-Path $root 'LICENSE-INDEX.json') (($licenseIndex | ConvertTo-Json -Depth 20) + [Environment]::NewLine)
Write-Utf8Lf (Join-Path $root 'LICENSE-INDEX.md') (($licenseLines -join [Environment]::NewLine) + [Environment]::NewLine)
