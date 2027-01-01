#Requires -Version 7
<#
.SYNOPSIS
    Builds the installer: out\installer\ParityHevcExtensionSetup.exe and ParityHevcExtension.msi.

.DESCRIPTION
    Builds the Release binaries (tools/Build.ps1), then the WiX projects in installer\ with the .NET SDK
    (WiX Toolset 5 comes from NuGet). The .NET SDK is taken from PATH or %LOCALAPPDATA%\Microsoft\dotnet,
    and installed there for the current user when missing (no administrator needed).

    ParityHevcExtensionSetup.exe is the full setup: Visual C++ runtime when needed, the MSI, and
    Microsoft's HEIF Image Extension from the Microsoft Store (winget) when missing.
    ParityHevcExtension.msi alone needs the Visual C++ 2015-2022 runtime (x64) installed already.

    The version is the one built into the binaries (version.txt and the build number), checked to agree,
    and is also written to out\installer\version.txt.

.EXAMPLE
    tools/Build-Installer.ps1
    tools/Build-Installer.ps1 -NoBuild      # package the binaries already in out\bin\x64\Release
#>

# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 bitcooker
[CmdletBinding()]
param(
    [switch] $NoBuild
)

$ErrorActionPreference = 'Stop'
$repoRoot = Split-Path $PSScriptRoot -Parent

if (-not $NoBuild) {
    & (Join-Path $PSScriptRoot 'Build.ps1') -Configuration Release
}
$binDir = Join-Path $repoRoot 'out\bin\x64\Release\'
foreach ($name in 'ParityHeif.dll', 'ParityHevc.dll', 'ParityRotate.exe', 'ParitySetupHelper.exe') {
    if (-not (Test-Path (Join-Path $binDir $name))) {
        throw "$name is missing in $binDir; build Release first."
    }
}

# Licence files: installed with the extension (License.txt, ThirdPartyNotices.txt) and shown by the setup
# (License.rtf). The third-party texts come from vcpkg, for the versions actually built.
$staging = Join-Path $repoRoot 'out\installer\staging\'
New-Item -ItemType Directory $staging -Force | Out-Null
$license = Get-Content (Join-Path $repoRoot 'LICENSE') -Raw
Set-Content (Join-Path $staging 'License.txt') $license -NoNewline
$share = Join-Path $repoRoot 'vcpkg_installed\x64-windows-static-md\share'
$notices = [System.Text.StringBuilder]::new()
[void]$notices.AppendLine('Parity HEVC Extension - third-party notices')
[void]$notices.AppendLine('')
[void]$notices.AppendLine('Parity HEVC Extension is licensed under the GNU General Public License, version 3 or later')
[void]$notices.AppendLine('(License.txt). Its binaries contain the components below, statically linked; their licences follow.')
[void]$notices.AppendLine('')
[void]$notices.AppendLine('HEVC (H.265) is covered by patents. Neither this licence nor those below grant rights under other')
[void]$notices.AppendLine('companies'' patents: https://github.com/bitcooker/Parity-HEVC-Windows-Extension/blob/main/docs/legal.md')
foreach ($port in 'x265', 'ffmpeg', 'libheif', 'libde265', 'wil') {
    $spdx = Get-Content (Join-Path $share "$port\vcpkg.spdx.json") -Raw | ConvertFrom-Json
    $package = $spdx.packages | Where-Object name -EQ $port | Select-Object -First 1
    # vcpkg names no licence for FFmpeg: as built here (without --enable-gpl) it is the LGPL.
    $licence = if ($port -eq 'ffmpeg') { 'LGPL-2.1-or-later' } else { $package.licenseConcluded }
    [void]$notices.AppendLine('')
    [void]$notices.AppendLine(('=' * 100))
    [void]$notices.AppendLine("$port $($package.versionInfo -replace '#\d+$') - $licence - $($package.homepage)")
    [void]$notices.AppendLine(('=' * 100))
    [void]$notices.AppendLine('')
    [void]$notices.AppendLine((Get-Content (Join-Path $share "$port\copyright") -Raw).TrimEnd())
}
Set-Content (Join-Path $staging 'ThirdPartyNotices.txt') $notices.ToString() -NoNewline
$rtf = [System.Text.StringBuilder]::new('{\rtf1\ansi\deff0{\fonttbl{\f0\fnil Segoe UI;}}\viewkind4\uc1\pard\f0\fs16 ')
foreach ($line in ($license -split "`r?`n")) {
    [void]$rtf.Append(($line -replace '\\', '\\' -replace '\{', '\{' -replace '\}', '\}')).Append('\par ')
}
[void]$rtf.Append('}')
Set-Content (Join-Path $staging 'License.rtf') $rtf.ToString() -NoNewline -Encoding ascii

