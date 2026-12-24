# Unit tests

GoogleTest tests for `src/Common` and the codec classes, using the generated HEIC files in
[tests/data](../data/README.md), which the build copies to `testdata` next to the test
executable. Run from Visual Studio's Test Explorer, `tools/Build.ps1 -Test`, or
`out\bin\x64\<Configuration>\UnitTests.exe`.

The GPU tests compare Direct3D 11 Video decoding with libde265 and are skipped on machines
without a GPU that decodes HEVC.

The codec tests load `ParityHeif.dll` from the output folder without registering it.
Registration tests redirect `HKEY_LOCAL_MACHINE` to a scratch key under
`HKCU\Software\ParityHevcExtensionTests` (`RegOverridePredefKey`), so they need no
administrator rights and leave the machine's registration untouched.