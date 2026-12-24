[CmdletBinding(DefaultParameterSetName = 'Prepare')]
param(
    [Parameter(Mandatory = $true, ParameterSetName = 'Prepare')]
    [string]$Name,

    [Parameter(Mandatory = $true, ParameterSetName = 'Prepare')]
    [string]$Version,

    [Parameter(Mandatory = $true, ParameterSetName = 'Prepare')]
    [string]$OfficialSource,

    [Parameter(Mandatory = $false, ParameterSetName = 'Prepare')]
    [string]$PackageSource,

    [Parameter(Mandatory = $false, ParameterSetName = 'Prepare')]
    [string]$PackageSha256,

    [Parameter(Mandatory = $false, ParameterSetName = 'Prepare')]
    [string]$PackageFile,

    [Parameter(Mandatory = $false, ParameterSetName = 'Prepare')]
    [string]$BundledBy,

    [Parameter(Mandatory = $false, ParameterSetName = 'Prepare')]
    [switch]$IncludeBundled,

    [Parameter(Mandatory = $false, ParameterSetName = 'Prepare')]
    [switch]$AllowCustomSource,

    [Parameter(Mandatory = $false, ParameterSetName = 'Prepare')]
    [switch]$AllowNonLatest,

    [Parameter(Mandatory = $false, ParameterSetName = 'Prepare')]
    [long]$MaxDownloadBytes = 2GB,

    [Parameter(Mandatory = $true, ParameterSetName = 'Promote')]
    [switch]$Promote,

    [Parameter(Mandatory = $true, ParameterSetName = 'Promote')]
    [string]$CandidateManifest,

    [string]$Manifest,
    [string]$OutputRoot
)

$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
Set-StrictMode -Version Latest

if ([string]::IsNullOrWhiteSpace($Manifest)) {
    $Manifest = Join-Path $PSScriptRoot '..\config\components.lock.json'
}
if ([string]::IsNullOrWhiteSpace($OutputRoot)) {
    $OutputRoot = Join-Path $PSScriptRoot '..\out\component-updates'
}
$repositoryRoot = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path

function Write-Utf8Lf([string]$Path, [string]$Text) {
    $lf = [string][char]10
    $cr = [string][char]13
    $normalized = $Text.Replace($cr + $lf, $lf).Replace($cr, $lf)
    [IO.File]::WriteAllText(
        $Path,
        $normalized,
        (New-Object Text.UTF8Encoding($false)))
}

function Get-Sha256Hex([string]$Path) {
    return (Get-FileHash -Algorithm SHA256 -LiteralPath $Path).Hash.ToLowerInvariant()
}

function Get-HttpsUri([string]$Value, [string]$Label) {
    $uri = $null
    if (-not [Uri]::TryCreate($Value, [UriKind]::Absolute, [ref]$uri) -or
        $uri.Scheme -ne 'https' -or
        [string]::IsNullOrWhiteSpace($uri.Host)) {
        throw "$Label must be an absolute HTTPS URL: $Value"
    }
    return $uri
}

function Get-HostSet($Component) {
    $hosts = @()
    foreach ($property in @('officialSource', 'packageSource')) {
        if ($Component.PSObject.Properties.Name -contains $property) {
            $value = [string]$Component.$property
            if (-not [string]::IsNullOrWhiteSpace($value)) {
                $uri = $null
                if ([Uri]::TryCreate($value, [UriKind]::Absolute, [ref]$uri)) {
                    $hosts += $uri.Host.ToLowerInvariant()
                }
            }
        }
    }
    return @($hosts | Sort-Object -Unique)
}

function Assert-LatestVersion(
    [string]$ComponentName,
    [string]$RequestedVersion,
    [string]$ManifestPath) {
    $checker = Join-Path $PSScriptRoot 'check-components.ps1'
    $raw = & powershell.exe -NoProfile -ExecutionPolicy Bypass -File $checker -Manifest $ManifestPath -Component $ComponentName -Json
    $parsed = ConvertFrom-Json -InputObject (($raw | Out-String).Trim())
    $row = @($parsed.components | Where-Object name -eq $ComponentName) |
        Select-Object -First 1
    if (-not $row) {
        throw "Checker did not report component: $ComponentName"
    }
    $latest = [string]$row.latest
    $isLatest = if ($ComponentName -eq 'gcc') {
        $RequestedVersion -eq $latest -or
        $RequestedVersion.StartsWith($latest + '.')
    } else {
        $RequestedVersion -eq $latest
    }
    if (-not $isLatest) {
        throw "$ComponentName $RequestedVersion is not the latest official version $latest; use -AllowNonLatest explicitly"
    }
}

