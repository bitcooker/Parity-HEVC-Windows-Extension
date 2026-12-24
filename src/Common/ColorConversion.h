// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace parity::heif
{
    // CIE 1931 xy chromaticities of the red, green and blue primaries and the white point.
    struct Chromaticities
    {
        double redX, redY, greenX, greenY, blueX, blueY, whiteX, whiteY;
    };

    // Converts pixels described by nclx colour information (ISO/IEC 23091-2 code points) to sRGB:
    // wide-gamut primaries (Display P3, BT.2020) by a matrix in linear light, and HDR transfer
    // functions (PQ, HLG) by tone mapping to SDR. Pictures with BT.709 or unspecified primaries and an
    // SDR transfer function are treated as sRGB already, as viewers do.
    //
    // Tone mapping follows ITU-R BT.2408 and BT.2390: HDR reference white (203 cd/m2) becomes SDR
    // white, and highlights up to the source peak are compressed into the top with the BT.2390 EETF,
    // applied to each channel in the PQ domain. HLG is shown as on a 1000 cd/m2 display (system gamma
    // 1.2, applied per channel).
    class ColourConverter final
    {
    public:
        static constexpr double kReferenceWhite = 203.0; // cd/m2
        static constexpr double kDefaultPeak = 1000.0;   // cd/m2, when the file does not say

        // Returns no converter when the pixels are sRGB already or the transfer function is not one
        // this class handles. 'peakLuminance' (cd/m2) is the brightest value in PQ content.
        [[nodiscard]] static std::optional<ColourConverter> ForNclx(int colourPrimaries, int transferCharacteristics,
                                                                   const Chromaticities& primaries,
                                                                   double peakLuminance = kDefaultPeak);

        // True when ForNclx would return a converter, without building its tables.
        [[nodiscard]] static bool IsNeeded(int colourPrimaries, int transferCharacteristics,
                                           const Chromaticities& primaries);

        // True for PQ and HLG content, which needs more than 8 bits to show without banding.
        [[nodiscard]] bool IsHdr() const noexcept
        {
            return hdr_;
        }

        // Converts pixels in place. 'bgrx' holds 4 bytes per pixel in B, G, R, X order; X is not changed.
        void ConvertBgrx(uint8_t* bgrx, size_t pixelCount) const noexcept;

        // Converts pixels in place. 'rgbx' holds four 16-bit values per pixel in R, G, B, X order;
        // X is not changed.
        void ConvertRgbx16(uint16_t* rgbx, size_t pixelCount) const noexcept;

    private:
        ColourConverter() = default;

        bool hdr_ = false;
        std::array<float, 9> matrix_{};
        std::array<float, 256> toLinear8_{};
        std::array<uint8_t, 4096> toSrgb8_{};
        std::vector<float> toLinear16_;  // 65536 entries
        std::vector<uint16_t> toSrgb16_; // 65536 entries
    };

    // The transfer functions, exposed for tests. Signals are normalised to [0, 1].
    namespace transfer
    {
        // SMPTE ST 2084 (PQ): signal to cd/m2, and back.
        [[nodiscard]] double PqToNits(double signal) noexcept;
        [[nodiscard]] double NitsToPq(double nits) noexcept;
        // ITU-R BT.2100 HLG: signal to normalised scene light.
        [[nodiscard]] double HlgToScene(double signal) noexcept;
        // BT.2390 EETF: maps cd/m2 up to 'sourcePeak' into at most 'targetPeak'.
        [[nodiscard]] double ToneMap(double nits, double sourcePeak, double targetPeak) noexcept;
    }
}
