// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#include "HevcStreamDecoder.h"

#include "HevcBitstream.h"

#include <libde265/de265.h>

#include <algorithm>
#include <climits>
#include <cstring>
#include <new>

namespace parity::hevc
{
    namespace
    {
        // Larger pictures are refused: 8K video is 33 megapixels, HEIF tiles are far smaller.
        constexpr uint32_t kMaxPixels = 16384u * 16384u;
        constexpr uint32_t kMaxNalBytes = 64u << 20;
        // A stuck decoder must not loop forever on hostile data.
        constexpr int kMaxDecodeSteps = 100000;

        // A picture this decoder cannot hand on (mixed bit depths, missing planes).
        struct UnusablePicture
        {
        };

        DecodedFrame CopyPicture(const de265_image* image)
        {
            DecodedFrame frame;
            frame.chroma = static_cast<int>(de265_get_chroma_format(image));
            frame.bitDepth = de265_get_bits_per_pixel(image, 0);
            frame.width = static_cast<uint32_t>(std::max(0, de265_get_image_width(image, 0)));
            frame.height = static_cast<uint32_t>(std::max(0, de265_get_image_height(image, 0)));
            frame.timestamp = de265_get_image_PTS(image);
            frame.primaries = static_cast<uint16_t>(de265_get_image_colour_primaries(image));
            frame.transfer = static_cast<uint16_t>(de265_get_image_transfer_characteristics(image));
            frame.matrix = static_cast<uint16_t>(de265_get_image_matrix_coefficients(image));
            frame.fullRange = de265_get_image_full_range_flag(image) != 0;
            const int planes = frame.chroma == 0 ? 1 : 3;
            const size_t bytes = frame.BytesPerSample();
            for (int c = 0; c < planes; ++c)
            {
                // Luma and chroma may differ in bit depth in theory; no real stream does that.
                if (de265_get_bits_per_pixel(image, c) != frame.bitDepth)
                {
                    throw UnusablePicture{};
                }
                int stride = 0;
                const uint8_t* source = de265_get_image_plane(image, c, &stride);
                const int width = de265_get_image_width(image, c);
                const int height = de265_get_image_height(image, c);
                if (source == nullptr || width <= 0 || height <= 0 || stride < width * static_cast<int>(bytes))
                {
                    throw UnusablePicture{};
                }
                const size_t rowBytes = static_cast<size_t>(width) * bytes;
                frame.strides[c] = rowBytes;
                frame.planes[c].resize(rowBytes * static_cast<size_t>(height));
                for (int y = 0; y < height; ++y)
                {
                    std::memcpy(frame.planes[c].data() + rowBytes * y, source + static_cast<size_t>(stride) * y,
                                rowBytes);
                }
                if (c == 1)
                {
                    frame.chromaWidth = static_cast<uint32_t>(width);
                    frame.chromaHeight = static_cast<uint32_t>(height);
                }
            }
            return frame;
        }
    }

    StreamDecoder::StreamDecoder(int threads, std::vector<uint8_t> parameterSets)
        : threads_(threads), parameterSets_(std::move(parameterSets))
    {
        Create();
    }

    StreamDecoder::~StreamDecoder()
    {
        Destroy();
    }

    void StreamDecoder::Create()
    {
        context_ = de265_new_decoder();
        if (context_ == nullptr)
        {
            throw std::bad_alloc();
        }
        de265_security_limits limits = *de265_get_security_limits(context_);
        limits.max_image_size_pixels = kMaxPixels;
        limits.max_NAL_size_bytes = kMaxNalBytes;
        de265_set_security_limits(context_, &limits);
        if (threads_ > 0)
        {
            (void)de265_start_worker_threads(context_, threads_);
        }
        if (!parameterSets_.empty())
        {
            (void)Push(parameterSets_, 0);
        }
    }

