// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <span>
#include <vector>

namespace parity::hevc
{
    // One decoded picture in display order, cropped to its conformance window, in its coded chroma
    // format and bit depth (samples of more than 8 bits take two bytes, little-endian).
    struct DecodedFrame
    {
        uint32_t width = 0;
        uint32_t height = 0;
        int bitDepth = 8;
        int chroma = 1; // chroma_format_idc: 0 = 4:0:0, 1 = 4:2:0, 2 = 4:2:2, 3 = 4:4:4
        // Y, Cb, Cr; Cb and Cr are empty for 4:0:0.
        std::vector<uint8_t> planes[3];
        size_t strides[3] = {};
        uint32_t chromaWidth = 0;
        uint32_t chromaHeight = 0;
        int64_t timestamp = 0; // as passed with the input
        // VUI colour description; 2 means unspecified.
        uint16_t primaries = 2;
        uint16_t transfer = 2;
        uint16_t matrix = 2;
        bool fullRange = false;

        [[nodiscard]] size_t BytesPerSample() const noexcept
        {
            return bitDepth > 8 ? 2 : 1;
        }
    };

    // An HEVC video decoder for streams (libde265 with reordering and references), as a Media
    // Foundation decoder needs. At most kMaxQueuedFrames pictures wait at a time: decoding pauses
    // until NextFrame takes one, so hostile input cannot pile up pictures. Not thread-safe: the
    // caller serialises access.
    class StreamDecoder final
    {
    public:
        static constexpr size_t kMaxQueuedFrames = 8;

        // 'threads' are libde265 worker threads for slice, tile and WPP parallelism; 0 decodes on the
        // calling thread. 'parameterSets' (may be empty) are pushed first, and again after Reset and
        // after each drain.
        StreamDecoder(int threads, std::vector<uint8_t> parameterSets);
        ~StreamDecoder();

        StreamDecoder(const StreamDecoder&) = delete;
        StreamDecoder& operator=(const StreamDecoder&) = delete;

        // Pushes one access unit: an Annex B byte stream with start codes, or NAL units with 4-byte
        // big-endian lengths that cover the data exactly. Decodes what it can.
        // Returns false for data that cannot be pushed; the decoder stays usable.
        bool Push(std::span<const uint8_t> data, int64_t timestamp);

        // No more input for now: decodes everything pending, so that all pictures become available
        // through NextFrame. Afterwards the decoder accepts input as a fresh stream.
        void Drain();

        // Forgets all pending input and pictures, for seeking.
        void Reset();

        // The next picture in display order, if one is ready.
        [[nodiscard]] std::optional<DecodedFrame> NextFrame();

        // True while no input should be pushed: pictures are waiting to be taken, or a drain has not
        // finished.
        [[nodiscard]] bool Busy() const noexcept
        {
            return draining_ || frames_.size() >= kMaxQueuedFrames;
        }

        [[nodiscard]] bool HasFrames() const noexcept
        {
            return !frames_.empty();
        }

    private:
        void Create();
        void Destroy() noexcept;
        // Decodes until input runs out, the queue is full, or the stream ends; finishes a drain.
        void Continue();
        void CollectPictures();

        int threads_;
        std::vector<uint8_t> parameterSets_;
        void* context_ = nullptr; // de265_decoder_context*, which libde265 defines as void*
        bool draining_ = false;
        std::deque<DecodedFrame> frames_; // in output order
    };
}
