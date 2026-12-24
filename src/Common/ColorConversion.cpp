// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#include "ColorConversion.h"

#include <algorithm>
#include <cmath>

namespace parity::heif
{
    namespace
    {
        using Matrix = std::array<double, 9>;
        using Vector = std::array<double, 3>;

        constexpr Chromaticities kSrgb{0.640, 0.330, 0.300, 0.600, 0.150, 0.060, 0.3127, 0.3290};

        Matrix Multiply(const Matrix& a, const Matrix& b)
        {
            Matrix result{};
            for (int row = 0; row < 3; ++row)
            {
                for (int column = 0; column < 3; ++column)
                {
                    for (int k = 0; k < 3; ++k)
                    {
                        result[row * 3 + column] += a[row * 3 + k] * b[k * 3 + column];
                    }
                }
            }
            return result;
        }

        Vector Multiply(const Matrix& m, const Vector& v)
        {
            return {m[0] * v[0] + m[1] * v[1] + m[2] * v[2], m[3] * v[0] + m[4] * v[1] + m[5] * v[2],
                    m[6] * v[0] + m[7] * v[1] + m[8] * v[2]};
        }

        std::optional<Matrix> Inverse(const Matrix& m)
        {
            const double det = m[0] * (m[4] * m[8] - m[5] * m[7]) - m[1] * (m[3] * m[8] - m[5] * m[6]) +
                               m[2] * (m[3] * m[7] - m[4] * m[6]);
            if (!std::isfinite(det) || std::abs(det) < 1e-9)
            {
                return std::nullopt;
            }
            return Matrix{
                (m[4] * m[8] - m[5] * m[7]) / det, (m[2] * m[7] - m[1] * m[8]) / det, (m[1] * m[5] - m[2] * m[4]) / det,
                (m[5] * m[6] - m[3] * m[8]) / det, (m[0] * m[8] - m[2] * m[6]) / det, (m[2] * m[3] - m[0] * m[5]) / det,
                (m[3] * m[7] - m[4] * m[6]) / det, (m[1] * m[6] - m[0] * m[7]) / det, (m[0] * m[4] - m[1] * m[3]) / det,
            };
        }

        Vector WhiteXyz(double x, double y)
        {
            return {x / y, 1.0, (1.0 - x - y) / y};
        }

        // Linear RGB to CIE XYZ for the given primaries and white point.
        std::optional<Matrix> RgbToXyz(const Chromaticities& c)
        {
            for (const double y : {c.redY, c.greenY, c.blueY, c.whiteY})
            {
                if (!(y > 1e-6 && y <= 1.0))
                {
                    return std::nullopt;
                }
            }
            const Matrix primaries{
                c.redX / c.redY, c.greenX / c.greenY, c.blueX / c.blueY,
                1.0, 1.0, 1.0,
                (1.0 - c.redX - c.redY) / c.redY, (1.0 - c.greenX - c.greenY) / c.greenY, (1.0 - c.blueX - c.blueY) / c.blueY,
            };
            const auto inverse = Inverse(primaries);
            if (!inverse)
            {
                return std::nullopt;
            }
            const Vector scale = Multiply(*inverse, WhiteXyz(c.whiteX, c.whiteY));
            Matrix result = primaries;
            for (int row = 0; row < 3; ++row)
            {
                for (int column = 0; column < 3; ++column)
                {
                    result[row * 3 + column] *= scale[column];
                }
            }
            return result;
        }

        // Bradford chromatic adaptation from one white point to another, in XYZ.
        Matrix BradfordAdaptation(const Vector& from, const Vector& to)
        {
            constexpr Matrix bradford{0.8951, 0.2664, -0.1614, -0.7502, 1.7135, 0.0367, 0.0389, -0.0685, 1.0296};
            constexpr Matrix bradfordInverse{0.9869929, -0.1470543, 0.1599627, 0.4323053, 0.5183603,
                                             0.0492912, -0.0085287, 0.0400428, 0.9684867};
            const Vector coneFrom = Multiply(bradford, from);
            const Vector coneTo = Multiply(bradford, to);
            const Matrix scale{coneTo[0] / coneFrom[0], 0, 0, 0, coneTo[1] / coneFrom[1], 0, 0, 0, coneTo[2] / coneFrom[2]};
            return Multiply(bradfordInverse, Multiply(scale, bradford));
        }

        bool IsSrgbGamut(const Chromaticities& c)
        {
            constexpr double tolerance = 0.002;
            const auto near = [](double a, double b) { return std::abs(a - b) < tolerance; };
            return near(c.redX, kSrgb.redX) && near(c.redY, kSrgb.redY) && near(c.greenX, kSrgb.greenX) &&
                   near(c.greenY, kSrgb.greenY) && near(c.blueX, kSrgb.blueX) && near(c.blueY, kSrgb.blueY) &&
                   near(c.whiteX, kSrgb.whiteX) && near(c.whiteY, kSrgb.whiteY);
        }

