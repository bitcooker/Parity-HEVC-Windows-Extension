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
`msiexec /i ParityHevcExtension.msi /qn`. Both install `License.txt` (GPL-3.0-or-later) and
`ThirdPartyNotices.txt` (the licences of x265, libheif, libde265 and WIL) into the program
folder; the setup shows the licence, to be accepted, before installing.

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

## GitHub workflows

- **`.github/workflows/installer.yml`** builds the setup on a GitHub Windows runner: it
  builds Release, runs the unit tests (the GPU tests skip themselves on the runner), builds
  the setup and uploads it as the artifact `ParityHevcExtension-setup` (kept 30 days). Run
  it by hand for a test build (Actions > Installer > Run workflow, or
  `gh workflow run installer.yml`). vcpkg's binary cache is kept between runs, so only the
  first run builds the dependencies (about 23 minutes; later runs about 3).
- **`.github/workflows/release.yml`** publishes a release. Set the version in
  `src/WicCodec/Version.h` (and `src/HevcDecoderMft/Version.h`), commit, then push a
  matching tag:

  ```powershell
  git tag v0.2.0
  git push origin v0.2.0
  ```

  It checks that the tag matches `Version.h` and that no such release exists, builds with
  `installer.yml`, and creates the GitHub Release with
  `ParityHevcExtension-<version>-Setup.exe`, `ParityHevcExtension-<version>.msi` and
  `SHA256SUMS.txt`. Each asset is labelled, and the notes (from
  `.github/release-notes.md`) describe each one and how to install, uninstall and verify,
  followed by GitHub's list of changes since the previous release. By hand:
  `gh workflow run release.yml -f tag=v0.2.0`, with `-f draft=true` for a draft that
  creates no tag until it is published.

The repository is private, so artifacts and releases are visible only to its owner and
collaborators: the setup is not published ([docs/legal.md](../docs/legal.md)).