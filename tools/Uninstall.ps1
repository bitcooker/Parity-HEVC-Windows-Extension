#Requires -Version 7
#Requires -RunAsAdministrator
<#
.SYNOPSIS
    Unregisters ParityHeif.dll and ParityHevc.dll and removes the installed files.

.DESCRIPTION
    Calls DllUnregisterServer through regsvr32, which removes the extension's own registry entries and
    restores the shell entries it replaced (saved under HKLM\SOFTWARE\Parity\HEVC Extension). If the
    DLL is missing, the same is done directly. ParityHevc.dll's unregistration removes the Media
    Foundation decoder and encoder and restores the user's preferred HEVC decoders and encoders and Explorer's
    rotate commands. Files still loaded by a running process are deleted at the next restart.

.EXAMPLE
    tools/Uninstall.ps1
#>

# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 bitcooker
[CmdletBinding()]
param()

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
$installDir = Join-Path $env:ProgramFiles 'Parity HEVC Extension'
$dll = Join-Path $installDir 'ParityHeif.dll'
$decoderClsid = '{01A2A678-39F4-7F68-BF75-934BA23ECA9E}'
$decoderCategory = '{7ED96837-96F0-4812-B211-F13C24117ED3}'

$videoDll = Join-Path $installDir 'ParityHevc.dll'
if (Test-Path $videoDll) {
    $regsvr32 = Join-Path $env:SystemRoot 'System32\regsvr32.exe'
    $process = Start-Process $regsvr32 -ArgumentList "/u /s `"$videoDll`"" -Wait -PassThru -NoNewWindow
    if ($process.ExitCode -ne 0) {
        throw "regsvr32 failed to unregister $videoDll (exit code $($process.ExitCode))."
    }
}
else {
    # The same steps as ParityHevc.dll's DllUnregisterServer, for its decoder and its encoder.
    $transforms = 'HKLM:\SOFTWARE\Classes\MediaFoundation\Transforms'
    $userTransforms = 'HKCU:\Software\Classes\MediaFoundation\Transforms'
    $classes = @(
        @{ Clsid = '{8E3A6C19-4D27-4B5E-9F08-2C71D4A6B953}'; Category = 'd6c02d4b-6833-45b4-971a-05a4b04bab91'
           Preferred = "$userTransforms\Preferred"; Saved = 'HKCU:\Software\Parity\HEVC Extension\PreferredReplaced' },
        @{ Clsid = '{7779CDE9-0ADE-409E-84D4-3FBE599EFE46}'; Category = 'f79eac7d-e545-4387-bdee-d647d7bde42a'
           Preferred = "$userTransforms\PreferredByOutputType"
           Saved = 'HKCU:\Software\Parity\HEVC Extension\PreferredByOutputTypeReplaced' }
    )
    foreach ($class in $classes) {
        $id = $class.Clsid.Trim('{}')
        foreach ($key in "$transforms\$id", "$transforms\Categories\$($class.Category)\$id",
                         "HKLM:\SOFTWARE\Classes\CLSID\$($class.Clsid)") {
            if (Test-Path $key) {
                Remove-Item $key -Recurse -Force
            }
        }
        foreach ($subtype in '{43564548-0000-0010-8000-00AA00389B71}', '{46435648-0000-0010-8000-00AA00389B71}') {
            $current = (Get-ItemProperty $class.Preferred -Name $subtype -ErrorAction SilentlyContinue).$subtype
            if ($current -eq $class.Clsid) {
                $previous = (Get-ItemProperty $class.Saved -Name $subtype -ErrorAction SilentlyContinue).$subtype
                if ($previous) {
                    Set-ItemProperty $class.Preferred -Name $subtype -Value $previous
                }
                else {
                    Remove-ItemProperty $class.Preferred -Name $subtype
                }
            }
            Remove-ItemProperty $class.Saved -Name $subtype -ErrorAction SilentlyContinue
        }
    }
    $rotateClass = 'HKCU:\Software\Classes\CLSID\{FFE2A43C-56B9-4bf5-9A79-CC6D4285608A}'
    $rotateServer = Get-ItemProperty "$rotateClass\InprocServer32" -ErrorAction SilentlyContinue
    if ($rotateServer.'(default)' -like '*\ParityHeif.dll') {
        Remove-Item $rotateClass -Recurse -Force
    }
}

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
    foreach ($extension in '.heic', '.heif', '.hif') {
        foreach ($verb in 'ParityRotateRight', 'ParityRotateLeft') {
            $key = "HKLM:\SOFTWARE\Classes\SystemFileAssociations\$extension\shell\$verb"
            if (Test-Path $key) {
                Remove-Item $key -Recurse -Force
            }
        }
    }

    # Restore the shell entries DllRegisterServer replaced (the same steps as DllUnregisterServer).
    $state = 'HKLM:\SOFTWARE\Parity\HEVC Extension\Replaced'
    foreach ($record in Get-ChildItem $state -ErrorAction SilentlyContinue) {
        $path = "HKLM:\$($record.GetValue('Key'))"
        $name = $record.GetValue('Value')
        $name = if ($name) { $name } else { '(default)' }
        $current = (Get-ItemProperty $path -Name $name -ErrorAction SilentlyContinue).$name
        if ($current -and $current -eq $record.GetValue('Written')) {
            $previous = $record.GetValue('Previous')
            if ($null -ne $previous) {
                Set-ItemProperty $path -Name $name -Value $previous
            }
            else {
                Remove-ItemProperty $path -Name $name
            }
        }
        $item = Get-Item $path -ErrorAction SilentlyContinue
        if ($record.GetValue('KeyCreated') -eq 1 -and $item -and $item.ValueCount -eq 0 -and $item.SubKeyCount -eq 0) {
            Remove-Item $path
        }
    }
    foreach ($key in $state, 'HKLM:\SOFTWARE\Parity\HEVC Extension', 'HKLM:\SOFTWARE\Parity') {
        $item = Get-Item $key -ErrorAction SilentlyContinue
        if ($item -and ($key -eq $state -or ($item.ValueCount -eq 0 -and $item.SubKeyCount -eq 0))) {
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
            # A loaded DLL (Explorer keeps ParityHeif.dll) cannot be deleted, but it can be renamed: out of
            # the way at once, and deleted at the next restart. [NullString] passes a real NULL; PowerShell
            # turns $null into an empty string.
            $target = $file.FullName
            if ($file.Extension -ne '.old') {
                $target = "$($file.FullName).$(Get-Date -Format 'yyyyMMddHHmmss').old"
                Move-Item $file.FullName $target
            }
            if (-not [ParityHevc.NativeMethods]::MoveFileEx($target, [NullString]::Value, $moveFileDelayUntilReboot)) {
                throw "Cannot remove $target`: $($_.Exception.Message)"
            }
            $pending = $true
        }
    }
    if ($pending) {
        [void][ParityHevc.NativeMethods]::MoveFileEx($installDir, [NullString]::Value, $moveFileDelayUntilReboot)
        Write-Warning 'Some files are in use; they were renamed to *.old and will be deleted at the next restart.'
    }
    else {
        Remove-Item $installDir -Force
    }
}

Write-Host 'Parity HEVC Extension uninstalled.'
