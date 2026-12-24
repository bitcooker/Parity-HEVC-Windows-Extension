# Integration tests

## WicDecodeCheck

A console program that decodes HEIC files three ways and compares the results:

1. **libheif** directly: the reference decode.
2. **ParityHeif.dll** from the same folder, through its class factory. No installation is
   needed, so it checks the build output, not the installed copy.
3. **WIC's choice**: `CreateDecoderFromFilename`, which uses whichever registered decoder
   WIC picks (ours, Microsoft's, CopyTrans', ...). It reports that decoder's name.

```powershell
out\bin\x64\Release\WicDecodeCheck.exe [--png <folder>] [--metadata] [--thumbnail <size>] <file or folder>...
```

Folders are searched recursively for `.heic`, `.heif` and `.hif`. Parity's output must be
identical to libheif's, except for wide-gamut nclx pictures, which Parity converts to
sRGB. `--png` saves Parity's output for visual inspection. The exit code is non-zero if
any file fails. It also reports the size of the colour profile WIC returns.

Two other modes:

- `--metadata` lists the metadata blocks, the query tree and the `System.*` photo
  properties Explorer reads (date taken, camera, exposure, GPS) as Parity's decoder
  exposes them, and the block formats of Microsoft's HEIF decoder for comparison. It
  also shows the embedded thumbnail's size.
- `--thumbnail N` times a thumbnail of N pixels (longest side) through WIC's scaler, the
  way Explorer requests them; with `--png` it saves them.

If the program ends through `std::terminate`, it prints the exception and the stack.

## Test-LowMemory.ps1

Runs `WicDecodeCheck` (or `DecodeBench`) in a job object that caps the process's memory,
once per limit, and reports any run that crashes or hangs instead of failing cleanly:

```powershell
tests\Integration\Test-LowMemory.ps1 samples, tests\data -LimitsMB 64, 128, 256, 512, 1024
```
