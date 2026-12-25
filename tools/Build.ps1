#Requires -Version 7
<#
.SYNOPSIS
    Builds ParityHevcExtension.sln and optionally runs the unit tests.

.DESCRIPTION
    Finds Visual Studio 2022 (or its Build Tools) with the C++ workload, and builds the solution with
    MSBuild. vcpkg installs the dependencies from vcpkg.json on the first build; it is taken from
    VCPKG_ROOT, or else the copy bundled with Visual Studio is used.

.EXAMPLE
    tools/Build.ps1
    tools/Build.ps1 -Configuration Debug -Test
#>

# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 bitcooker
[CmdletBinding()]
param(
    [ValidateSet('Debug', 'Release')]
    [string] $Configuration = 'Release',

    # Run the unit tests after a successful build.
    [switch] $Test,

    # Rebuild everything instead of building incrementally.
    [switch] $Rebuild,

    # AddressSanitizer build of everything, with libheif and libde265 instrumented too (Release only,
    # output in out\bin\x64\Release-asan). The first one builds the dependencies, which takes minutes.
    [switch] $Sanitize
)

$ErrorActionPreference = 'Stop'
$repoRoot = Split-Path $PSScriptRoot -Parent
if ($Sanitize -and $Configuration -ne 'Release') {
    throw '-Sanitize builds Release only.'
}

function Find-MSBuild {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path $vswhere)) {
        throw 'Visual Studio 2022 or Build Tools 2022 is not installed (vswhere.exe not found).'
    }
    $msbuild = & $vswhere -latest -products * -version '[17.10,' `
        -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 `
        -find 'MSBuild\Current\Bin\amd64\MSBuild.exe' | Select-Object -First 1
    if (-not $msbuild) {
        throw 'No Visual Studio 17.10 or later with the "Desktop development with C++" workload was found.'
    }
    $msbuild
}

$msbuild = Find-MSBuild
$target = if ($Rebuild) { 'Rebuild' } else { 'Build' }
$sanitizeArgs = if ($Sanitize) { @('-p:ParitySanitize=true') } else { @() }

# The build number (the fourth part of the version): the number of commits up to HEAD, so that builds of
# one commit carry the same number everywhere and later commits higher ones. The rest is version.txt.
$buildNumber = 0
$count = git -C $repoRoot rev-list --count HEAD 2>$null
if ($LASTEXITCODE -eq 0 -and "$count" -match '^\d+$') {
    $buildNumber = [int]"$count"
    if ((git -C $repoRoot rev-parse --is-shallow-repository) -eq 'true') {
        Write-Warning 'Shallow clone: the build number counts only the fetched commits. Fetch the full history.'
    }
}
$version = "$((Get-Content (Join-Path $repoRoot 'version.txt') -Raw).Trim()).$buildNumber"
Write-Host "Building version $version"

& $msbuild (Join-Path $repoRoot 'ParityHevcExtension.sln') `
    "-t:$target" "-p:Configuration=$Configuration" '-p:Platform=x64' "-p:ParityVersionBuild=$buildNumber" $sanitizeArgs `
    -m -nologo -verbosity:minimal
if ($LASTEXITCODE -ne 0) {
    throw "Build failed with exit code $LASTEXITCODE."
}

$outDir = Join-Path $repoRoot "out\bin\x64\$Configuration$(if ($Sanitize) { '-asan' })"
if ($Sanitize) {
    # The sanitized programs load the AddressSanitizer runtime from their own folder.
    $vcRoot = Join-Path (Split-Path $msbuild -Parent) '..\..\..\..\VC\Tools\MSVC'
    $runtime = Get-ChildItem $vcRoot -Directory | Sort-Object Name | Select-Object -Last 1 |
        ForEach-Object { Join-Path $_.FullName 'bin\Hostx64\x64\clang_rt.asan_dynamic-x86_64.dll' }
    $target = Join-Path $outDir (Split-Path $runtime -Leaf)
    if (-not (Test-Path $target) -or (Get-Item $runtime).LastWriteTimeUtc -ne (Get-Item $target).LastWriteTimeUtc) {
        Copy-Item $runtime $outDir  # skipped while a fuzzer or test holds the same version open
    }
}
Write-Host "Built $(Join-Path $outDir 'ParityHeif.dll')"

if ($Test) {
    & (Join-Path $outDir 'UnitTests.exe')
    if ($LASTEXITCODE -ne 0) {
        throw "Unit tests failed with exit code $LASTEXITCODE."
    }
}