        double SrgbToLinear(double v)
        {
            return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
        }

        double LinearToSrgb(double v)
        {
            return v <= 0.0031308 ? v * 12.92 : 1.055 * std::pow(v, 1.0 / 2.4) - 0.055;
        }

        // Signal to linear light relative to SDR white (1.0) for an nclx transfer characteristic, or
        // nothing for one that is not supported. The BT.709 family is shown like sRGB, as viewers do
        // for still pictures, so that converted and unconverted pictures match in tone.
        using TransferFunction = double (*)(double signal, double peak);

        std::optional<TransferFunction> TransferToLinear(int transfer)
        {
            switch (transfer)
            {
            case 1:  // BT.709
            case 2:  // unspecified
            case 6:  // BT.601
            case 13: // sRGB
            case 14: // BT.2020 10-bit
            case 15: // BT.2020 12-bit
                return [](double v, double) { return SrgbToLinear(v); };
            case 4:
                return [](double v, double) { return std::pow(v, 2.2); };
            case 5:
                return [](double v, double) { return std::pow(v, 2.8); };
            case 8:
                return [](double v, double) { return v; };
            case 16: // PQ
                return [](double v, double peak) {
                    return transfer::ToneMap(transfer::PqToNits(v), peak, ColourConverter::kReferenceWhite) /
                           ColourConverter::kReferenceWhite;
                };
            case 18: // HLG, on a 1000 cd/m2 display
                return [](double v, double) {
                    constexpr double displayPeak = 1000.0;
                    const double nits = displayPeak * std::pow(transfer::HlgToScene(v), 1.2);
                    return transfer::ToneMap(nits, displayPeak, ColourConverter::kReferenceWhite) /
                           ColourConverter::kReferenceWhite;
                };
            default:
                return std::nullopt;
            }
        }
    }

    namespace transfer
    {
        namespace
        {
            constexpr double kM1 = 2610.0 / 16384.0;
            constexpr double kM2 = 2523.0 / 4096.0 * 128.0;
            constexpr double kC1 = 3424.0 / 4096.0;
            constexpr double kC2 = 2413.0 / 4096.0 * 32.0;
            constexpr double kC3 = 2392.0 / 4096.0 * 32.0;
        }

        double PqToNits(double signal) noexcept
        {
            const double p = std::pow(std::clamp(signal, 0.0, 1.0), 1.0 / kM2);
            return 10000.0 * std::pow(std::max(p - kC1, 0.0) / (kC2 - kC3 * p), 1.0 / kM1);
        }

        double NitsToPq(double nits) noexcept
        {
            const double y = std::pow(std::clamp(nits / 10000.0, 0.0, 1.0), kM1);
            return std::pow((kC1 + kC2 * y) / (1.0 + kC3 * y), kM2);
        }

        double HlgToScene(double signal) noexcept
        {
            constexpr double a = 0.17883277;
            constexpr double b = 0.28466892;
            constexpr double c = 0.55991073;
            const double v = std::clamp(signal, 0.0, 1.0);
            return v <= 0.5 ? v * v / 3.0 : (std::exp((v - c) / a) + b) / 12.0;
        }

        double ToneMap(double nits, double sourcePeak, double targetPeak) noexcept
        {
            if (sourcePeak <= targetPeak)
            {
                return std::min(nits, targetPeak);
            }
            // BT.2390 section 5.4, without black level adjustment, in PQ signal normalised to the source.
            const double sourcePq = NitsToPq(sourcePeak);
            const double e1 = std::min(NitsToPq(nits) / sourcePq, 1.0);
            const double maxLuminance = NitsToPq(targetPeak) / sourcePq;
            const double kneeStart = 1.5 * maxLuminance - 0.5;
            double e2 = e1;
            if (e1 >= kneeStart)
            {
                const double t = (e1 - kneeStart) / (1.0 - kneeStart);
                const double t2 = t * t;
                const double t3 = t2 * t;
                e2 = (2 * t3 - 3 * t2 + 1) * kneeStart + (t3 - 2 * t2 + t) * (1.0 - kneeStart) +
                     (-2 * t3 + 3 * t2) * maxLuminance;
            }
            return std::min(PqToNits(e2 * sourcePq), targetPeak);
        }
    }

    bool ColourConverter::IsNeeded(int colourPrimaries, int transferCharacteristics, const Chromaticities& primaries)
    {
        const bool hdr = transferCharacteristics == 16 || transferCharacteristics == 18;
        const bool srgbGamut = colourPrimaries == 1 || colourPrimaries == 2 || IsSrgbGamut(primaries);
        return (hdr || !srgbGamut) && TransferToLinear(transferCharacteristics).has_value() &&
               (srgbGamut || RgbToXyz(primaries).has_value());
    }