# The version of the binaries being packaged, so that the installer can only say what the app says. All
# four must agree, and with version.txt. As 1.2.3.4 for Windows Installer and 1,2,3,4 for Active Setup.
$versions = foreach ($name in 'ParityHeif.dll', 'ParityHevc.dll', 'ParityRotate.exe', 'ParitySetupHelper.exe') {
    [pscustomobject]@{ Name = $name; Version = (Get-Item (Join-Path $binDir $name)).VersionInfo.FileVersion }
}
$version = $versions[0].Version
if (@($versions | Where-Object Version -NE $version).Count -gt 0 -or $version -notmatch '^\d+\.\d+\.\d+\.\d+$') {
    throw "The binaries' versions differ or are missing; rebuild:`n$($versions | Format-Table | Out-String)"
}
$release = (Get-Content (Join-Path $repoRoot 'version.txt') -Raw).Trim()
if (-not $version.StartsWith("$release.")) {
    throw "The binaries are version $version, but version.txt says $release; rebuild."
}
$parts = $version.Split('.')
Write-Host "Packaging version $version"
Set-Content (Join-Path $repoRoot 'out\installer\version.txt') $version

# Visual C++ redistributable of the newest toolset that Visual Studio has.
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vsPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
$redist = Get-ChildItem (Join-Path $vsPath 'VC\Redist\MSVC') -Directory |
    Where-Object Name -Match '^\d+\.\d+\.\d+$' | Sort-Object { [version]$_.Name } | Select-Object -Last 1
$vcRedist = Join-Path $redist.FullName 'vc_redist.x64.exe'
if (-not (Test-Path $vcRedist)) {
    throw "vc_redist.x64.exe not found in $($redist.FullName)."
}
$vcVersion = [version]$redist.Name
if ($vcVersion.Major -ne 14) {
    throw "Unexpected Visual C++ redistributable version $vcVersion."
}

# .NET SDK for WiX.
$dotnet = (Get-Command dotnet -ErrorAction SilentlyContinue)?.Source
if (-not $dotnet) {
    $dotnet = Join-Path $env:LOCALAPPDATA 'Microsoft\dotnet\dotnet.exe'
}
if (-not (Test-Path $dotnet) -or -not (& $dotnet --list-sdks)) {
    Write-Host 'Installing the .NET 8 SDK for the current user...'
    $script = Join-Path ([IO.Path]::GetTempPath()) 'dotnet-install.ps1'
    Invoke-WebRequest https://dot.net/v1/dotnet-install.ps1 -OutFile $script -UseBasicParsing
    & $script -Channel 8.0 -InstallDir (Split-Path $dotnet) -NoPath
}
$env:DOTNET_CLI_TELEMETRY_OPTOUT = '1'

# The bundle builds the MSI through its project reference.
& $dotnet build (Join-Path $repoRoot 'installer\Bundle\Bundle.wixproj') -c Release -nologo -v:minimal `
    "-p:ProductVersion=$version" "-p:ActiveSetupVersion=$($parts -join '%2C')" "-p:BinDir=$binDir" "-p:StagingDir=$staging" `
    "-p:VcRedist=$vcRedist" "-p:VcRedistMinor=$($vcVersion.Minor)" "-p:VcRedistBuild=$($vcVersion.Build)"
if ($LASTEXITCODE -ne 0) {
    throw "The installer build failed with exit code $LASTEXITCODE."
}
$out = Join-Path $repoRoot 'out\installer'
Write-Host "Built $(Join-Path $out 'ParityHevcExtensionSetup.exe') and ParityHevcExtension.msi, version $version"
