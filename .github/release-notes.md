HEIC/HEIF photos and HEVC video for Windows without Microsoft's paid HEVC Video Extensions:
Explorer thumbnails and details, Photos, Photo Viewer and Paint open HEIC; Photos and Paint
save HEIC; Explorer's "Rotate right/left" rotate HEIC photos losslessly; video players get an HEVC decoder.

> **Licence:** GNU GPL v3 or later (`License.txt` and `ThirdPartyNotices.txt` are installed
> with it). **Personal use:** HEVC is covered by patents, which the GPL does not license;
> do not pass this build on. See `docs/legal.md`.

## Version

**{{VERSION}}**, build **{{BUILDVERSION}}**. After installing, the same version appears in
Settings > Apps (*Parity HEVC Extension {{BUILDVERSION}}*), in the setup window, and in
the Details of the installed files' properties (`ParityHeif.dll`, `ParityHevc.dll`,
`ParityRotate.exe` in `%ProgramFiles%\Parity HEVC Extension`).
## Assets

| File | What it is | When to use it |
|---|---|---|
| **`{{SETUP}}`** | The setup: installs the Microsoft Visual C++ 2015-2022 Redistributable (x64) when needed, the extension, and Microsoft's HEIF Image Extension from the Microsoft Store when it is missing. | **Use this one.** Run it as administrator; uninstall from Settings > Apps. |
| `{{MSI}}` | The extension alone, as a Windows Installer package. | Scripted or managed installs (`msiexec`, Intune, Group Policy) on machines that already have the Visual C++ 2015-2022 Redistributable (x64). Installs neither the runtime nor the HEIF Image Extension. |
| Source code (zip, tar.gz) | GitHub's archive of the repository at this release. | The complete source under the GPL; build it with `tools/Build-Installer.ps1` (see README). |
| `SHA256SUMS.txt` | SHA-256 checksums of the two files above. | Checking a download: `Get-FileHash <file>` in PowerShell, or `sha256sum -c SHA256SUMS.txt`. |

The files are not code-signed, so Windows SmartScreen may warn before running the setup
("More info" > "Run anyway").

## Installing

1. Download **`{{SETUP}}`** and run it; Windows asks for administrator rights.
2. Nothing needs to be closed. Programs that were already running (Explorer, Photos, browsers)
   keep using what they had until restarted; sign out and in to switch them all at once.

Every user account of the PC is set up at its next sign-in. Silent installation:
`{{SETUP}} /quiet` (setup), or `msiexec /i {{MSI}} /qn` (MSI, with the runtime installed).

A newer version installs over an older one directly. An installation made with
`tools/Install.ps1` from the repository must be removed with `tools/Uninstall.ps1` first.

## Uninstalling

Settings > Apps > Installed apps > **Parity HEVC Extension** > Uninstall, or
`{{SETUP}} /uninstall /quiet`. This removes the extension and restores what it changed;
the Visual C++ runtime and the HEIF Image Extension stay, since other programs use them.
Details: `installer/README.md`.

## Requirements

64-bit Windows 10 or 11. A GPU with HEVC decoding (such as Intel Iris Xe) speeds up large
photos and video; without one, decoding runs on the CPU.

## Checksums (SHA-256)

```
{{CHECKSUMS}}
```
