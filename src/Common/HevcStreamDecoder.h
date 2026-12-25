// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <span>
#include <vector>

struct AVBufferRef;
struct AVCodecContext;
struct AVFrame;
struct AVPacket;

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
        // Y, Cb, Cr; Cb and Cr are null for 4:0:0. Decoded on the GPU, Cb and Cr share planes[1] as
        // alternating samples ('interleavedChroma', as NV12 and P010) and planes[2] is null.
        const uint8_t* planes[3] = {};
        size_t strides[3] = {};
        bool interleavedChroma = false;
        int shift = 0; // low bits that are zero below the sample value (6 for P010)
        uint32_t chromaWidth = 0;
        uint32_t chromaHeight = 0;
        int64_t timestamp = 0; // as passed with the input
        // VUI colour description; 2 means unspecified.
        uint16_t primaries = 2;
        uint16_t transfer = 2;
        uint16_t matrix = 2;
        bool fullRange = false;
        std::shared_ptr<const void> buffer; // holds the planes

        [[nodiscard]] size_t BytesPerSample() const noexcept
        {
            return bitDepth > 8 ? 2 : 1;
        }
    };

    // An HEVC video decoder for streams (FFmpeg's, with reordering and references), as a Media
    // Foundation decoder needs. It decodes on the GPU through Direct3D 11 when asked and able, else in
    // software. At most kMaxQueuedFrames pictures wait at a time: decoding pauses until NextFrame takes
    // one, so hostile input cannot pile up pictures. Not thread-safe: the caller serialises access.
    class StreamDecoder final
    {
    public:
        static constexpr size_t kMaxQueuedFrames = 8;

        // 'threads' are software decoding threads (frames and slices); 0 decodes on the calling thread.
        // 'parameterSets' (may be empty) are decoded before the first input. 'hardware' allows GPU
        // decoding of pictures over one megapixel.
        StreamDecoder(int threads, std::vector<uint8_t> parameterSets, bool hardware = false);
        ~StreamDecoder();

        StreamDecoder(const StreamDecoder&) = delete;
        StreamDecoder& operator=(const StreamDecoder&) = delete;

        // Pushes whole access units: an Annex B byte stream with start codes, or NAL units with 4-byte
        // big-endian lengths that cover the data exactly. Decodes what it can.
        // Returns false for data that cannot be pushed; the decoder stays usable.
        bool Push(std::span<const uint8_t> data, int64_t timestamp);

        // No more input for now: decodes everything pending, so that all pictures become available
        // through NextFrame. Afterwards the decoder accepts input as a fresh stream.
        void Drain();

        // Forgets all pending input and pictures, for seeking.
        void Reset() noexcept;

        // The next picture in display order, if one is ready.
        [[nodiscard]] std::optional<DecodedFrame> NextFrame();

        // True while no input should be pushed: pictures are waiting to be taken, or input or a drain
        // has not been decoded yet.
        [[nodiscard]] bool Busy() const noexcept
        {
            return draining_ || !packets_.empty() || frames_.size() >= kMaxQueuedFrames;
        }

        [[nodiscard]] bool HasFrames() const noexcept
        {
            return !frames_.empty();
        }

        // Whether pictures are being decoded on the GPU.
        [[nodiscard]] bool UsesHardware() const noexcept
        {
            return usedHardware_;
        }

    private:
        struct PacketDeleter
        {
            void operator()(AVPacket* packet) const noexcept;
        };
        using Packet = std::unique_ptr<AVPacket, PacketDeleter>;

        void Create();
        void Destroy() noexcept;
        // Decodes until input runs out, the queue is full, or a drain has finished.
        void Continue();
        // Queues 'frame', downloading it from the GPU first if needed.
        void Collect(AVFrame* frame);
        // After a decoding error: gives up on the GPU if it keeps failing.
        void CountError();

        int threads_;
        bool hardware_;
        bool usedHardware_ = false;
        std::vector<uint8_t> parameterSets_; // Annex B
        AVCodecContext* context_ = nullptr;
        AVFrame* received_ = nullptr;
        bool draining_ = false;
        int errors_ = 0; // decoding errors since the last picture
        std::deque<Packet> packets_; // access units not yet decoded; null: end of stream (drain)
        std::deque<DecodedFrame> frames_; // in output order
    };
}
