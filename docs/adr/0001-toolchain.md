# 0001: C++20 with Visual Studio, MSBuild, Windows SDK, WRL, WIL and vcpkg

Status: Accepted

## Context

The extension is an in-process COM DLL loaded by Explorer, image viewers and possibly
packaged apps. It must integrate exactly as Windows expects, be fast, and be debuggable
inside those hosts. The goal is the tooling Microsoft recommends for such components.

## Decision

- **Language:** C++20, compiled with MSVC (v143). WIC, Shell and Media Foundation
  extensions are native COM components; Microsoft's documentation and samples for them
  are C++, and Microsoft advises against managed code for in-process shell extensions.
- **Build:** a Visual Studio 2022 solution with MSBuild projects (`.vcxproj`) and shared
  settings in `Directory.Build.props`, the project system that Visual Studio, its
  debugger, AddressSanitizer, libFuzzer and the Windows SDK tooling support first.
- **COM:** WRL (`Microsoft::WRL::RuntimeClass` with `ClassicCom`, `Module<InProc>`),
  part of the Windows SDK and used by Microsoft's samples and PowerToys. It provides class
  factories, `DllGetClassObject` and `DllCanUnloadNow`.
- **Helpers:** WIL (Windows Implementation Libraries, by Microsoft) for RAII handles,
  `HRESULT` error handling (`RETURN_IF_FAILED`, `CATCH_RETURN`) and TraceLogging.
- **Dependencies:** vcpkg in manifest mode, integrated with MSBuild, pinned by a
  baseline; static triplet `x64-windows-static-md`.
- **Tests:** GoogleTest, which Visual Studio's Test Explorer supports directly.
- **Hardening:** `/W4 /WX /permissive- /sdl /guard:cf /Qspectre`, CET shadow-stack
  compatibility, AddressSanitizer builds for testing. `/Qspectre` is passed as a compiler
  switch, so the optional Spectre-mitigated runtime libraries are not required.

## Alternatives considered

- *CMake:* well supported by Visual Studio and used by Parity, but MSBuild is the native
  project system for Windows-only components and needs no extra tool.
- *C++/WinRT for the COM classes:* recommended for Windows Runtime components; for
  classic COM servers WRL needs less code, with class factory helpers included.
- *ATL:* mature, but WRL is its lighter successor for new code.
- *NuGet for WIL:* also supported; vcpkg keeps all dependencies in one manifest.

## Consequences

- Building requires Visual Studio 2022 or its Build Tools with the C++ workload.
- One self-contained DLL; no third-party DLLs are loaded into host processes.