function Invoke-BoundedDownload(
    [string]$Source,
    [string]$Destination,
    [long]$MaximumBytes,
    [string[]]$AllowedHosts,
    [bool]$AllowCustomRedirect) {
    Add-Type -AssemblyName System.Net.Http
    $handler = [Net.Http.HttpClientHandler]::new()
    $handler.AllowAutoRedirect = $true
    $client = [Net.Http.HttpClient]::new($handler)
    $client.Timeout = [TimeSpan]::FromMinutes(10)
    $client.DefaultRequestHeaders.UserAgent.ParseAdd(
        'Crystal-Cpp-IDE-Component-Updater/1')
    $cancellation = [Threading.CancellationTokenSource]::new(
        [TimeSpan]::FromMinutes(10))
    try {
        $request = [Net.Http.HttpRequestMessage]::new(
            [Net.Http.HttpMethod]::Get,
            ([Uri]$Source))
        $response = $client.SendAsync(
            $request,
            [Net.Http.HttpCompletionOption]::ResponseHeadersRead,
            $cancellation.Token).GetAwaiter().GetResult()
        try {
            [void]$response.EnsureSuccessStatusCode()
            $finalUri = $response.RequestMessage.RequestUri
            $redirectHosts = @(
                'release-assets.githubusercontent.com',
                'objects.githubusercontent.com'
            )
            if (-not $AllowCustomRedirect -and
                ($AllowedHosts -notcontains $finalUri.Host.ToLowerInvariant()) -and
                ($redirectHosts -notcontains $finalUri.Host.ToLowerInvariant())) {
                throw "Download redirected to an unapproved host: $($finalUri.Host)"
            }
            $contentLength = $response.Content.Headers.ContentLength
            if ($null -ne $contentLength -and
                [long]$contentLength -gt $MaximumBytes) {
                throw 'Remote package exceeds the configured download size limit'
            }
            $input = $response.Content.ReadAsStreamAsync().GetAwaiter().GetResult()
            try {
                $output = [IO.File]::Open(
                    $Destination,
                    [IO.FileMode]::CreateNew,
                    [IO.FileAccess]::Write,
                    [IO.FileShare]::None)
                try {
                    $buffer = New-Object byte[] (64 * 1024)
                    $total = [long]0
                    while ($true) {
                        $count = $input.ReadAsync(
                            $buffer,
                            0,
                            $buffer.Length,
                            $cancellation.Token).GetAwaiter().GetResult()
                        if ($count -le 0) {
                            break
                        }
                        $total += $count
                        if ($total -gt $MaximumBytes) {
                            throw 'Downloaded package exceeds the configured size limit'
                        }
                        $output.Write($buffer, 0, $count)
                    }
                }
                finally {
                    $output.Dispose()
                }
            }
            finally {
                $input.Dispose()
            }
        }
        finally {
            $response.Dispose()
            $request.Dispose()
        }
    }
    finally {
        $cancellation.Dispose()
        $client.Dispose()
        $handler.Dispose()
    }
}

function Write-Manifest([string]$Path, $ManifestData) {
    $json = $ManifestData | ConvertTo-Json -Depth 20
    Write-Utf8Lf $Path ($json + [Environment]::NewLine)
}

function Read-Manifest([string]$Path) {
    $resolved = (Resolve-Path -LiteralPath $Path).Path
    $data = Get-Content -Raw -Encoding UTF8 -LiteralPath $resolved | ConvertFrom-Json
    if ([int]$data.schemaVersion -ne 1 -or
        [string]$data.policy -ne 'latest-official-release' -or
        @($data.components).Count -eq 0) {
        throw "Unsupported or incomplete component manifest: $resolved"
    }
    return [pscustomobject]@{
        Path = $resolved
        Data = $data
    }
}

