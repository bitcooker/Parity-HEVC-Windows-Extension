# libheif and libde265 with AddressSanitizer and the coverage instrumentation libFuzzer uses,
# for tools/Build.ps1 -Sanitize and tools/Fuzz.ps1. Release only: sanitized builds are not debugged.
set(VCPKG_TARGET_ARCHITECTURE x64)
set(VCPKG_CRT_LINKAGE dynamic)
set(VCPKG_LIBRARY_LINKAGE static)
set(VCPKG_BUILD_TYPE release)

set(PARITY_SANITIZE_FLAGS "/fsanitize=address /fsanitize-coverage=inline-8bit-counters /fsanitize-coverage=edge /fsanitize-coverage=trace-cmp /fsanitize-coverage=trace-div")
set(VCPKG_C_FLAGS "${PARITY_SANITIZE_FLAGS}")
set(VCPKG_CXX_FLAGS "${PARITY_SANITIZE_FLAGS}")
# Programs linked during configuration need the runtime that coverage instrumentation calls into.
set(VCPKG_LINKER_FLAGS "sancov.lib")

# FFmpeg's own build does not take these flags; its code is exercised without instrumentation.
if(PORT STREQUAL "ffmpeg")
    unset(VCPKG_C_FLAGS)
    unset(VCPKG_CXX_FLAGS)
    unset(VCPKG_LINKER_FLAGS)
endif()
