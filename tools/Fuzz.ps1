#Requires -Version 7
<#
.SYNOPSIS
    Builds the libFuzzer targets with AddressSanitizer and fuzzes them.

.DESCRIPTION
    Targets (tests/Fuzz):
      FuzzHeifFile       any input as a HEIF file: open, metadata, thumbnail, decode, scaling (libheif and
                         libde265 are instrumented too)
      FuzzHevcBitstream  the HEVC header parsers: GPU path pictures and video sequence headers
      FuzzMetadata       EXIF and XMP orientation rewriting

    The corpora live in fuzz\corpus\<target> and grow from run to run; on the first run they are seeded
    from tests\data, the first 64 KB of the photos in samples\, and the HEVC decoder input of both.
    Crashes, leaks and timeouts are written to fuzz\crashes\<target>. Both folders are not committed.

.EXAMPLE
    tools/Fuzz.ps1 -Minutes 10               # each target for 10 minutes, one after the other
    tools/Fuzz.ps1 -Target FuzzHeifFile -Hours 24 -Workers 6
    tools/Fuzz.ps1 -Target FuzzHeifFile -PlateauHours 2 -Workers 4   # overnight: until coverage stops growing
    tools/Fuzz.ps1 -Reproduce fuzz\crashes\FuzzHeifFile\crash-1234
#>

# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 bitcooker
[CmdletBinding(DefaultParameterSetName = 'Fuzz')]
param(
    [Parameter(ParameterSetName = 'Fuzz')]
    [ValidateSet('All', 'FuzzHeifFile', 'FuzzHevcBitstream', 'FuzzMetadata')]
    [string] $Target = 'All',

    [Parameter(ParameterSetName = 'Fuzz')]
    [double] $Minutes = 5,

    [Parameter(ParameterSetName = 'Fuzz')]
    [double] $Hours = 0,

    # Parallel fuzzing processes per target.
    [Parameter(ParameterSetName = 'Fuzz')]
    [int] $Workers = 1,

    # Stop a target once its coverage has not grown for this many hours (-Hours or -Minutes is then the
    # upper limit; 24 hours if neither is given).
    [Parameter(ParameterSetName = 'Fuzz')]
    [double] $PlateauHours = 0,

    # Skip building.
    [switch] $NoBuild,

    # Runs one input (a crash file) through the target named by its folder.
    [Parameter(ParameterSetName = 'Reproduce', Mandatory)]
    [string] $Reproduce
)

$ErrorActionPreference = 'Stop'
$repoRoot = Split-Path $PSScriptRoot -Parent
$outDir = Join-Path $repoRoot 'out\bin\x64\Release-asan'
$targets = 'FuzzHeifFile', 'FuzzHevcBitstream', 'FuzzMetadata'

