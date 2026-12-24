param(
    [string]$Repository = 'ecrystal888/crystal-cplus',
    [string]$EnvironmentName = 'public-release',
    [string]$PfxPath,
    [switch]$NoTrigger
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
    throw "GitHub CLI 尚未登录。请先运行并完成浏览器授权：$([Environment]::NewLine)& '$ghPath' auth login"
}

if ([string]::IsNullOrWhiteSpace($PfxPath)) {
    Add-Type -AssemblyName System.Windows.Forms
    $dialog = New-Object System.Windows.Forms.OpenFileDialog
    $dialog.Title = '选择代码签名 PFX 文件'
    $dialog.Filter = 'PFX/Personal Information Exchange (*.pfx;*.p12)|*.pfx;*.p12'
    $dialog.CheckFileExists = $true
    $dialog.Multiselect = $false
    if ($dialog.ShowDialog() -ne [System.Windows.Forms.DialogResult]::OK) {
        throw '已取消选择 PFX 文件。'
    }
    $PfxPath = $dialog.FileName
}

$pfx = (Resolve-Path -LiteralPath $PfxPath).Path
if (-not (Test-Path -LiteralPath $pfx -PathType Leaf)) {
    throw "PFX 文件不存在：$pfx"
}
$securePassword = Read-Host -AsSecureString -Prompt '请输入 PFX 密码（没有密码直接回车）'
$passwordPointer = [Runtime.InteropServices.Marshal]::SecureStringToBSTR(
    $securePassword)
$plainPassword = ''
try {
    $plainPassword = [Runtime.InteropServices.Marshal]::PtrToStringBSTR(
        $passwordPointer)

    $git = Get-Command git.exe -ErrorAction SilentlyContinue
    $openssl = $null
    if ($git) {
        $gitRoot = Split-Path (Split-Path $git.Source -Parent) -Parent
        $candidate = Join-Path $gitRoot 'usr\bin\openssl.exe'
        if (Test-Path -LiteralPath $candidate -PathType Leaf) {
            $openssl = $candidate
        }
    }
    if ($openssl) {
        $env:CRYSTAL_VERIFY_PFX_PASSWORD = $plainPassword
        try {
            & $openssl pkcs12 -in $pfx -noout -passin 'env:CRYSTAL_VERIFY_PFX_PASSWORD' 2>$null
            if ($LASTEXITCODE -ne 0) {
                throw 'PFX 无法打开。请检查密码，或确认文件没有损坏。'
            }
        }
        finally {
            Remove-Item Env:CRYSTAL_VERIFY_PFX_PASSWORD -ErrorAction SilentlyContinue
        }
    } else {
        Write-Host '未找到 Git 自带的 OpenSSL，跳过本地密码预检查；仍会由 GitHub 签名步骤验证。'
    }

    Import-Module PKI
    $certificate = Import-PfxCertificate -FilePath $pfx -CertStoreLocation Cert:\CurrentUser\My -Password $securePassword
    if (-not $certificate) {
        throw 'PFX 无法导入为 Windows 证书。'
    }
    try {
        if (-not $certificate.HasPrivateKey) {
            throw '这个 PFX 没有私钥，不能用于代码签名。'
        }
        $hasCodeSigningUsage = $false
        foreach ($extension in $certificate.Extensions) {
            if ($extension.Oid.Value -eq '2.5.29.37') {
                $usageExtension =
                    [Security.Cryptography.X509Certificates.X509EnhancedKeyUsageExtension]$extension
                foreach ($usage in $usageExtension.EnhancedKeyUsageList) {
                    if ($usage.Value -eq '1.3.6.1.5.5.7.3.3') {
                        $hasCodeSigningUsage = $true
                        break
                    }
                }
            }
        }
        if (-not $hasCodeSigningUsage) {
            throw '这个证书不是 Code Signing 证书，缺少用途 1.3.6.1.5.5.7.3.3。请更换为代码签名证书。'
        }
    }
    finally {
        Remove-Item -LiteralPath "Cert:\CurrentUser\My\$($certificate.Thumbprint)" -Force -ErrorAction SilentlyContinue
    }

    $pfxBase64 = [Convert]::ToBase64String(
        [IO.File]::ReadAllBytes($pfx))
    $pfxBase64 | & $ghPath secret set CRYSTAL_SIGNING_PFX_BASE64 --env $EnvironmentName --repo $Repository
    if ($LASTEXITCODE -ne 0) {
        throw '上传 CRYSTAL_SIGNING_PFX_BASE64 失败。'
    }

    if ([string]::IsNullOrEmpty($plainPassword)) {
        & $ghPath secret delete CRYSTAL_SIGNING_PFX_PASSWORD --env $EnvironmentName --repo $Repository 2>$null
    } else {
        $plainPassword | & $ghPath secret set CRYSTAL_SIGNING_PFX_PASSWORD --env $EnvironmentName --repo $Repository
        if ($LASTEXITCODE -ne 0) {
            throw '上传 CRYSTAL_SIGNING_PFX_PASSWORD 失败。'
        }
    }

    & $ghPath secret delete CRYSTAL_CPLUS --env $EnvironmentName --repo $Repository 2>$null
    & $ghPath variable delete CRYSTAL_CPLUS --env $EnvironmentName --repo $Repository 2>$null

    Write-Host '签名 Secret 已配置完成。'
    & $ghPath secret list --env $EnvironmentName --repo $Repository

    if (-not $NoTrigger) {
        & $ghPath workflow run release-public.yml --repo $Repository -f version=0.4.0-preview -f confirmation=PUBLIC_RELEASE
        if ($LASTEXITCODE -ne 0) {
            throw '签名 Secret 已保存，但启动公开发行工作流失败。'
        }
        Write-Host '已启动公开发行工作流：'
        & $ghPath run list --workflow release-public.yml --repo $Repository --limit 1
    }
}
finally {
    [Runtime.InteropServices.Marshal]::ZeroFreeBSTR($passwordPointer)
    $plainPassword = $null
    $pfxBase64 = $null
    Remove-Variable securePassword, passwordPointer -ErrorAction SilentlyContinue
}
