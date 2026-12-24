#Requires -Version 7
<#
.SYNOPSIS
    Records the extension's ETW events (provider Parity.HevcExtension) and prints them.

.DESCRIPTION
    Starts an ETW trace session for the provider, then either runs a command or waits while you use
    Explorer, Photos or another program, stops the session and prints the events with their fields.
    The trace file is kept, for example to open in Windows Performance Analyzer. The events hold sizes,
    timings, decoders and error reasons; no file names or picture contents.

.EXAMPLE
    tools/Trace.ps1 -Seconds 30                       # use Explorer or Photos meanwhile
    tools/Trace.ps1 -Command { out\bin\x64\Release\WicDecodeCheck.exe samples }
    tools/Trace.ps1 -Show $env:TEMP\parity-hevc.etl     # print a recorded trace again (no administrator)
#>

# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 bitcooker
[CmdletBinding(DefaultParameterSetName = 'Wait')]
param(
    [Parameter(ParameterSetName = 'Wait')]
    [int] $Seconds = 30,

    [Parameter(ParameterSetName = 'Command', Mandatory)]
    [scriptblock] $Command,

    [Parameter(ParameterSetName = 'Show', Mandatory)]
    [string] $Show,

    [string] $OutputFile = (Join-Path ([IO.Path]::GetTempPath()) 'parity-hevc.etl')
)

$ErrorActionPreference = 'Stop'
$provider = '{397fcabf-59de-5b48-244b-aa2307f3a1b9}'
$session = 'ParityHevcExtension'

# Prints the extension's events from a trace file. tracerpt decodes TraceLogging's self-describing
# events; Get-WinEvent does not.
function Show-Events([string] $etl) {
    $xmlFile = [IO.Path]::ChangeExtension($etl, '.xml')
    tracerpt $etl -o $xmlFile -of XML -y | Out-Null
    if ($LASTEXITCODE -ne 0) { throw "tracerpt could not read $etl." }
    $events = @(([xml](Get-Content $xmlFile -Raw)).Events.Event |
        Where-Object { $_.System.Provider.Name -eq 'Parity.HevcExtension' })
    $events | ForEach-Object {
        [pscustomobject]@{
            Time    = ([datetimeoffset]$_.System.TimeCreated.SystemTime).DateTime.ToString('HH:mm:ss.fff')
            Process = $_.System.Execution.ProcessID
            Event   = $_.RenderingInfo.Task
            Fields  = @($_.EventData.Data | ForEach-Object { "$($_.Name)=$("$($_.'#text')".Trim())" }) -join ' '
        }
    } | Format-Table -AutoSize -Wrap
    Write-Host "$($events.Count) event(s). Trace file: $etl"
}

if ($Show) {
    Show-Events (Resolve-Path $Show).Path
    return
}

$principal = [Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()
if (-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    throw 'Recording needs an elevated prompt (ETW trace sessions); -Show does not.'
}
logman stop $session -ets 2>$null | Out-Null
Remove-Item $OutputFile -ErrorAction SilentlyContinue
logman start $session -p $provider 0xFFFFFFFFFFFFFFFF 5 -o $OutputFile -ets | Out-Null
if ($LASTEXITCODE -ne 0) { throw "logman could not start the trace session (exit code $LASTEXITCODE)." }
try {
    if ($Command) {
        & $Command | Out-Host
    }
    else {
        Write-Host "Recording for $Seconds s: open HEIC files now."
        Start-Sleep -Seconds $Seconds
    }
}
finally {
    logman stop $session -ets | Out-Null
}

Show-Events $OutputFile
