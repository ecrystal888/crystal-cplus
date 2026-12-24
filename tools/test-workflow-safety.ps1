$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$root = Split-Path -Parent $PSScriptRoot
$workflows = @(
    (Join-Path $root '.github\workflows\release-public.yml'),
    (Join-Path $root '.github\workflows\self-signed-preview.yml')
)

foreach ($workflow in $workflows) {
    if (-not (Test-Path -LiteralPath $workflow -PathType Leaf)) {
        throw "Workflow file is missing: $workflow"
    }
    $text = Get-Content -LiteralPath $workflow -Raw -Encoding UTF8
    if ($text -notmatch '(?m)^permissions:\s*\r?\n\s+contents:\s*read\s*$') {
        throw "Workflow must request read-only contents permission: $workflow"
    }
    if ($text -notmatch '(?m)^\s+persist-credentials:\s*false\s*$') {
        throw "Workflow checkout must disable persisted credentials: $workflow"
    }

    $lines = Get-Content -LiteralPath $workflow -Encoding UTF8
    for ($index = 0; $index -lt $lines.Count; $index++) {
        $line = $lines[$index]
        if ($line -notmatch '\$\{\{\s*inputs\.') {
            continue
        }
        if ($line -notmatch '^\s*[A-Z0-9_]+:\s*\$\{\{\s*inputs\.[A-Za-z0-9_-]+\s*\}\}\s*$') {
            throw ("Untrusted workflow input is not isolated through env at {0}:{1}: {2}" -f
                $workflow, ($index + 1), $line.Trim())
        }
    }
}

Write-Output 'Workflow input safety checks passed.'