    void StreamDecoder::Destroy() noexcept
    {
        if (context_ != nullptr)
        {
            (void)de265_free_decoder(context_);
            context_ = nullptr;
        }
    }

    bool StreamDecoder::Push(std::span<const uint8_t> data, int64_t timestamp)
    {
        if (data.empty() || data.size() > static_cast<size_t>(INT_MAX))
        {
            return false;
        }
        if (context_ == nullptr)
        {
            Create(); // after a drain
        }
        // Lengths are checked first: length-prefixed data can start like a start code.
        if (!IsLengthPrefixed(data))
        {
            if (!de265_isOK(de265_push_data(context_, data.data(), static_cast<int>(data.size()), timestamp, nullptr)))
            {
                return false;
            }
            // The data ends with a complete NAL unit, so it can be decoded without waiting for the next
            // start code. (de265_push_end_of_frame would also end the picture, but then libde265 outputs
            // it at once, skipping the reordering that B-frames need.)
            de265_push_end_of_NAL(context_);
        }
        else
        {
            // NAL units with 4-byte lengths, as in MP4 and HEIF; validated by IsLengthPrefixed.
            size_t position = 0;
            while (position < data.size())
            {
                const uint32_t length = (uint32_t{data[position]} << 24) | (uint32_t{data[position + 1]} << 16) |
                                        (uint32_t{data[position + 2]} << 8) | data[position + 3];
                position += 4;
                if (!de265_isOK(de265_push_NAL(context_, data.data() + position, static_cast<int>(length), timestamp,
                                               nullptr)))
                {
                    return false;
                }
                position += length;
            }
        }
        Continue();
        return true;
    }

    void StreamDecoder::Drain()
    {
        if (context_ == nullptr)
        {
            return;
        }
        // libde265 stays in end-of-stream mode after a flush (it would then skip reordering), so the
        // context is replaced once everything has come out; see Continue.
        (void)de265_flush_data(context_);
        draining_ = true;
        Continue();
    }

    void StreamDecoder::Reset()
    {
        frames_.clear();
        draining_ = false;
        Destroy(); // recreated by the next Push
    }

    std::optional<DecodedFrame> StreamDecoder::NextFrame()
    {
        if (frames_.empty())
        {
            Continue();
            if (frames_.empty())
            {
                return std::nullopt;
            }
        }
        DecodedFrame frame = std::move(frames_.front());
        frames_.pop_front();
        Continue();
        return frame;
    }

    void StreamDecoder::Continue()
    {
        if (context_ == nullptr)
        {
            return;
        }
        bool finished = false;
        int more = 1;
        for (int step = 0; step < kMaxDecodeSteps; ++step)
        {
            if (frames_.size() >= kMaxQueuedFrames)
            {
                return; // resumed by NextFrame
            }
            const de265_error error = de265_decode(context_, &more);
            CollectPictures();
            if (more == 0 || error == DE265_ERROR_WAITING_FOR_INPUT_DATA)
            {
                finished = more == 0 || draining_;
                break;
            }
            if (error != DE265_OK && error != DE265_ERROR_IMAGE_BUFFER_FULL && !de265_isOK(error))
            {
                finished = true; // the rest cannot be decoded; what was decoded is kept
                break;
            }
        }
        CollectPictures();
        if (draining_ && finished && frames_.size() < kMaxQueuedFrames)
        {
            // Everything is out. The next Push starts a fresh context; most drains end the stream.
            draining_ = false;
            Destroy();
        }
    }

    void StreamDecoder::CollectPictures()
    {
        while (frames_.size() < kMaxQueuedFrames)
        {
            const de265_image* image = de265_get_next_picture(context_);
            if (image == nullptr)
            {
                return;
            }
            try
            {
                frames_.push_back(CopyPicture(image));
            }
            catch (const UnusablePicture&)
            {
                // Dropped; decoding goes on.
            }
            catch (const std::bad_alloc&)
            {
                // Dropped; decoding goes on.
            }
        }
    }
}