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
[CmdletBinding()]
param(
    [ValidateSet('Debug', 'Release')]
    [string] $Configuration = 'Release',

    # Run the unit tests after a successful build.
    [switch] $Test,

    # Rebuild everything instead of building incrementally.
    [switch] $Rebuild
)

$ErrorActionPreference = 'Stop'
$repoRoot = Split-Path $PSScriptRoot -Parent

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

& $msbuild (Join-Path $repoRoot 'ParityHevcExtension.sln') `
    "-t:$target" "-p:Configuration=$Configuration" '-p:Platform=x64' `
    -m -nologo -verbosity:minimal
if ($LASTEXITCODE -ne 0) {
    throw "Build failed with exit code $LASTEXITCODE."
}

$outDir = Join-Path $repoRoot "out\bin\x64\$Configuration"
Write-Host "Built $(Join-Path $outDir 'ParityHeif.dll')"

if ($Test) {
    & (Join-Path $outDir 'UnitTests.exe')
    if ($LASTEXITCODE -ne 0) {
        throw "Unit tests failed with exit code $LASTEXITCODE."
    }
}