function Get-BundledVersionsFromPackage(
    [string]$PackagePath,
    [string]$WorkingRoot) {
    $tar = Get-Command tar.exe -ErrorAction SilentlyContinue
    if (-not $tar) {
        throw 'tar.exe is required to inspect bundled component versions'
    }
    $evidenceRoot = Join-Path $WorkingRoot (
        'package-evidence-' + [guid]::NewGuid().ToString('N'))
    New-Item -ItemType Directory -Path $evidenceRoot | Out-Null
    & $tar.Source -xf $PackagePath -C $evidenceRoot 'mingw64/version_info.txt'
    if ($LASTEXITCODE -ne 0) {
        throw 'Verified package does not contain mingw64/version_info.txt'
    }
    $infoPath = Join-Path $evidenceRoot 'mingw64/version_info.txt'
    if (-not (Test-Path -LiteralPath $infoPath -PathType Leaf)) {
        throw 'Verified package version evidence file is missing'
    }
    $text = Get-Content -Raw -Encoding UTF8 -LiteralPath $infoPath
    $patterns = [ordered]@{
        'gcc' = '- GCC\s+([0-9]+(?:\.[0-9]+)+)'
        'mingw-w64' = '- MinGW-w64\s+([0-9]+(?:\.[0-9]+)+)'
        'gdb' = '- GDB\s+([0-9]+(?:\.[0-9]+)+)'
        'make' = '- GNU Make\s+([0-9]+(?:\.[0-9]+)+)'
    }
    $versions = [ordered]@{}
    foreach ($name in $patterns.Keys) {
        $match = [regex]::Match($text, $patterns[$name])
        if (-not $match.Success) {
            throw "Verified package does not identify bundled component: $name"
        }
        $versions[$name] = $match.Groups[1].Value
    }
    return [pscustomobject]@{
        Root = $evidenceRoot
        Versions = $versions
    }
}

function Get-GitValue([string[]]$Arguments) {
    $git = Get-Command git.exe -ErrorAction SilentlyContinue
    if (-not $git) {
        return $null
    }
    $output = & $git.Source -C $repositoryRoot @Arguments 2>$null
    if ($LASTEXITCODE -ne 0) {
        return $null
    }
    return (($output | Out-String).Trim())
}

