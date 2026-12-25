# Tools

PowerShell 7 scripts:

| Script | Purpose |
|---|---|
| `Build.ps1` | Build the solution with MSBuild; `-Test` runs the unit tests; `-Sanitize` builds everything with AddressSanitizer (also libheif and libde265) into `out\bin\x64\Release-asan` |
| `Fuzz.ps1` | Build and run the libFuzzer targets in `tests/Fuzz` (`-Minutes`, `-Hours`, `-PlateauHours` to stop when coverage stops growing, `-Workers`, `-Reproduce`) |
| `Trace.ps1` | Record and print the extension's ETW events while a command runs or for some seconds (administrator); `-Show file.etl` prints a recorded trace |
| `Run-AppVerifier.ps1` | Run the unit tests and `WicDecodeCheck` under Application Verifier (administrator) |
| `Install.ps1` | Copy the DLLs and `ParityRotate.exe` to `%ProgramFiles%\Parity HEVC Extension` and register them (administrator) |
| `Build-Installer.ps1` | Build the setup, `out\installer\ParityHevcExtensionSetup.exe`, and the MSI (installs the .NET SDK for WiX per user when missing) |
| `Bump-Version.ps1` | Set the release version in `version.txt`, commit and tag it; `-Push` also pushes, which starts the release workflow |
| `Uninstall.ps1` | Unregister, restore previous registrations, remove files (administrator) |
| `Show-WicDecoders.ps1` | List WIC decoders for HEIF and which one opens a given file |
| `New-TestImages.ps1` | Regenerate the test pictures in `tests/data` (needs ImageMagick, Parity, and FFmpeg with libx265) |