if (-not $NoBuild) {
    & (Join-Path $PSScriptRoot 'Build.ps1') -Sanitize
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    $msbuild = & $vswhere -latest -products * -find 'MSBuild\Current\Bin\amd64\MSBuild.exe' | Select-Object -First 1
    foreach ($name in $targets) {
        & $msbuild (Join-Path $repoRoot "tests\Fuzz\$name\$name.vcxproj") -p:Configuration=Release -p:Platform=x64 `
            -m -nologo -verbosity:minimal
        if ($LASTEXITCODE -ne 0) { throw "Building $name failed." }
    }
}

if ($Reproduce) {
    $path = (Resolve-Path $Reproduce).Path
    $name = Split-Path (Split-Path $path -Parent) -Leaf
    & (Join-Path $outDir "$name.exe") $path
    exit $LASTEXITCODE
}

function Initialize-Corpus([string] $name, [string] $folder) {
    New-Item -ItemType Directory $folder -Force | Out-Null
    if (Get-ChildItem $folder -File | Select-Object -First 1) { return }
    $data = Join-Path $repoRoot 'tests\data'
    $samples = @(Get-ChildItem (Join-Path $repoRoot 'samples') -Include *.heic, *.heif, *.hif -Recurse -ErrorAction SilentlyContinue)
    switch ($name) {
        'FuzzHeifFile' {
            Get-ChildItem $data -Include *.heic, *.avif -Recurse | Copy-Item -Destination $folder
            # The start of real photos holds their complete box structure: EXIF, XMP, grids, thumbnails.
            foreach ($sample in $samples) {
                $bytes = [IO.File]::ReadAllBytes($sample.FullName)
                $length = [Math]::Min($bytes.Length, 64KB)
                [IO.File]::WriteAllBytes((Join-Path $folder "sample-$($sample.BaseName).heic"), $bytes[0..($length - 1)])
            }
        }
        'FuzzHevcBitstream' {
            $files = @(Get-ChildItem $data -Filter *.heic) + $samples | ForEach-Object FullName
            & (Join-Path $outDir 'DecodeBench.exe') --dump-hevc $folder @files | Out-Host
        }
        'FuzzMetadata' {
            # A big-endian TIFF with Orientation 6 behind an Exif item header (selector byte 0), and XMP
            # with the orientation as attribute and as element (selector byte 1).
            $tiff = [byte[]](0x00, 0, 0, 0, 6) + [Text.Encoding]::ASCII.GetBytes("Exif`0`0") +
                [byte[]](0x4D, 0x4D, 0, 0x2A, 0, 0, 0, 8, 0, 1, 0x01, 0x12, 0, 3, 0, 0, 0, 1, 0, 6, 0, 0, 0, 0, 0, 0)
            [IO.File]::WriteAllBytes((Join-Path $folder 'exif'), $tiff)
            $xmp = '<x:xmpmeta xmlns:x="adobe:ns:meta/"><rdf:RDF xmlns:rdf="http://www.w3.org/1999/02/22-rdf-syntax-ns#">' +
                '<rdf:Description xmlns:tiff="http://ns.adobe.com/tiff/1.0/" tiff:Orientation="6"/>' +
                '<rdf:Description><tiff:Orientation>8</tiff:Orientation></rdf:Description></rdf:RDF></x:xmpmeta>'
            [IO.File]::WriteAllBytes((Join-Path $folder 'xmp'), [byte[]](1) + [Text.Encoding]::UTF8.GetBytes($xmp))
        }
    }
}

# Without -Hours or -Minutes, a plateau run is capped at 24 hours.
$limitMinutes = if ($Hours -gt 0) { $Hours * 60 } elseif ($PlateauHours -gt 0 -and -not $PSBoundParameters.ContainsKey('Minutes')) { 24 * 60 } else { $Minutes }
$seconds = [int][Math]::Ceiling($limitMinutes * 60)
$selected = if ($Target -eq 'All') { $targets } else { @($Target) }
$found = 0

# The largest coverage ("ft:", libFuzzer's feature count) any worker has reported so far.
function Get-Coverage([string[]] $logs) {
    $best = 0
    foreach ($log in $logs) {
        # Far back enough to get past the statistics and recommended dictionary printed at the end.
        $line = Get-Content $log -Tail 500 -ErrorAction SilentlyContinue | Select-String 'ft: (\d+)' | Select-Object -Last 1
        if ($line) { $best = [Math]::Max($best, [int]$line.Matches[0].Groups[1].Value) }
    }
    $best
}

foreach ($name in $selected) {
    $corpus = Join-Path $repoRoot "fuzz\corpus\$name"
    $crashes = Join-Path $repoRoot "fuzz\crashes\$name"
    Initialize-Corpus $name $corpus
    New-Item -ItemType Directory $crashes -Force | Out-Null
    $arguments = @(
        "`"$corpus`"",
        "-max_total_time=$seconds",
        '-timeout=30',
        '-rss_limit_mb=4096',
        '-max_len=1048576',
        '-print_final_stats=1',
        # The prefix ends in a backslash: doubled, so that it does not escape the closing quote.
        "`"-artifact_prefix=$crashes\\`""
    )
    if ($name -eq 'FuzzHeifFile') { $arguments += "`"-dict=$(Join-Path $repoRoot 'tests\Fuzz\heif.dict')`"" }

    $plateauText = if ($PlateauHours -gt 0) { ", stopping after $PlateauHours h without new coverage" } else { '' }
    Write-Host "Fuzzing $name for up to $([Math]::Round($seconds / 3600, 2)) h with $Workers worker(s)$plateauText"
    # Separate processes on one corpus (libFuzzer picks up the others' finds), so that this script can
    # watch their coverage and stop them.
    $logs = @()
    $processes = foreach ($worker in 1..$Workers) {
        $log = Join-Path $crashes "fuzz-$worker.log"
        $logs += $log
        Start-Process (Join-Path $outDir "$name.exe") -ArgumentList $arguments -RedirectStandardError $log `
            -RedirectStandardOutput "$log.out" -WindowStyle Hidden -PassThru
    }
    $started = Get-Date
    $lastGrowth = $started
    $coverage = 0
    $lastReport = $started
    try {
        while (@($processes | Where-Object { -not $_.HasExited }).Count -gt 0) {
            Start-Sleep -Seconds 30
            $now = Get-Date
            $current = Get-Coverage $logs
            if ($current -gt $coverage) {
                $coverage = $current
                $lastGrowth = $now
            }
            if (($now - $lastReport).TotalMinutes -ge 10) {
                $lastReport = $now
                Write-Host ("  {0:hh\:mm} elapsed, coverage {1}, last growth {2:N0} min ago" -f ($now - $started),
                    $coverage, ($now - $lastGrowth).TotalMinutes)
            }
            # A worker that found something has stopped; stop the rest too.
            if (@($processes | Where-Object { $_.HasExited -and $_.ExitCode -ne 0 }).Count -gt 0) {
                Write-Host '  A worker stopped with a finding.'
                break
            }
            if ($PlateauHours -gt 0 -and ($now - $lastGrowth).TotalHours -ge $PlateauHours) {
                Write-Host "  Coverage $coverage has not grown for $PlateauHours h: stopping."
                break
            }
        }
    }
    finally {
        $processes | Where-Object { -not $_.HasExited } | ForEach-Object { Stop-Process -Id $_.Id -Force }
        $processes | ForEach-Object { [void]$_.WaitForExit(30000) }
    }
    Write-Host ("  {0}: {1:hh\:mm} fuzzed, final coverage {2}" -f $name, ((Get-Date) - $started), (Get-Coverage $logs))
    $artifacts = @(Get-ChildItem $crashes -File | Where-Object Name -NotLike 'fuzz-*').Count
    $found += $artifacts
    if ($artifacts -eq 0 -and (Get-Coverage $logs) -eq 0) {
        # No coverage and no finding: the fuzzer did not run (bad arguments, missing runtime).
        throw "$name did not start fuzzing. Its log:`n$((Get-Content $logs[0] -Tail 5) -join "`n")"
    }
}
if ($found -gt 0) {
    throw "$found crash, leak or timeout file(s) in fuzz\crashes. Reproduce with tools/Fuzz.ps1 -Reproduce <file>."
}
Write-Host 'No findings.'