    std::optional<ColourConverter> ColourConverter::ForNclx(int colourPrimaries, int transferCharacteristics,
                                                            const Chromaticities& primaries, double peakLuminance)
    {
        constexpr int kBt709 = 1;
        constexpr int kUnspecified = 2;
        const bool hdr = transferCharacteristics == 16 || transferCharacteristics == 18;
        const bool srgbGamut = colourPrimaries == kBt709 || colourPrimaries == kUnspecified || IsSrgbGamut(primaries);
        if (srgbGamut && !hdr)
        {
            return std::nullopt;
        }
        const auto toLinear = TransferToLinear(transferCharacteristics);
        if (!toLinear)
        {
            return std::nullopt;
        }

        Matrix matrix{1, 0, 0, 0, 1, 0, 0, 0, 1};
        if (!srgbGamut)
        {
            const auto sourceToXyz = RgbToXyz(primaries);
            const auto srgbToXyz = RgbToXyz(kSrgb);
            const auto xyzToSrgb = srgbToXyz ? Inverse(*srgbToXyz) : std::nullopt;
            if (!sourceToXyz || !xyzToSrgb)
            {
                return std::nullopt;
            }
            const Matrix adaptation = BradfordAdaptation(WhiteXyz(primaries.whiteX, primaries.whiteY),
                                                         WhiteXyz(kSrgb.whiteX, kSrgb.whiteY));
            matrix = Multiply(*xyzToSrgb, Multiply(adaptation, *sourceToXyz));
        }

        const double peak = peakLuminance > 0 ? peakLuminance : kDefaultPeak;
        ColourConverter converter;
        converter.hdr_ = hdr;
        for (size_t i = 0; i < converter.matrix_.size(); ++i)
        {
            converter.matrix_[i] = static_cast<float>(matrix[i]);
        }
        for (size_t i = 0; i < converter.toLinear8_.size(); ++i)
        {
            converter.toLinear8_[i] = static_cast<float>((*toLinear)(static_cast<double>(i) / 255.0, peak));
        }
        const double last8 = static_cast<double>(converter.toSrgb8_.size() - 1);
        for (size_t i = 0; i < converter.toSrgb8_.size(); ++i)
        {
            converter.toSrgb8_[i] = static_cast<uint8_t>(std::lround(LinearToSrgb(static_cast<double>(i) / last8) * 255.0));
        }
        converter.toLinear16_.resize(65536);
        converter.toSrgb16_.resize(65536);
        for (size_t i = 0; i < 65536; ++i)
        {
            const double value = static_cast<double>(i) / 65535.0;
            converter.toLinear16_[i] = static_cast<float>((*toLinear)(value, peak));
            converter.toSrgb16_[i] = static_cast<uint16_t>(std::lround(LinearToSrgb(value) * 65535.0));
        }
        return converter;
    }

    void ColourConverter::ConvertBgrx(uint8_t* bgrx, size_t pixelCount) const noexcept
    {
        constexpr float last = static_cast<float>(std::tuple_size_v<decltype(toSrgb8_)> - 1);
        const auto encode = [this](float linear) {
            const float clamped = std::clamp(linear, 0.0f, 1.0f);
            return toSrgb8_[static_cast<size_t>(clamped * last + 0.5f)];
        };
        for (size_t i = 0; i < pixelCount; ++i, bgrx += 4)
        {
            const float r = toLinear8_[bgrx[2]];
            const float g = toLinear8_[bgrx[1]];
            const float b = toLinear8_[bgrx[0]];
            bgrx[2] = encode(matrix_[0] * r + matrix_[1] * g + matrix_[2] * b);
            bgrx[1] = encode(matrix_[3] * r + matrix_[4] * g + matrix_[5] * b);
            bgrx[0] = encode(matrix_[6] * r + matrix_[7] * g + matrix_[8] * b);
        }
    }

    void ColourConverter::ConvertRgbx16(uint16_t* rgbx, size_t pixelCount) const noexcept
    {
        const auto encode = [this](float linear) {
            const float clamped = std::clamp(linear, 0.0f, 1.0f);
            return toSrgb16_[static_cast<size_t>(clamped * 65535.0f + 0.5f)];
        };
        for (size_t i = 0; i < pixelCount; ++i, rgbx += 4)
        {
            const float r = toLinear16_[rgbx[0]];
            const float g = toLinear16_[rgbx[1]];
            const float b = toLinear16_[rgbx[2]];
            rgbx[0] = encode(matrix_[0] * r + matrix_[1] * g + matrix_[2] * b);
            rgbx[1] = encode(matrix_[3] * r + matrix_[4] * g + matrix_[5] * b);
            rgbx[2] = encode(matrix_[6] * r + matrix_[7] * g + matrix_[8] * b);
        }
    }
}