if ($PSCmdlet.ParameterSetName -eq 'Prepare') {
    if ($Name -notmatch '^[a-z0-9][a-z0-9-]*$') {
        throw "Component name is invalid: $Name"
    }
    if ($Version -notmatch '^[A-Za-z0-9][A-Za-z0-9._-]*$') {
        throw "Component version is invalid: $Version"
    }
    [void](Get-HttpsUri $OfficialSource 'OfficialSource')

    $loaded = Read-Manifest $Manifest
    $manifestData = $loaded.Data
    $component = @($manifestData.components | Where-Object name -eq $Name) |
        Select-Object -First 1
    if (-not $component) {
        throw "Component is not present in the manifest: $Name"
    }
    if ($MaxDownloadBytes -lt 1024 -or $MaxDownloadBytes -gt 8GB) {
        throw 'MaxDownloadBytes must be between 1 KiB and 8 GiB'
    }
    $officialUri = Get-HttpsUri $OfficialSource 'OfficialSource'
    $allowedHosts = Get-HostSet $component
    if (-not $AllowCustomSource -and
        $allowedHosts -notcontains $officialUri.Host.ToLowerInvariant()) {
        throw "OfficialSource host is not approved for $Name; use -AllowCustomSource explicitly"
    }
    if (-not $AllowNonLatest -and
        -not ($component.PSObject.Properties.Name -contains 'bundledBy')) {
        Assert-LatestVersion $Name $Version $loaded.Path
    }
    $oldVersion = [string]$component.version
    $currentlyBundled = $component.PSObject.Properties.Name -contains 'bundledBy'
    if ($component.PSObject.Properties.Name -contains 'bundledBy' -and
        [string]::IsNullOrWhiteSpace($BundledBy)) {
        $BundledBy = [string]$component.bundledBy
    }
    if ($currentlyBundled) {
        if ([string]$component.bundledBy -ne $BundledBy) {
            throw 'A bundled component cannot be reassigned to a different parent'
        }
        if ($Version -ne $oldVersion) {
            throw 'Bundled component versions must be updated from a verified parent package'
        }
    }
    $bundledChildren = @($manifestData.components | Where-Object {
        $_.PSObject.Properties.Name -contains 'bundledBy' -and
        [string]$_.bundledBy -eq $Name
    })
    if ($bundledChildren.Count -gt 0 -and -not $IncludeBundled) {
        throw "Updating $Name requires -IncludeBundled to validate and update bundled components"
    }

    $stamp = [DateTime]::UtcNow.ToString('yyyyMMddTHHmmssZ')
    $candidateDirectory = Join-Path $OutputRoot (
        "$Name-$Version-$stamp-" + [guid]::NewGuid().ToString('N').Substring(0, 8))
    New-Item -ItemType Directory -Force -Path $candidateDirectory | Out-Null
    $candidatePath = Join-Path $candidateDirectory 'components.lock.json'

    $packageRecord = $null
    $verifiedBundledVersions = $null
    if (-not [string]::IsNullOrWhiteSpace($BundledBy)) {
        if ($BundledBy -notmatch '^[a-z0-9][a-z0-9-]*$') {
            throw "BundledBy is invalid: $BundledBy"
        }
        if (-not (@($manifestData.components | Where-Object name -eq $BundledBy))) {
            throw "BundledBy component is not present in the manifest: $BundledBy"
        }
        if (-not [string]::IsNullOrWhiteSpace($PackageSource) -or
            -not [string]::IsNullOrWhiteSpace($PackageSha256) -or
            -not [string]::IsNullOrWhiteSpace($PackageFile)) {
            throw 'Bundled components cannot specify a separate package or hash'
        }
        $component | Add-Member -NotePropertyName bundledBy -NotePropertyValue $BundledBy -Force
        foreach ($property in @('packageSource', 'package', 'sha256', 'sha1')) {
            if ($component.PSObject.Properties.Name -contains $property) {
                $component.PSObject.Properties.Remove($property)
            }
        }
    } else {
        if ([string]::IsNullOrWhiteSpace($PackageSource)) {
            throw 'PackageSource is required for a non-bundled component'
        }
        if ($PackageSha256 -notmatch '^[0-9A-Fa-f]{64}$') {
            throw 'PackageSha256 must contain exactly 64 hexadecimal characters'
        }
        $packageUri = Get-HttpsUri $PackageSource 'PackageSource'
        if (-not $AllowCustomSource -and
            $allowedHosts -notcontains $packageUri.Host.ToLowerInvariant()) {
            throw "PackageSource host is not approved for $Name; use -AllowCustomSource explicitly"
        }
        $packageName = [Uri]::UnescapeDataString(
            [IO.Path]::GetFileName($packageUri.AbsolutePath))
        if ($packageName -notmatch '^[A-Za-z0-9][A-Za-z0-9._+-]*$') {
            throw "PackageSource does not contain a safe package filename: $PackageSource"
        }

        $downloadDirectory = Join-Path $candidateDirectory 'downloads'
        New-Item -ItemType Directory -Force -Path $downloadDirectory | Out-Null
        $candidatePackage = Join-Path $downloadDirectory $packageName
        if (-not [string]::IsNullOrWhiteSpace($PackageFile)) {
            $sourcePackage = (Resolve-Path -LiteralPath $PackageFile).Path
            if (-not (Test-Path -LiteralPath $sourcePackage -PathType Leaf)) {
                throw "PackageFile is not a file: $sourcePackage"
            }
            if ((Get-Item -LiteralPath $sourcePackage).Length -gt $MaxDownloadBytes) {
                throw 'Local package exceeds the configured size limit'
            }
            Copy-Item -LiteralPath $sourcePackage -Destination $candidatePackage
        } else {
            $partial = $candidatePackage + '.partial'
            Write-Host "Downloading $Name $Version from $PackageSource..."
            try {
                Invoke-BoundedDownload $PackageSource $partial $MaxDownloadBytes $allowedHosts ([bool]$AllowCustomSource)
                Move-Item -LiteralPath $partial -Destination $candidatePackage
            }
            finally {
                if (Test-Path -LiteralPath $partial) {
                    Remove-Item -LiteralPath $partial -Force
                }
            }
        }

        $actualHash = Get-Sha256Hex $candidatePackage
        $expectedHash = $PackageSha256.ToLowerInvariant()
        if ($actualHash -ne $expectedHash) {
            Remove-Item -LiteralPath $candidatePackage -Force
            throw "SHA-256 mismatch for $packageName. Expected $expectedHash, got $actualHash"
        }
        if ($IncludeBundled) {
            if ($bundledChildren.Count -eq 0) {
                throw "Component has no bundled children to validate: $Name"
            }
            $verifiedBundledVersions = Get-BundledVersionsFromPackage $candidatePackage $candidateDirectory
            if ($Name -eq 'gcc' -and
                [string]$verifiedBundledVersions.Versions['gcc'] -ne $Version) {
                throw 'Requested GCC version does not match the verified package version evidence'
            }
            foreach ($child in $bundledChildren) {
                if (-not $verifiedBundledVersions.Versions.Contains([string]$child.name)) {
                    throw "Verified package has no supported version evidence for $($child.name)"
                }
            }
        }

        $component | Add-Member -NotePropertyName packageSource -NotePropertyValue $PackageSource -Force
        $component | Add-Member -NotePropertyName package -NotePropertyValue $packageName -Force
        $component | Add-Member -NotePropertyName sha256 -NotePropertyValue $actualHash -Force
        if ($component.PSObject.Properties.Name -contains 'sha1') {
            $component.PSObject.Properties.Remove('sha1')
        }
        foreach ($property in @('releaseStatus', 'releaseNote')) {
            if ($component.PSObject.Properties.Name -contains $property) {
                $component.PSObject.Properties.Remove($property)
            }
        }
        $packageRecord = [ordered]@{
            filename = $packageName
            sha256 = $actualHash
            localPath = $candidatePackage
        }
    }

    $preparedAt = [DateTime]::UtcNow.ToString('yyyy-MM-ddTHH:mm:ssZ')
    $component | Add-Member -NotePropertyName version -NotePropertyValue $Version -Force
    $component | Add-Member -NotePropertyName officialSource -NotePropertyValue $OfficialSource -Force
    $component | Add-Member -NotePropertyName updateStatus -NotePropertyValue 'pending-validation' -Force
    $component | Add-Member -NotePropertyName candidatePreparedAt -NotePropertyValue $preparedAt -Force
    if ($null -ne $verifiedBundledVersions) {
        foreach ($child in $bundledChildren) {
            $child | Add-Member -NotePropertyName version -NotePropertyValue (
                [string]$verifiedBundledVersions.Versions[[string]$child.name]) -Force
            $child | Add-Member -NotePropertyName updateStatus -NotePropertyValue 'pending-validation' -Force
            $child | Add-Member -NotePropertyName candidatePreparedAt -NotePropertyValue $preparedAt -Force
        }
    }
    Write-Manifest $candidatePath $manifestData

    $record = [ordered]@{
        schemaVersion = 1
        preparedAt = $preparedAt
        component = $Name
        previousVersion = $oldVersion
        candidateVersion = $Version
        officialSource = $OfficialSource
        bundledBy = if ($BundledBy) { $BundledBy } else { $null }
        package = $packageRecord
        bundledVersions = if ($null -ne $verifiedBundledVersions) {
            $verifiedBundledVersions.Versions
        } else {
            $null
        }
        candidateManifest = $candidatePath
        requiredValidation = @(
            'Bootstrap a new isolated environment from candidateManifest',
            'Run Debug and Release full CTest with the candidate environment',
            'Run component-specific smoke and acceptance checks',
            'Promote only after every check passes'
        )
    }
    Write-Manifest (Join-Path $candidateDirectory 'update-record.json') $record

    Write-Output "Candidate prepared: $Name $oldVersion -> $Version"
    Write-Output "Manifest: $candidatePath"
    Write-Output "Audit record: $(Join-Path $candidateDirectory 'update-record.json')"
    Write-Output 'No active environment or manifest was modified.'
    return
}

