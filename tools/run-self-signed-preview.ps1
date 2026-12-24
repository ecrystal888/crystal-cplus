param(
    [string]$Repository = 'ecrystal888/crystal-cplus',
    [string]$Version = '0.4.0-self-signed-preview'
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$ghPath = $null
$ghCommand = Get-Command gh.exe -ErrorAction SilentlyContinue
if ($ghCommand) {
    $ghPath = $ghCommand.Source
} elseif (Test-Path -LiteralPath 'O:\environment\gh\bin\gh.exe' -PathType Leaf) {
    $ghPath = 'O:\environment\gh\bin\gh.exe'
}
if (-not $ghPath) {
    throw '找不到 gh.exe。请先安装 GitHub CLI 并登录。'
}
& $ghPath auth status *> $null
if ($LASTEXITCODE -ne 0) {
    throw "GitHub CLI 未登录。请先运行：& '$ghPath' auth login"
}

function Remove-PreviewCertificates {
    param([Parameter(Mandatory = $true)][string]$StorePath)
    $removed = 0
    $certificates = @(
        Get-ChildItem -LiteralPath $StorePath -ErrorAction SilentlyContinue |
            Where-Object { $_.Subject -eq 'CN=Crystal Cpp IDE Self Signed Preview' }
    )
    foreach ($previewCertificate in $certificates) {
        Remove-Item -LiteralPath "$StorePath\$($previewCertificate.Thumbprint)" -Force -ErrorAction Stop
        $removed++
    }
    return $removed
}

Write-Host '[1/7] 创建独立的自签预览环境...'
$environmentPayload = [ordered]@{
    deployment_branch_policy = [ordered]@{
        protected_branches = $true
        custom_branch_policies = $false
    }
}
$environmentJson = Join-Path $env:TEMP (
    'crystal-preview-environment-' + [guid]::NewGuid().ToString('N') + '.json')
try {
    [IO.File]::WriteAllText(
        $environmentJson,
        ($environmentPayload | ConvertTo-Json -Depth 5),
        (New-Object Text.UTF8Encoding($false)))
    & $ghPath api -X PUT "repos/$Repository/environments/self-signed-preview" --input $environmentJson | Out-Null
    if ($LASTEXITCODE -ne 0) {
        throw '无法创建 self-signed-preview 环境。'
    }
}
finally {
    Remove-Item -LiteralPath $environmentJson -Force -ErrorAction SilentlyContinue
}

Write-Host '[2/7] 清理旧测试证书并生成全新的自签代码签名证书...'
$removedPrivateCertificates = Remove-PreviewCertificates -StorePath 'Cert:\CurrentUser\My'
$certificate = New-SelfSignedCertificate -Type CodeSigningCert -Subject 'CN=Crystal Cpp IDE Self Signed Preview' -FriendlyName 'Crystal Cpp IDE Self Signed Preview' -CertStoreLocation 'Cert:\CurrentUser\My' -KeyExportPolicy Exportable -NotAfter (Get-Date).AddDays(30)
$certificateThumbprint = $certificate.Thumbprint
$securePassword = New-Object Security.SecureString
$randomPassword = [Guid]::NewGuid().ToString('N') + [Guid]::NewGuid().ToString('N')
foreach ($character in $randomPassword.ToCharArray()) {
    $securePassword.AppendChar($character)
}
$securePassword.MakeReadOnly()

$outputRoot = Join-Path (Resolve-Path '.').Path 'out\self-signed-preview\local-certificates'
New-Item -ItemType Directory -Force -Path $outputRoot | Out-Null
$pfxPath = Join-Path $outputRoot 'crystal-local-preview.pfx'
$rootPath = Join-Path $outputRoot 'crystal-local-preview-root.cer'
try {
    Export-PfxCertificate -Cert $certificate -FilePath $pfxPath -Password $securePassword -ChainOption EndEntityCertOnly | Out-Null
    Export-Certificate -Cert $certificate -FilePath $rootPath -Type CERT | Out-Null
}
finally {
    Remove-Item -LiteralPath "Cert:\CurrentUser\My\$certificateThumbprint" -Force -ErrorAction SilentlyContinue
}

Write-Host "[3/7] 已清理 $removedPrivateCertificates 个旧私钥证书；当前测试证书已从本机私钥库移除，无需修改本机信任设置..."

Write-Host '[4/7] 上传仅供自签预览使用的独立 Secret...'
$pfxBase64 = [Convert]::ToBase64String([IO.File]::ReadAllBytes($pfxPath))
$pfxBase64 | & $ghPath secret set CRYSTAL_PREVIEW_PFX_BASE64 --env self-signed-preview --repo $Repository
if ($LASTEXITCODE -ne 0) {
    throw '上传 CRYSTAL_PREVIEW_PFX_BASE64 失败。'
}
$randomPassword | & $ghPath secret set CRYSTAL_PREVIEW_PFX_PASSWORD --env self-signed-preview --repo $Repository
if ($LASTEXITCODE -ne 0) {
    throw '上传 CRYSTAL_PREVIEW_PFX_PASSWORD 失败。'
}

Write-Host '[5/7] 启动自签预览工作流...'
$existingIds = @()
$existingRuns = & $ghPath run list --workflow self-signed-preview.yml --repo $Repository --limit 20 --json databaseId | ConvertFrom-Json
if ($existingRuns) {
    $existingIds = @($existingRuns | ForEach-Object { [long]$_.databaseId })
}
& $ghPath workflow run self-signed-preview.yml --repo $Repository -f version=$Version -f confirmation=SELF_SIGNED_PREVIEW
if ($LASTEXITCODE -ne 0) {
    throw '启动自签预览工作流失败。'
}

$runId = $null
for ($attempt = 0; $attempt -lt 30; $attempt++) {
    Start-Sleep -Seconds 2
    $runs = & $ghPath run list --workflow self-signed-preview.yml --repo $Repository --limit 10 --json databaseId | ConvertFrom-Json
    foreach ($run in @($runs)) {
        if ($existingIds -notcontains [long]$run.databaseId) {
            $runId = [long]$run.databaseId
            break
        }
    }
    if ($null -ne $runId) {
        break
    }
}
if ($null -eq $runId) {
    throw '无法找到刚启动的工作流。请打开 GitHub Actions 页面查看。'
}

Write-Host '[6/7] 等待 GitHub 编译、签名和打包，通常需要约 3-5 分钟...'
& $ghPath run watch $runId --repo $Repository --exit-status --interval 15
if ($LASTEXITCODE -ne 0) {
    throw "自签预览失败。运行地址：https://github.com/$Repository/actions/runs/$runId"
}

Write-Host '[7/7] 下载自签测试包...'
$downloadRoot = Join-Path (
    (Resolve-Path '.').Path) "out\self-signed-preview\download\$runId"
New-Item -ItemType Directory -Force -Path $downloadRoot | Out-Null
& $ghPath run download $runId --repo $Repository --name crystal-cpp-ide-self-signed-preview --dir $downloadRoot
if ($LASTEXITCODE -ne 0) {
    throw '下载自签测试包失败。'
}

Write-Host ''
Write-Host '自签测试包已生成并下载。'
Write-Host "下载目录：$downloadRoot"
Write-Host "根证书：$rootPath"
Write-Host '这个包只用于测试，不能用于正式公开发行。'
Write-Host "运行地址：https://github.com/$Repository/actions/runs/$runId"

Remove-Variable randomPassword, pfxBase64 -ErrorAction SilentlyContinue
