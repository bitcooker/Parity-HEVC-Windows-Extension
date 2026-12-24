#include "Scaling.h"

#include "Parallel.h"

#include <algorithm>
#include <stdexcept>
#include <vector>

namespace parity::heif
{
    namespace
    {
        // Source columns [first, last) that a target column covers.
        struct Span
        {
            uint32_t first;
            uint32_t last;
        };

        std::vector<Span> Spans(uint32_t source, uint32_t target)
        {
            std::vector<Span> spans(target);
            for (uint32_t i = 0; i < target; ++i)
            {
                const auto first = static_cast<uint32_t>(uint64_t{i} * source / target);
                const auto last = static_cast<uint32_t>(uint64_t{i + 1} * source / target);
                spans[i] = {first, std::max(last, first + 1)};
            }
            return spans;
        }

        void ScaleRows(const Picture& source, Picture& target, const std::vector<Span>& columns,
                       const std::vector<Span>& rows, uint32_t firstRow, uint32_t lastRow)
        {
            std::vector<uint64_t> sums(size_t{target.width} * 3);
            for (uint32_t y = firstRow; y < lastRow; ++y)
            {
                std::fill(sums.begin(), sums.end(), uint64_t{0});
                for (uint32_t sy = rows[y].first; sy < rows[y].last; ++sy)
                {
                    const uint8_t* line = source.pixels.data() + size_t{sy} * source.stride;
                    for (uint32_t x = 0; x < target.width; ++x)
                    {
                        uint64_t* sum = sums.data() + size_t{x} * 3;
                        for (uint32_t sx = columns[x].first; sx < columns[x].last; ++sx)
                        {
                            sum[0] += line[sx * 4 + 0];
                            sum[1] += line[sx * 4 + 1];
                            sum[2] += line[sx * 4 + 2];
                        }
                    }
                }
                uint8_t* out = target.pixels.data() + size_t{y} * target.stride;
                const uint32_t height = rows[y].last - rows[y].first;
                for (uint32_t x = 0; x < target.width; ++x)
                {
                    const uint64_t count = uint64_t{height} * (columns[x].last - columns[x].first);
                    const uint64_t* sum = sums.data() + size_t{x} * 3;
                    out[x * 4 + 0] = static_cast<uint8_t>((sum[0] + count / 2) / count);
                    out[x * 4 + 1] = static_cast<uint8_t>((sum[1] + count / 2) / count);
                    out[x * 4 + 2] = static_cast<uint8_t>((sum[2] + count / 2) / count);
                    out[x * 4 + 3] = 0xFF;
                }
            }
        }
    }

    Picture Downscale(const Picture& source, uint32_t width, uint32_t height)
    {
        if (width == 0 || height == 0 || width > source.width || height > source.height)
        {
            throw std::invalid_argument("Downscale: invalid target size");
        }

        Picture target;
        target.width = width;
        target.height = height;
        target.stride = size_t{width} * 4;
        target.pixels.resize(target.stride * height);
        const auto columns = Spans(source.width, width);
        const auto rows = Spans(source.height, height);

        ForEachRowBand(height, source.pixels.size(),
                       [&](uint32_t first, uint32_t last) { ScaleRows(source, target, columns, rows, first, last); });
        return target;
    }

    void DownscalePlane(const uint8_t* source, size_t sourceStride, uint32_t sourceWidth, uint32_t sourceHeight,
                        uint8_t* target, uint32_t targetWidth, uint32_t targetHeight)
    {
        if (targetWidth == 0 || targetHeight == 0 || sourceWidth == 0 || sourceHeight == 0)
        {
            throw std::invalid_argument("DownscalePlane: empty plane");
        }
        // Spans() keeps every span at least one sample wide, so upscaling repeats samples.
        const auto columns = Spans(sourceWidth, targetWidth);
        const auto rows = Spans(sourceHeight, targetHeight);
        ForEachRowBand(targetHeight, sourceStride * sourceHeight, [&](uint32_t firstRow, uint32_t lastRow) {
            std::vector<uint64_t> sums(targetWidth);
            for (uint32_t y = firstRow; y < lastRow; ++y)
            {
                std::fill(sums.begin(), sums.end(), uint64_t{0});
                for (uint32_t sy = rows[y].first; sy < rows[y].last; ++sy)
                {
                    const uint8_t* line = source + size_t{sy} * sourceStride;
                    for (uint32_t x = 0; x < targetWidth; ++x)
                    {
                        for (uint32_t sx = columns[x].first; sx < columns[x].last; ++sx)
                        {
                            sums[x] += line[sx];
                        }
                    }
                }
                uint8_t* out = target + size_t{y} * targetWidth;
                const uint64_t height = rows[y].last - rows[y].first;
                for (uint32_t x = 0; x < targetWidth; ++x)
                {
                    const uint64_t count = height * (columns[x].last - columns[x].first);
                    out[x] = static_cast<uint8_t>((sums[x] + count / 2) / count);
                }
            }
        });
    }
}
