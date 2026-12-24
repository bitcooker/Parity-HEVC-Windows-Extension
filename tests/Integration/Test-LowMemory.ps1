#Requires -Version 7
<#
.SYNOPSIS
    Decodes photos under hard memory limits and checks that nothing crashes.

.DESCRIPTION
    Runs WicDecodeCheck (which loads ParityHeif.dll from its folder) inside a Windows job object whose
    process memory is capped, once per limit. Decodes are expected to fail at small limits; they must
    fail with an error (E_OUTOFMEMORY and the like), never with a crash or a hang. A crash shows as an
    NTSTATUS exit code such as 0xC0000005 (access violation) or 0xC0000409 (fail fast).

.EXAMPLE
    tests/Integration/Test-LowMemory.ps1 samples
    tests/Integration/Test-LowMemory.ps1 samples -LimitsMB 48, 96 -Configuration Release-asan
#>

# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 bitcooker
param(
    [Parameter(Mandatory)]
    [string[]] $Path,

    [int[]] $LimitsMB = @(64, 128, 256, 512, 1024),

    [string] $Configuration = 'Release',

    # WicDecodeCheck, or DecodeBench to compare the software and GPU paths.
    [ValidateSet('WicDecodeCheck', 'DecodeBench')]
    [string] $Tool = 'WicDecodeCheck',

    [int] $TimeoutSeconds = 300,

    # Passed to WicDecodeCheck before the paths, for example '--thumbnail', '256'.
    [string[]] $ExtraArguments = @()
)

$ErrorActionPreference = 'Stop'
$repoRoot = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$toolPath = Join-Path $repoRoot "out\bin\x64\$Configuration\$Tool.exe"
if (-not (Test-Path $toolPath)) { throw "$toolPath not found; build first." }

Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class MemoryJob
{
    [StructLayout(LayoutKind.Sequential)]
    struct BasicLimits { public long PerProcessUserTimeLimit, PerJobUserTimeLimit; public uint LimitFlags;
        public UIntPtr MinimumWorkingSetSize, MaximumWorkingSetSize; public uint ActiveProcessLimit;
        public UIntPtr Affinity; public uint PriorityClass, SchedulingClass; }
    [StructLayout(LayoutKind.Sequential)]
    struct IoCounters { public ulong a, b, c, d, e, f; }
    [StructLayout(LayoutKind.Sequential)]
    struct ExtendedLimits { public BasicLimits Basic; public IoCounters Io; public UIntPtr ProcessMemoryLimit,
        JobMemoryLimit, PeakProcessMemoryUsed, PeakJobMemoryUsed; }
    [DllImport("kernel32.dll", SetLastError = true)] static extern IntPtr CreateJobObject(IntPtr a, string name);
    [DllImport("kernel32.dll", SetLastError = true)] static extern bool SetInformationJobObject(IntPtr job, int cls,
        ref ExtendedLimits info, int size);
    [DllImport("kernel32.dll", SetLastError = true)] static extern bool AssignProcessToJobObject(IntPtr job, IntPtr process);

    // A job that caps each process's committed memory and kills its processes when closed.
    public static IntPtr Create(long bytes)
    {
        IntPtr job = CreateJobObject(IntPtr.Zero, null);
        var info = new ExtendedLimits();
        info.Basic.LimitFlags = 0x100 /* PROCESS_MEMORY */ | 0x2000 /* KILL_ON_JOB_CLOSE */;
        info.ProcessMemoryLimit = new UIntPtr((ulong)bytes);
        if (!SetInformationJobObject(job, 9, ref info, Marshal.SizeOf(info)))
            throw new System.ComponentModel.Win32Exception();
        return job;
    }

    public static void Assign(IntPtr job, IntPtr process)
    {
        if (!AssignProcessToJobObject(job, process)) throw new System.ComponentModel.Win32Exception();
    }
}
'@

$crashes = 0
foreach ($limit in $LimitsMB) {
    $job = [MemoryJob]::Create([long]$limit * 1MB)
    $info = [Diagnostics.ProcessStartInfo]::new($toolPath)
    foreach ($a in $ExtraArguments) { $info.ArgumentList.Add($a) }
    foreach ($p in $Path) { $info.ArgumentList.Add((Resolve-Path $p).Path) }
    $info.RedirectStandardOutput = $true
    $info.RedirectStandardError = $true
    $info.UseShellExecute = $false
    $process = [Diagnostics.Process]::Start($info)
    [MemoryJob]::Assign($job, $process.Handle)
    $output = $process.StandardOutput.ReadToEndAsync()
    $errors = $process.StandardError.ReadToEndAsync()
    if (-not $process.WaitForExit($TimeoutSeconds * 1000)) {
        $process.Kill()
        Write-Host ("{0,5} MB: HUNG (killed after {1} s)" -f $limit, $TimeoutSeconds)
        $crashes++
        continue
    }
    $code = [BitConverter]::ToUInt32([BitConverter]::GetBytes($process.ExitCode), 0)
    $lines = $output.Result -split "`r?`n"
    $failed = @($lines | Where-Object { $_ -match 'failed|FAILED' }).Count
    $summary = $lines | Where-Object { $_ -match '^Checked' } | Select-Object -Last 1
    # WicDecodeCheck returns the number of failed files; NTSTATUS codes mean a crash.
    $crashed = $code -ge [uint32]3221225472  # 0xC0000000
    if ($crashed) { $crashes++ }
    Write-Host ("{0,5} MB: exit 0x{1:X8} {2}; {3} failure line(s); {4}" -f $limit, $code,
        $(if ($crashed) { 'CRASHED' } else { 'ok' }), $failed, $summary)
    if ($crashed) {
        $lines | Select-Object -Last 5 | ForEach-Object { Write-Host "        $_" }
        $errors.Result -split "?
" | Select-Object -First 30 | ForEach-Object { Write-Host "        $_" }
    }
}
if ($crashes -gt 0) { throw "$crashes run(s) crashed or hung." }
Write-Host 'No crashes.'
