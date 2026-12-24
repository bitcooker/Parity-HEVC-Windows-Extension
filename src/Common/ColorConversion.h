#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace parity::heif
{
    // CIE 1931 xy chromaticities of the red, green and blue primaries and the white point.
    struct Chromaticities
    {
        double redX, redY, greenX, greenY, blueX, blueY, whiteX, whiteY;
    };

    // Converts 8-bit pixels described by nclx colour information (ISO/IEC 23091-2 code points) to sRGB.
    // Pictures with BT.709 or unspecified primaries are treated as sRGB already, as viewers do.
    class GamutConverter final
    {
    public:
        // Returns no converter when the pixels are sRGB already or the transfer function is not an SDR
        // curve this class handles (PQ and HLG come with HDR support).
        [[nodiscard]] static std::optional<GamutConverter> ForNclx(int colourPrimaries,
                                                                   int transferCharacteristics,
                                                                   const Chromaticities& primaries);

        // Converts pixels in place. 'bgrx' holds 4 bytes per pixel in B, G, R, X order; X is not changed.
        void ConvertBgrx(uint8_t* bgrx, size_t pixelCount) const noexcept;

    private:
        GamutConverter() = default;

        std::array<float, 256> toLinear_{};
        std::array<float, 9> matrix_{};
        std::array<uint8_t, 4096> toSrgb_{};
    };
}
