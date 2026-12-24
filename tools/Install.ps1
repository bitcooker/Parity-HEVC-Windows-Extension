#Requires -Version 7
#Requires -RunAsAdministrator
<#
.SYNOPSIS
    Installs ParityHeif.dll (WIC decoder) and ParityHevc.dll (Media Foundation HEVC decoder).

.DESCRIPTION
    ParityHevc.dll also becomes the preferred HEVC decoder of the user running this script (HKCU),
    which Microsoft's HEIF decoder, and so Paint, needs; run it from that user's elevated prompt.

    Copies the DLLs (and their PDBs, for debugging inside host processes) to
    "%ProgramFiles%\Parity HEVC Extension" and registers it with regsvr32. A DLL that is still loaded
    by a running process (Explorer, a viewer) cannot be overwritten; it is renamed and removed by the
    next install, and processes that had it loaded keep using the old code until they restart.

.EXAMPLE
    tools/Install.ps1
    tools/Install.ps1 -Configuration Debug
#>

# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 bitcooker
[CmdletBinding()]
param(
    [ValidateSet('Debug', 'Release')]
    [string] $Configuration = 'Release'
)

$ErrorActionPreference = 'Stop'
# The setup (installer\, MSI) installs into the same folder; the scripts must not mix with it.
function Test-MsiInstalled {
    # Windows Installer keeps upgrade codes packed: each GUID part reversed, the last two bytewise.
    $guid = '3216D4AC4036' + '4B0BA79F4D494B6ECF93'
    $packed = (-join $guid.Substring(0, 8)[7..0]) + (-join $guid.Substring(8, 4)[3..0]) +
        (-join $guid.Substring(12, 4)[3..0]) +
        (-join (16..30 | Where-Object { $_ % 2 -eq 0 } | ForEach-Object { $guid[$_ + 1]; $guid[$_] }))
    Test-Path "HKLM:\SOFTWARE\Classes\Installer\UpgradeCodes\$packed"
}
if (Test-MsiInstalled) {
    throw 'Parity HEVC Extension is installed with its setup. Uninstall it from Settings > Apps instead.'
}
$repoRoot = Split-Path $PSScriptRoot -Parent
$buildDir = Join-Path $repoRoot "out\bin\x64\$Configuration"
$installDir = Join-Path $env:ProgramFiles 'Parity HEVC Extension'
$dllNames = 'ParityHeif.dll', 'ParityHevc.dll'

foreach ($dllName in $dllNames) {
    $source = Join-Path $buildDir $dllName
    if (-not (Test-Path $source)) {
        throw "$source not found. Build it first: tools/Build.ps1 -Configuration $Configuration"
    }
}

New-Item -ItemType Directory -Force -Path $installDir | Out-Null
Get-ChildItem -Path $installDir -Filter '*.old' | Remove-Item -Force -ErrorAction SilentlyContinue

foreach ($name in $dllNames + ($dllNames -replace '\.dll$', '.pdb') + 'ParityRotate.exe', 'ParityRotate.pdb') {
    $target = Join-Path $installDir $name
    if (Test-Path $target) {
        try {
            Remove-Item $target -Force
        }
        catch {
            Move-Item $target "$target.$(Get-Date -Format 'yyyyMMddHHmmss').old"
            Write-Warning "$name was in use and has been renamed. Restart programs that use it (for example Explorer) to load the new version."
        }
    }
    $file = Join-Path $buildDir $name
    if (Test-Path $file) {
        Copy-Item $file $target
    }
}

$regsvr32 = Join-Path $env:SystemRoot 'System32\regsvr32.exe'
foreach ($dllName in $dllNames) {
    $dll = Join-Path $installDir $dllName
    $process = Start-Process $regsvr32 -ArgumentList "/s `"$dll`"" -Wait -PassThru -NoNewWindow
    if ($process.ExitCode -ne 0) {
        throw "regsvr32 failed to register $dll (exit code $($process.ExitCode))."
    }
    Write-Host "Installed and registered $dll"
}
Write-Host 'Check with: tools/Show-WicDecoders.ps1'
Write-Host 'Restart Photos, Paint and Photo Viewer (Photos keeps running in the background: end it in Task Manager or sign out) so they pick up the new version.'
