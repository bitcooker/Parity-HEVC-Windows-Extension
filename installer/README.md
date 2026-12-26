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
- **`ParityHevcExtension.msi`**, the package inside the setup. It is not released on its
  own: the setup is what Settings > Apps lists, and installing the MSI by itself over it
  replaces the files but leaves the setup's entry behind, next to the MSI's.

The setup is per machine and needs an administrator. Silent install and removal:
`ParityHevcExtensionSetup.exe /quiet` and `/uninstall /quiet`. It installs `License.txt`
(GPL-3.0-or-later) and `ThirdPartyNotices.txt` (the licences of x265, FFmpeg, libheif,
libde265 and WIL) into the program folder, and shows the licence, to be accepted, before
installing.

## What the MSI does

- Copies `ParityHeif.dll`, `ParityHevc.dll` and `ParityRotate.exe` to
  `%ProgramFiles%\Parity HEVC Extension`.
- Registers them through the DLLs' own code, as LocalSystem: `regsvr32 ParityHeif.dll`
  (WIC decoder, Explorer thumbnail and property handlers) and
  `regsvr32 /n /i:machine ParityHevc.dll` (Media Foundation decoder and encoder).
- Makes ParityHevc's decoder and encoder the preferred HEVC transforms of the installing
  user (`regsvr32 /n /i:user`, run as that user), which Paint, Photos and saving HEIC need,
  and makes that user's Explorer rotate commands lossless for HEIC files; the same for
  every other user at their next sign-in, through Active Setup
  (`HKLM\SOFTWARE\Microsoft\Active Setup\Installed Components\{A91AC39C-5CCD-4260-9DD6-AC907ABF834A}`).
- Uninstalling unregisters everything and restores what registration replaced, for the
  machine and the user who uninstalls (the rotate commands, for every signed-in user).
  Other users keep their preferred-transform values, which then name classes that no
  longer exist; Media Foundation ignores them. For users not signed in, see
  [docs/limitations.md](../docs/limitations.md) about the rotate commands.

Upgrades remove the old version completely first, so any build can replace any other of
the same or an older version.

**Nothing has to be closed.** Explorer, Photos, browsers and players keep the DLLs loaded,
which would make Windows Installer ask to close them (the removal of the old version too)
or restart the PC. So before it looks for files in use, the MSI runs `ParitySetupHelper.exe
--move-aside`: each loaded DLL or program in the install folder is renamed to
`<name>.<number>.replaced`, which Windows allows, and a copy is put back under its name. Running
programs keep the renamed file until they exit; new ones load the new version. The copy
keeps the old installation working if setup stops early, and the renamed files are deleted
by a later setup run or at the next restart. This needs elevation, which the setup has; the
MSI run by hand without it falls back to Windows Installer's usual question.

An installation made with `tools/Install.ps1` must be removed with `tools/Uninstall.ps1`
first: the MSI refuses to install over it, and the scripts refuse to run while the MSI is
installed.

## Building

WiX Toolset 5 comes from NuGet; `tools/Build-Installer.ps1` installs the .NET SDK it needs
for the current user when it is missing. The version is `version.txt` plus the build number (see below).
`Directory.Build.props` and `Directory.Build.targets` here keep the repository's C++
settings (vcpkg) away from the WiX projects.

## GitHub workflows

- **`.github/workflows/installer.yml`** builds the setup on a GitHub Windows runner: it
  builds Release, runs the unit tests (the GPU tests skip themselves on the runner), builds
  the setup and uploads it as the artifact `ParityHevcExtension-setup` (kept 30 days). Run
  it by hand for a test build (Actions > Installer > Run workflow, or
  `gh workflow run installer.yml`). vcpkg's binary cache is kept between runs, so only the
  first run builds the dependencies (about 40 minutes, FFmpeg being the longest; later runs
  about 3).
- **`.github/workflows/release.yml`** publishes a release when a version tag is pushed (see
  below). It creates the GitHub Release with `ParityHevcExtension-<version>.<build>-Setup.exe` and
  `SHA256SUMS.txt`, with short notes (from
  `.github/release-notes.md`): the commit subjects since the previous release and the
  downloads. Commits follow [Conventional Commits](https://www.conventionalcommits.org):
  `feat`, `perf` and `fix` are listed as *New*, *Faster* and *Fixed*; `docs`, `test`,
  `chore`, `ci`, `build`, `style` and `refactor` are left out; anything else, such as a
  subject without a type, is listed under *Other changes*. So write subjects for users. By
  hand: `gh workflow run release.yml -f bump=minor`, with `-f draft=true` for a draft that
  creates no tag until it is published.

## Versioning and releases

The version is **`MAJOR.MINOR.PATCH`** ([Semantic Versioning](https://semver.org)), kept
only in **`version.txt`** at the repository root. Builds add a fourth part, the **build
number**: the number of commits up to the commit built (`tools/Build.ps1` counts them), so
every build of one commit carries the same number, locally and on GitHub, and later commits
higher ones. A version is therefore written like `0.2.0.57`.

| Where | Shows |
|---|---|
| `ParityHeif.dll`, `ParityHevc.dll`, `ParityRotate.exe`, `ParitySetupHelper.exe` (Properties > Details) | `0.2.0.57`, compiled in from `version.txt` and the build number |
| The WIC decoder's registration (`tools/Show-WicDecoders.ps1`) | `0.2.0.57` |
| The setup window, Settings > Apps | `0.2.0.57`: `tools/Build-Installer.ps1` reads it from the built binaries, after checking that all four agree with each other and with `version.txt` |
| The release | Tag `v0.2.0`, title *Parity HEVC Extension 0.2.0*, asset `…-0.2.0.57-Setup.exe`, notes starting *Version 0.2.0.57* |

**Making a release**, either way:

- **On GitHub:** Actions > Release > *Run workflow* > *Run workflow*. Nothing has to be
  typed: it releases the version in `version.txt` if that has no release yet, and otherwise
  the next one (*patch* by default, or *minor* or *major*); an exact version can be given
  instead. If the version changes, the workflow commits `version.txt`
  (*chore: release X.Y.Z*, by github-actions) to the selected branch, builds that commit and
  publishes the release, which creates the tag; a failed build leaves no tag, and the next
  run releases the same version. With *draft*, the release is not published and the tag is
  created only when you publish it.
- **Locally:** `tools/Bump-Version.ps1 0.2.0 -Push` writes `0.2.0` to `version.txt`, commits
  *chore: release 0.2.0* (signed, if Git signs your commits), creates the annotated tag
  `v0.2.0` and pushes both; the pushed tag starts the release workflow. Without `-Push` it
  stops before pushing (`git push --atomic origin HEAD v0.2.0` then).

Either way, the workflow refuses to publish unless the tag matches `version.txt` at the
tagged commit (checked before building) and the built setup and binaries carry that
version (checked after building), so the release, the installer and the installed app
cannot disagree. Pull after a release made on GitHub, since it may have committed
`version.txt`.

Increase MAJOR for incompatible changes, MINOR for new features and PATCH for fixes; Windows
Installer upgrades compare only these three parts, and any build replaces any other of the
same or an older version.

The repository is private, so artifacts and releases are visible only to its owner and
collaborators: the setup is not published ([docs/legal.md](../docs/legal.md)).