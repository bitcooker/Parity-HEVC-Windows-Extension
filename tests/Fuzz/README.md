# Fuzz targets

libFuzzer targets, built with AddressSanitizer by `tools/Fuzz.ps1` (not by the normal
solution build). libheif and libde265 are instrumented as well, through the vcpkg triplet
in `triplets/`, so the fuzzer is guided through them too.

| Target | Input | Covers |
|---|---|---|
| `FuzzHeifFile` | any file, as HEIF | libheif parsing and decoding, libde265, metadata, thumbnails, colour conversion, scaling (software decoding only) |
| `FuzzHevcBitstream` | libheif's HEVC decoder input (length-prefixed NAL units) | the parameter-set and slice-header parser of the GPU path |
| `FuzzMetadata` | first byte selects EXIF or XMP | orientation rewriting |

```powershell
tools/Fuzz.ps1 -Minutes 10                         # all targets, one after the other
tools/Fuzz.ps1 -Target FuzzHeifFile -Hours 24 -Workers 6
tools/Fuzz.ps1 -PlateauHours 2 -Workers 4          # each target until 2 h without new coverage (at most 24 h)
tools/Fuzz.ps1 -Reproduce fuzz\crashes\FuzzHeifFile\crash-<hash>
```

Corpora grow in `fuzz\corpus\<target>`; the first run seeds them from `tests\data`, the
first 64 KB of the photos in `samples\` and their HEVC decoder input
(`DecodeBench --dump-hevc`). Findings go to `fuzz\crashes\<target>`. Neither folder is
committed. `heif.dict` lists HEIF box types and brands for `FuzzHeifFile`.

Workers are separate processes on the same corpus; the script reads their coverage
(libFuzzer's `ft:` feature count) from `fuzz\crashes\<target>\fuzz-N.log` every 30 seconds,
reports it every 10 minutes, and with `-PlateauHours` stops once it has not grown for that
long. A worker that finds something stops the others.

The GPU itself is not fuzzed: hostile slice data could reset it, which affects the whole
desktop. Its input is limited to what `FuzzHevcBitstream` accepts.
