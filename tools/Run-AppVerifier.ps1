#Requires -Version 7
#Requires -RunAsAdministrator
<#
.SYNOPSIS
    Runs the unit tests and WicDecodeCheck under Application Verifier and reports its findings.

.DESCRIPTION
    Turns on Application Verifier's basic checks (full page heap, handles, locks, memory, exceptions,
    TLS, thread pool) for UnitTests.exe and WicDecodeCheck.exe, runs them, exports the logs to
    out\appverif, counts errors and turns the checks off again. A verifier stop ends the process when no
    debugger is attached, which shows as a failed run. Needs an elevated prompt: verifier settings live
    in HKLM.

.EXAMPLE
    tools/Run-AppVerifier.ps1
    tools/Run-AppVerifier.ps1 -Photos samples
#>

# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 bitcooker
param(
    [string] $Configuration = 'Release',

    # Folder with extra photos for WicDecodeCheck, in addition to tests\data.
    [string] $Photos
)

$ErrorActionPreference = 'Stop'
$repoRoot = Split-Path $PSScriptRoot -Parent
$outDir = Join-Path $repoRoot "out\bin\x64\$Configuration"
$logDir = Join-Path $repoRoot 'out\appverif'
New-Item -ItemType Directory $logDir -Force | Out-Null
$checks = 'Heaps', 'Handles', 'Locks', 'Memory', 'Exceptions', 'TLS', 'Threadpool'

$runs = @(
    @{ Exe = 'UnitTests.exe'; Arguments = @() }
    @{ Exe = 'WicDecodeCheck.exe'; Arguments = @(Join-Path $repoRoot 'tests\data') + $(if ($Photos) { (Resolve-Path $Photos).Path }) }
    @{ Exe = 'WicDecodeCheck.exe'; Arguments = @('--metadata', (Join-Path $repoRoot 'tests\data')) + $(if ($Photos) { (Resolve-Path $Photos).Path }) }
)

$problems = 0
foreach ($exe in $runs.Exe | Sort-Object -Unique) {
    appverif -delete logs -for $exe | Out-Null
    appverif -enable @checks -for $exe | Out-Null
}
try {
    foreach ($run in $runs) {
        Write-Host "Running $($run.Exe) $($run.Arguments -join ' ')"
        $process = Start-Process (Join-Path $outDir $run.Exe) -ArgumentList $run.Arguments -NoNewWindow -Wait -PassThru `
            -RedirectStandardOutput (Join-Path $logDir "$($run.Exe).out.txt")
        $code = [BitConverter]::ToUInt32([BitConverter]::GetBytes($process.ExitCode), 0)
        Write-Host ("  exit 0x{0:X8}" -f $code)
        if ($code -ge [uint32]3221225472) { $problems++ }  # 0xC0000000 and up: crash or verifier stop
    }
}
finally {
    foreach ($exe in $runs.Exe | Sort-Object -Unique) {
        $log = Join-Path $logDir "$exe.xml"
        appverif -export log -for $exe -with To=$log | Out-Null
        appverif -disable * -for $exe | Out-Null
        if (Test-Path $log) {
            $errors = @(Select-String $log -Pattern 'Severity="Error"').Count
            Write-Host "  $exe : $errors verifier error(s), log $log"
            $problems += $errors
        }
    }
}
if ($problems -gt 0) { throw "Application Verifier found $problems problem(s); see $logDir." }
Write-Host 'Application Verifier: no problems.'
