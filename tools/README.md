# Tools

PowerShell 7 scripts:

| Script | Purpose |
|---|---|
| `Build.ps1` | Build the solution with MSBuild; `-Test` runs the unit tests |
| `Install.ps1` | Copy the DLL to `%ProgramFiles%\Parity HEVC Extension` and register it (administrator) |
| `Uninstall.ps1` | Unregister, restore previous registrations, remove files (administrator) |
| `Show-WicDecoders.ps1` | List WIC decoders for HEIF and which one opens a given file |
| `New-TestImages.ps1` | Regenerate the test pictures in `tests/data` (needs ImageMagick, Parity, and FFmpeg with libx265) |