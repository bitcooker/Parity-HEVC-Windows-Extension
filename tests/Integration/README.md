# Integration tests

## WicDecodeCheck

A console program that decodes HEIC files three ways and compares the results:

1. **libheif** directly: the reference decode.
2. **ParityHeif.dll** from the same folder, through its class factory. No installation is
   needed, so it checks the build output, not the installed copy.
3. **WIC's choice**: `CreateDecoderFromFilename`, which uses whichever registered decoder
   WIC picks (ours, Microsoft's, CopyTrans', ...). It reports that decoder's name.

```powershell
out\bin\x64\Release\WicDecodeCheck.exe [--png <folder>] <file or folder>...
```

Folders are searched recursively for `.heic`, `.heif` and `.hif`. Parity's output must be
identical to libheif's, except for wide-gamut nclx pictures, which Parity converts to
sRGB. `--png` saves Parity's output for visual inspection. The exit code is non-zero if
any file fails.

Shell checks (thumbnails, properties) are added in phase 3.
