# test-tester-owner-id-check -- run the tester owner-ID PowerShell check of
# docs/usage/tester-image.md under the calling interpreter (issue 3636).
#
# The check wraps the `gh attestation verify ... --format json | ConvertFrom-Json`
# pipeline in `@(( ... ))` so that an empty `[]` result has Count 0 and the check
# throws, even on Windows PowerShell 5.1, where ConvertFrom-Json emits a JSON
# array as one object instead of enumerating it. This script extracts both
# `$att = @(( ... ))` statements from the page, replaces `gh` with a stub that
# prints fixed JSON and sets the exit code, and runs the cases of issue 3636:
#
#   [] with exit 0            -> must throw
#   owner 340303765, exit 0   -> must pass
#   owner 288567244, exit 0   -> must throw
#   non-zero gh exit          -> must throw
#
# It also plants the regression the job guards against: the statement without
# the inner parentheses. On Windows PowerShell 5.1 that mutant silently passes
# the [] case, so a [] case that expects a throw is the assertion that catches
# a regressed page. On PowerShell 7+ the interpreter enumerates arrays itself
# and the mutant is indistinguishable there, so the case is skipped.
#
# Each case runs in a child interpreter process, without this script's
# Set-StrictMode: the documented snippet is meant to run under a default shell.
#
# The CI leg runs this script under Windows PowerShell 5.1
# (.github/workflows/tester-owner-id-ps51.yml). Run it locally with either
# interpreter:
#   powershell -File scripts/ci/tests/test-tester-owner-id-check.ps1
#   pwsh -File scripts/ci/tests/test-tester-owner-id-check.ps1

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$repo = (Resolve-Path (Join-Path $PSScriptRoot (Join-Path '..' (Join-Path '..' '..')))).Path
$docPath = Join-Path (Join-Path (Join-Path $repo 'docs') 'usage') 'tester-image.md'

# --- extract the `$att = @(( ... ))` statements from the page -----------------

$statements = New-Object System.Collections.Generic.List[string]
$current = $null
foreach ($line in (Get-Content -Path $docPath)) {
    if ($null -eq $current) {
        if ($line -match '^\$att = \@\(\(') {
            $current = @($line)
        }
        continue
    }
    $current += $line
    if ($line -match 'Attestation owner-ID verification failed') {
        $statements.Add(($current -join "`n"))
        $current = $null
    }
}
if ($statements.Count -ne 2) {
    throw ("expected 2 `$att statements in {0}, found {1}" -f $docPath, $statements.Count)
}

# --- gh stub and per-case child run -------------------------------------------

$work = Join-Path ([System.IO.Path]::GetTempPath()) ('vmafx-owner-id-' + [Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $work | Out-Null
$childPath = Join-Path $work 'case.ps1'
$payload = Join-Path $work 'attestations.json'
$interpreter = (Get-Process -Id $PID).Path

# The gh stub prints the payload file and sets the exit code; the CHILD-OK
# sentinel on the last line is skipped when the statement throws, which is how
# a case reports "threw" through the child's exit code.
$childPrologue = @(
    'function gh { Get-Content $env:GH_STUB_JSON_FILE; $global:LASTEXITCODE = [int]$env:GH_STUB_EXIT }'
)

function Invoke-Statement {
    param([string]$Statement, [string]$Json, [int]$GhExitCode)
    Set-Content -Path $payload -Value $Json -Encoding Ascii
    $env:GH_STUB_JSON_FILE = $payload
    $env:GH_STUB_EXIT = [string]$GhExitCode
    Set-Content -Path $childPath -Encoding UTF8 -Value (($childPrologue + $Statement + 'Write-Output CHILD-OK') -join "`n")
    $stdoutLog = Join-Path $work 'case-stdout.txt'
    $stderrLog = Join-Path $work 'case-stderr.txt'
    $run = '"' + $interpreter + '" -NoProfile -ExecutionPolicy Bypass -File "' + $childPath + '" > "' + $stdoutLog + '" 2> "' + $stderrLog + '"'
    $null = & cmd /c $run
    return ($LASTEXITCODE -eq 0)
}

try {
    $ownerGood = '[{"verificationResult":{"signature":{"certificate":{"sourceRepositoryOwnerIdentifier":"340303765"}}}}]'
    $ownerStale = '[{"verificationResult":{"signature":{"certificate":{"sourceRepositoryOwnerIdentifier":"288567244"}}}}]'

    $failed = 0
    $index = 0
    foreach ($statement in $statements) {
        $index += 1
        $cases = @(
            @{ Name = 'empty [] with exit 0 throws';        Json = '[]';       GhExit = 0; MustThrow = $true }
            @{ Name = 'owner 340303765 with exit 0 passes'; Json = $ownerGood; GhExit = 0; MustThrow = $false }
            @{ Name = 'owner 288567244 with exit 0 throws'; Json = $ownerStale; GhExit = 0; MustThrow = $true }
            @{ Name = 'gh exit 1 throws';                   Json = $ownerGood; GhExit = 1; MustThrow = $true }
        )
        foreach ($case in $cases) {
            $passed = Invoke-Statement -Statement $statement -Json $case.Json -GhExitCode $case.GhExit
            if ($passed -eq $case.MustThrow) {
                $failed += 1
                Write-Output ("FAIL statement {0}: {1} (passed: {2})" -f $index, $case.Name, $passed)
            } else {
                Write-Output ("ok   statement {0}: {1}" -f $index, $case.Name)
            }
        }
    }

    # --- planted regression: the statement without the inner parentheses -------
    # On Windows PowerShell 5.1 the mutant silently passes the [] case, which is
    # what the `@(( ... ))` wrapper of the page prevents: if the page lost the
    # parentheses, the [] case below would stop throwing and this job would go
    # red. On PowerShell 7+ the interpreter enumerates arrays itself, so the
    # mutant also throws on [] and the case cannot distinguish; skip it there.
    if ($PSVersionTable.PSVersion.Major -le 5) {
        $mutant = $statements[0].Replace('@((gh', '@(gh').Replace('ConvertFrom-Json))', 'ConvertFrom-Json)')
        if ($mutant -eq $statements[0]) {
            throw 'the planted mutation did not change the statement'
        }
        $passed = Invoke-Statement -Statement $mutant -Json '[]' -GhExitCode 0
        if (-not $passed) {
            $failed += 1
            Write-Output 'FAIL planted mutant (no inner parentheses) threw on []: the [] case does not distinguish the parentheses on this interpreter'
        } else {
            Write-Output 'ok   planted mutant (no inner parentheses) passes [] silently on 5.1, so the [] case catches that regression'
        }
    } else {
        Write-Output ('skip planted mutant case: needs Windows PowerShell 5.1, running {0}' -f $PSVersionTable.PSVersion)
    }

    if ($failed -gt 0) {
        throw ("{0} case(s) failed" -f $failed)
    }
    Write-Output 'all owner-ID check cases passed'
} finally {
    Remove-Item 'Env:GH_STUB_JSON_FILE' -ErrorAction SilentlyContinue
    Remove-Item 'Env:GH_STUB_EXIT' -ErrorAction SilentlyContinue
    Remove-Item -Recurse -Force $work -ErrorAction SilentlyContinue
}
