#Requires -Version 7
#Requires -RunAsAdministrator
<#
.SYNOPSIS
    Unregisters ParityHeif.dll and removes the installed files.

.DESCRIPTION
    Calls DllUnregisterServer through regsvr32, which removes only the extension's own registry
    entries. If the DLL is missing, the entries are removed directly. Files still loaded by a running
    process are deleted at the next restart.

.EXAMPLE
    tools/Uninstall.ps1
#>
[CmdletBinding()]
param()

$ErrorActionPreference = 'Stop'
$installDir = Join-Path $env:ProgramFiles 'Parity HEVC Extension'
$dll = Join-Path $installDir 'ParityHeif.dll'
$decoderClsid = '{01A2A678-39F4-7F68-BF75-934BA23ECA9E}'
$decoderCategory = '{7ED96837-96F0-4812-B211-F13C24117ED3}'

if (Test-Path $dll) {
    $regsvr32 = Join-Path $env:SystemRoot 'System32\regsvr32.exe'
    $process = Start-Process $regsvr32 -ArgumentList "/u /s `"$dll`"" -Wait -PassThru -NoNewWindow
    if ($process.ExitCode -ne 0) {
        throw "regsvr32 failed to unregister $dll (exit code $($process.ExitCode))."
    }
}
else {
    Write-Warning "$dll not found; removing its registry entries directly."
    foreach ($key in "HKLM:\SOFTWARE\Classes\CLSID\$decoderCategory\Instance\$decoderClsid",
                     "HKLM:\SOFTWARE\Classes\CLSID\$decoderClsid") {
        if (Test-Path $key) {
            Remove-Item $key -Recurse -Force
        }
    }
}

if (Test-Path $installDir) {
    Add-Type -Namespace ParityHevc -Name NativeMethods -MemberDefinition @'
[DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
public static extern bool MoveFileEx(string existingFileName, string newFileName, int flags);
'@
    $moveFileDelayUntilReboot = 0x4
    $pending = $false
    foreach ($file in Get-ChildItem -Path $installDir -File) {
        try {
            Remove-Item $file.FullName -Force
        }
        catch {
            if (-not [ParityHevc.NativeMethods]::MoveFileEx($file.FullName, $null, $moveFileDelayUntilReboot)) {
                throw "Cannot remove $($file.FullName): $($_.Exception.Message)"
            }
            $pending = $true
        }
    }
    if ($pending) {
        [void][ParityHevc.NativeMethods]::MoveFileEx($installDir, $null, $moveFileDelayUntilReboot)
        Write-Warning 'Some files are in use and will be deleted at the next restart.'
    }
    else {
        Remove-Item $installDir -Force
    }
}

Write-Host 'Parity HEVC Extension uninstalled.'
