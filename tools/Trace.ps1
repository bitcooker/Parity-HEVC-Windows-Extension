#Requires -Version 7
#Requires -RunAsAdministrator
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
#>
[CmdletBinding(DefaultParameterSetName = 'Wait')]
param(
    [Parameter(ParameterSetName = 'Wait')]
    [int] $Seconds = 30,

    [Parameter(ParameterSetName = 'Command', Mandatory)]
    [scriptblock] $Command,

    [string] $OutputFile = (Join-Path ([IO.Path]::GetTempPath()) 'parity-hevc.etl')
)

$ErrorActionPreference = 'Stop'
$provider = '{397fcabf-59de-5b48-244b-aa2307f3a1b9}'
$session = 'ParityHevcExtension'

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

$events = @(Get-WinEvent -Path $OutputFile -Oldest -ErrorAction SilentlyContinue)
if ($events.Count -eq 0) {
    Write-Host "No events recorded. Trace file: $OutputFile"
    return
}
$events | ForEach-Object {
    $xml = [xml]$_.ToXml()
    $fields = @($xml.Event.EventData.Data | ForEach-Object { "$($_.Name)=$($_.'#text')" }) -join ' '
    [pscustomobject]@{
        Time    = $_.TimeCreated.ToString('HH:mm:ss.fff')
        Process = $_.ProcessId
        Event   = $(if ($_.TaskDisplayName) { $_.TaskDisplayName } else { $xml.Event.System.Task })
        Fields  = $fields
    }
} | Format-Table -AutoSize -Wrap
Write-Host "$($events.Count) event(s). Trace file: $OutputFile"