$candidate = Read-Manifest $CandidateManifest
$active = Read-Manifest $Manifest
$pending = @($candidate.Data.components | Where-Object {
    $_.PSObject.Properties.Name -contains 'updateStatus' -and
    [string]$_.updateStatus -eq 'pending-validation'
})
if ($pending.Count -eq 0) {
    throw 'Candidate manifest has no pending component updates to promote'
}
if (@($candidate.Data.components).Count -ne @($active.Data.components).Count) {
    throw 'Candidate manifest changed the managed component set'
}
$pendingNames = @($pending | ForEach-Object { [string]$_.name })
$candidateDirectory = Split-Path -Parent $candidate.Path
$verifiedPromotionVersions = @{}
foreach ($component in $candidate.Data.components) {
    if ($pendingNames -contains [string]$component.name) {
        if ($component.PSObject.Properties.Name -contains 'bundledBy') {
            $activeBundle = @($active.Data.components |
                Where-Object name -eq $component.name) | Select-Object -First 1
            if ([string]$component.version -ne [string]$activeBundle.version) {
                $parentName = [string]$component.bundledBy
                if ($pendingNames -notcontains $parentName) {
                    throw "Bundled version change requires its parent in the same candidate: $parentName"
                }
                if (-not $verifiedPromotionVersions.ContainsKey($parentName)) {
                    $parent = @($candidate.Data.components |
                        Where-Object name -eq $parentName) | Select-Object -First 1
                    if (-not ($parent.PSObject.Properties.Name -contains 'sha256') -or
                        [string]$parent.sha256 -notmatch '^[0-9a-f]{64}$' -or
                        [string]$parent.package -notmatch '^[A-Za-z0-9][A-Za-z0-9._+-]*$') {
                        throw "Verified parent package metadata is incomplete: $parentName"
                    }
                    $parentPackage = Join-Path (
                        Join-Path $candidateDirectory 'downloads') ([string]$parent.package)
                    if (-not (Test-Path -LiteralPath $parentPackage -PathType Leaf) -or
                        (Get-Sha256Hex $parentPackage) -ne ([string]$parent.sha256).ToLowerInvariant()) {
                        throw "Verified parent package is missing or changed: $parentName"
                    }
                    $evidence = Get-BundledVersionsFromPackage $parentPackage $candidateDirectory
                    try {
                        $versions = @{}
                        foreach ($entry in $evidence.Versions.GetEnumerator()) {
                            $versions[[string]$entry.Key] = [string]$entry.Value
                        }
                        $verifiedPromotionVersions[$parentName] = $versions
                    }
                    finally {
                        Remove-Item -LiteralPath $evidence.Root -Recurse -Force
                    }
                }
                $actualVersions = $verifiedPromotionVersions[$parentName]
                if (-not $actualVersions.ContainsKey([string]$component.name) -or
                    $actualVersions[[string]$component.name] -ne [string]$component.version) {
                    throw "Bundled component version lacks verified parent-package evidence: $($component.name)"
                }
            }
        }
        if (-not ($component.PSObject.Properties.Name -contains 'bundledBy') -and
            (-not ($component.PSObject.Properties.Name -contains 'sha256') -or
             [string]$component.sha256 -notmatch '^[0-9a-f]{64}$')) {
            throw "Candidate component has no verified SHA-256: $($component.name)"
        }
        if ($component.PSObject.Properties.Name -contains 'sha256') {
            $candidatePackage = Join-Path (
                Join-Path $candidateDirectory 'downloads') ([string]$component.package)
            if (-not (Test-Path -LiteralPath $candidatePackage -PathType Leaf)) {
                throw "Candidate package is missing for $($component.name): $candidatePackage"
            }
            if ((Get-Sha256Hex $candidatePackage) -ne ([string]$component.sha256).ToLowerInvariant()) {
                throw "Candidate package changed after preparation: $candidatePackage"
            }
        }
    } else {
        $activeComponent = @($active.Data.components |
            Where-Object name -eq $component.name) | Select-Object -First 1
        $candidateText = $component | ConvertTo-Json -Depth 20 -Compress
        $activeText = $activeComponent | ConvertTo-Json -Depth 20 -Compress
        if ($candidateText -cne $activeText) {
            throw "Candidate manifest modified an unmarked component: $($component.name)"
        }
    }
    foreach ($property in @('updateStatus', 'candidatePreparedAt')) {
        if ($component.PSObject.Properties.Name -contains $property) {
            $component.PSObject.Properties.Remove($property)
        }
    }
}

