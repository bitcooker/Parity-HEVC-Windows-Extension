# Installer

`tools/Build-Installer.ps1` builds two files into `out\installer`:

- **`ParityHevcExtensionSetup.exe`**, the setup to run (a WiX Burn bundle). It installs, in
  order:
  1. the Microsoft Visual C++ 2015-2022 Redistributable (x64), unless the same or a newer
     version is installed already; the DLLs need it, and it stays when the extension is
     removed, since other programs share it;
  2. `ParityHevcExtension.msi`;
  3. Microsoft's HEIF Image Extension from the Microsoft Store (with winget, through
     `ParitySetupHelper.exe`), when the user running the setup does not have it. Paint and
     Photos decode HEIC through it, and saving HEIC uses its encoder. A failure here does
     not stop the setup; the log is `%TEMP%\ParitySetupHelper.log`.
- **`ParityHevcExtension.msi`**, the extension itself, for `msiexec` (it needs the Visual
  C++ runtime installed already).

Both are per machine and need an administrator. Silent install and removal:
`ParityHevcExtensionSetup.exe /quiet` and `/uninstall /quiet`, or
`msiexec /i ParityHevcExtension.msi /qn`.

## What the MSI does

- Copies `ParityHeif.dll`, `ParityHevc.dll` and `ParityRotate.exe` to
  `%ProgramFiles%\Parity HEVC Extension`.
- Registers them through the DLLs' own code, as LocalSystem: `regsvr32 ParityHeif.dll`
  (WIC decoder, Explorer thumbnail and property handlers, rotate commands) and
  `regsvr32 /n /i:machine ParityHevc.dll` (Media Foundation decoder and encoder).
- Makes ParityHevc's decoder and encoder the preferred HEVC transforms of the installing
  user (`regsvr32 /n /i:user`, run as that user), which Paint, Photos and saving HEIC need,
  and of every other user at their next sign-in, through Active Setup
  (`HKLM\SOFTWARE\Microsoft\Active Setup\Installed Components\{A91AC39C-5CCD-4260-9DD6-AC907ABF834A}`).
- Uninstalling unregisters everything and restores what registration replaced, for the
  machine and the user who uninstalls. Other users keep their preferred-transform values,
  which then name classes that no longer exist; Media Foundation ignores them.

Upgrades remove the old version completely first, so any build can replace any other of
the same or an older version. Files in use (Explorer keeps `ParityHeif.dll` loaded) are
handled by Windows Installer: it offers to close the programs, or replaces the files at
the next restart.

An installation made with `tools/Install.ps1` must be removed with `tools/Uninstall.ps1`
first: the MSI refuses to install over it, and the scripts refuse to run while the MSI is
installed.

## Building

WiX Toolset 5 comes from NuGet; `tools/Build-Installer.ps1` installs the .NET SDK it needs
for the current user when it is missing. The version is `src\WicCodec\Version.h`.
`Directory.Build.props` and `Directory.Build.targets` here keep the repository's C++
settings (vcpkg) away from the WiX projects.