$promotedAt = [DateTime]::UtcNow.ToString('yyyy-MM-ddTHH:mm:ssZ')
$head = Get-GitValue @('rev-parse', 'HEAD')
$status = Get-GitValue @('status', '--porcelain', '--untracked-files=normal')
$candidate.Data | Add-Member -NotePropertyName checkedAt -NotePropertyValue $promotedAt -Force
$candidate.Data | Add-Member -NotePropertyName checkedAgainstCommit -NotePropertyValue $head -Force
$candidate.Data | Add-Member -NotePropertyName workingTreeDirty -NotePropertyValue (-not [string]::IsNullOrEmpty($status)) -Force

$temporary = $active.Path + '.promote.' + [guid]::NewGuid().ToString('N') + '.tmp'
$backup = $active.Path + '.before-promote.' + [guid]::NewGuid().ToString('N') + '.tmp'
try {
    Write-Manifest $temporary $candidate.Data
    [IO.File]::Replace($temporary, $active.Path, $backup)
    if (Test-Path -LiteralPath $backup) {
        Remove-Item -LiteralPath $backup -Force
    }
}
finally {
    if (Test-Path -LiteralPath $temporary) {
        Remove-Item -LiteralPath $temporary -Force
    }
    if (Test-Path -LiteralPath $backup) {
        Remove-Item -LiteralPath $backup -Force
    }
}

Write-Output "Promoted $($pending.Count) validated component update(s)."
Write-Output "Active manifest: $($active.Path)"
Write-Output "Checked at: $promotedAt"
Write-Output "Source commit: $head"
