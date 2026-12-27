// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#include "HevcStreamDecoder.h"

#include "HevcBitstream.h"

#include <d3d11.h>

extern "C"
{
#include <libavcodec/avcodec.h>
#include <libavutil/hwcontext.h>
#include <libavutil/hwcontext_d3d11va.h>
#include <libavutil/log.h>
#include <libavutil/pixdesc.h>
}

#include <algorithm>
#include <cstring>
#include <mutex>
#include <new>
#include <stdexcept>

#pragma comment(lib, "dxguid.lib")

namespace parity::hevc
{
    namespace
    {
        // Larger pictures are refused: 8K video is 33 megapixels, HEIF tiles are far smaller.
        constexpr int64_t kMaxPixels = 16384ll * 16384ll;
        constexpr size_t kMaxInputBytes = 64u << 20;
        // Smaller pictures, such as HEIF tiles, are decoded faster than the GPU is set up.
        constexpr uint64_t kSmallPicture = 1024u * 1024u;
        // A stuck decoder must not loop forever on hostile data.
        constexpr int kMaxDecodeSteps = 100000;
        constexpr int kMaxHardwareErrors = 16;

        AVPixelFormat ChooseFormat(AVCodecContext* context, const AVPixelFormat* formats)        {
            const bool large = uint64_t(std::max(context->coded_width, 0)) *
                                   uint64_t(std::max(context->coded_height, 0)) >
                               kSmallPicture;
            AVPixelFormat software = AV_PIX_FMT_NONE;
            for (const AVPixelFormat* format = formats; *format != AV_PIX_FMT_NONE; ++format)
            {
                if (*format == AV_PIX_FMT_D3D11 && large)
                {
                    return *format;
                }
                const AVPixFmtDescriptor* descriptor = av_pix_fmt_desc_get(*format);
                // Not the alpha format of multi-layer streams: the picture is what is shown.
                if (software == AV_PIX_FMT_NONE && descriptor &&
                    (descriptor->flags & (AV_PIX_FMT_FLAG_HWACCEL | AV_PIX_FMT_FLAG_ALPHA)) == 0)
                {
                    software = *format;
                }
            }
            return software;
        }

        // FFmpeg's device context around a caller's Direct3D 11 device; null if that fails.
        AVBufferRef* WrapDevice(const ExternalDevice& external)
        {
            AVBufferRef* reference = av_hwdevice_ctx_alloc(AV_HWDEVICE_TYPE_D3D11VA);
            if (reference == nullptr)
            {
                return nullptr;
            }
            auto* context = reinterpret_cast<AVHWDeviceContext*>(reference->data);
            auto* d3d11 = static_cast<AVD3D11VADeviceContext*>(context->hwctx);
            d3d11->device = external.device;
            d3d11->device->AddRef(); // released by FFmpeg with the context
            d3d11->lock = external.lock;
            d3d11->unlock = external.unlock;
            d3d11->lock_ctx = external.context;
            if (av_hwdevice_ctx_init(reference) < 0)
            {
                av_buffer_unref(&reference);
            }
            return reference;
        }

        // Whether the GPU of FFmpeg's Direct3D 11 'device' decodes streams like 'info'. FFmpeg would
        // otherwise fall back to software only after opening, without the threads.
        bool GpuDecodes(const AVBufferRef& device, const SequenceInfo& info)
        {
            if (info.usesExtensions || info.chromaFormatIdc != 1 || (info.bitDepth != 8 && info.bitDepth != 10))
            {
                return false;
            }
            const auto* context = reinterpret_cast<const AVHWDeviceContext*>(device.data);
            const auto* d3d11 = static_cast<const AVD3D11VADeviceContext*>(context->hwctx);
            const bool eightBits = info.bitDepth == 8;
            const D3D11_VIDEO_DECODER_DESC description{
                eightBits ? D3D11_DECODER_PROFILE_HEVC_VLD_MAIN : D3D11_DECODER_PROFILE_HEVC_VLD_MAIN10, info.width,
                info.height, eightBits ? DXGI_FORMAT_NV12 : DXGI_FORMAT_P010};
            UINT configurations = 0;
            return SUCCEEDED(d3d11->video_device->GetVideoDecoderConfigCount(&description, &configurations)) &&
                   configurations > 0;
        }

        // Positions of the start codes (with their leading zero byte, if any) of an Annex B stream.
        std::vector<size_t> FindStartCodes(std::span<const uint8_t> data)
        {
            std::vector<size_t> starts;
            for (size_t i = 0; i + 2 < data.size(); ++i)
            {
                if (data[i] == 0 && data[i + 1] == 0 && data[i + 2] == 1)
                {
                    starts.push_back(i > 0 && data[i - 1] == 0 ? i - 1 : i);
                    i += 2;
                }
            }
            return starts;
        }

        // Whether the NAL unit with its header at 'header' (data[header + 2] must exist) is a slice, and
        // whether a new picture starts with it: a first slice segment, or what only precedes one.
        struct NalStart
        {
            bool slice;
            bool first;
        };

        NalStart Classify(std::span<const uint8_t> data, size_t header)
        {
            const int type = (data[header] >> 1) & 0x3F;
            const bool slice = type < 32;
            const bool first = slice ? (data[header + 2] & 0x80) != 0
                                     : (type >= 32 && type <= 35) || type == 39 || (type >= 41 && type <= 44) ||
                                           (type >= 48 && type <= 55);
            return {slice, first};
        }

        // Splits an Annex B stream into access units, which FFmpeg takes one per packet.
        std::vector<std::span<const uint8_t>> AccessUnits(std::span<const uint8_t> data)
        {
            std::vector<std::span<const uint8_t>> units;
            const std::vector<size_t> starts = FindStartCodes(data);
            if (starts.empty())
            {
                return units;
            }
            size_t unit = 0;
            bool sawSlice = false;
            for (const size_t start : starts)
            {
                const size_t header = start + (data[start + 2] == 1 ? 3 : 4);
                if (header + 2 >= data.size())
                {
                    continue;
                }
                const auto [slice, first] = Classify(data, header);
                if (sawSlice && first)
                {
                    units.push_back(data.subspan(unit, start - unit));
                    unit = start;
                    sawSlice = false;
                }
                sawSlice = sawSlice || slice;
            }
            units.push_back(data.subspan(unit));
            return units;
        }

        // 4-byte lengths to start codes; 'data' has passed IsLengthPrefixed.
        std::vector<uint8_t> ToAnnexB(std::span<const uint8_t> data)
        {
            std::vector<uint8_t> result(data.begin(), data.end());
            size_t position = 0;
            while (position < result.size())
            {
                const uint32_t length = (uint32_t{result[position]} << 24) | (uint32_t{result[position + 1]} << 16) |
                                        (uint32_t{result[position + 2]} << 8) | result[position + 3];
                result[position] = result[position + 1] = result[position + 2] = 0;
                result[position + 3] = 1;
                position += 4 + size_t{length};
            }
            return result;
        }

        std::vector<uint8_t> AsAnnexB(std::span<const uint8_t> data)
        {
            return IsLengthPrefixed(data) ? ToAnnexB(data) : std::vector<uint8_t>(data.begin(), data.end());
        }

        AVPacket* NewPacket(std::span<const uint8_t> data, int64_t timestamp)
        {
            AVPacket* packet = av_packet_alloc();
            // av_new_packet adds the zeroed padding the decoder's bit readers need.
            if (packet == nullptr || av_new_packet(packet, static_cast<int>(data.size())) < 0)
            {
                av_packet_free(&packet);
                throw std::bad_alloc();
            }
            std::memcpy(packet->data, data.data(), data.size());
            packet->pts = timestamp;
            return packet;
        }

        // The planes of a software picture, in place; false for formats that are not handed on. The G, B, R
        // planes of streams coded as RGB (identity matrix) are handed on as Y, Cb, Cr, as coded.
        bool Describe(const AVFrame& picture, DecodedFrame& frame)
        {
            const AVPixFmtDescriptor* format = av_pix_fmt_desc_get(static_cast<AVPixelFormat>(picture.format));
            if (format == nullptr || picture.width <= 0 || picture.height <= 0 ||
                (format->flags &
                 (AV_PIX_FMT_FLAG_HWACCEL | AV_PIX_FMT_FLAG_ALPHA | AV_PIX_FMT_FLAG_BE | AV_PIX_FMT_FLAG_PAL)) != 0)
            {
                return false;
            }
            frame.width = static_cast<uint32_t>(picture.width);
            frame.height = static_cast<uint32_t>(picture.height);
            frame.bitDepth = format->comp[0].depth;
            frame.shift = format->comp[0].shift;
            const bool grey = format->nb_components < 3;
            frame.chroma = grey                     ? 0
                           : format->log2_chroma_h ? 1
                           : format->log2_chroma_w ? 2
                                                   : 3;
            frame.interleavedChroma = !grey && format->comp[1].plane == format->comp[2].plane;
            const int planes = grey ? 1 : frame.interleavedChroma ? 2 : 3;
            for (int i = 0; i < planes; ++i)
            {
                if (picture.data[i] == nullptr || picture.linesize[i] <= 0)
                {
                    return false;
                }
                frame.planes[i] = picture.data[i];
                frame.strides[i] = static_cast<size_t>(picture.linesize[i]);
            }
            if (!grey)
            {
                frame.chromaWidth = static_cast<uint32_t>(AV_CEIL_RSHIFT(picture.width, format->log2_chroma_w));
                frame.chromaHeight = static_cast<uint32_t>(AV_CEIL_RSHIFT(picture.height, format->log2_chroma_h));
            }
            frame.timestamp = picture.pts;
            frame.primaries = static_cast<uint16_t>(picture.color_primaries);
            frame.transfer = static_cast<uint16_t>(picture.color_trc);
            frame.matrix = static_cast<uint16_t>(picture.colorspace);
            frame.fullRange = picture.color_range == AVCOL_RANGE_JPEG;
            return true;
        }

        // A decoded picture in system memory, downloaded from the GPU if it is there.
        std::optional<DecodedFrame> InSystemMemory(AVFrame* source)
        {
            std::shared_ptr<AVFrame> picture(av_frame_alloc(), [](AVFrame* frame) { av_frame_free(&frame); });
            if (!picture)
            {
                return std::nullopt;
            }
            if (source->format == AV_PIX_FMT_D3D11)
            {
                if (av_hwframe_transfer_data(picture.get(), source, 0) < 0 ||
                    av_frame_copy_props(picture.get(), source) < 0)
                {
                    return std::nullopt;
                }
            }
            else
            {
                av_frame_move_ref(picture.get(), source);
            }
            DecodedFrame frame;
            if (av_frame_apply_cropping(picture.get(), AV_FRAME_CROP_UNALIGNED) < 0 || !Describe(*picture, frame))
            {
                return std::nullopt;
            }
            frame.buffer = std::move(picture);
            return frame;
        }

        // A picture left on the GPU.
        std::optional<DecodedFrame> OnGpu(AVFrame* source)
        {
            std::shared_ptr<AVFrame> surface(av_frame_alloc(), [](AVFrame* frame) { av_frame_free(&frame); });
            if (!surface || source->hw_frames_ctx == nullptr)
            {
                return std::nullopt;
            }
            av_frame_move_ref(surface.get(), source);
            const auto* frames = reinterpret_cast<const AVHWFramesContext*>(surface->hw_frames_ctx->data);
            const AVPixFmtDescriptor* format = av_pix_fmt_desc_get(frames->sw_format);
            const size_t cropLeft = surface->crop_left;
            const size_t cropTop = surface->crop_top;
            if (format == nullptr || surface->data[0] == nullptr || surface->width <= 0 || surface->height <= 0 ||
                cropLeft >= static_cast<size_t>(surface->width) || cropTop >= static_cast<size_t>(surface->height))
            {
                return std::nullopt;
            }
            DecodedFrame frame;
            frame.texture = reinterpret_cast<ID3D11Texture2D*>(surface->data[0]);
            frame.slice = static_cast<uint32_t>(reinterpret_cast<intptr_t>(surface->data[1]));
            frame.left = static_cast<uint32_t>(cropLeft);
            frame.top = static_cast<uint32_t>(cropTop);
            frame.width = static_cast<uint32_t>(surface->width) - frame.left;
            frame.height = static_cast<uint32_t>(surface->height) - frame.top;
            frame.bitDepth = format->comp[0].depth;
            frame.shift = format->comp[0].shift;
            frame.interleavedChroma = true;
            frame.chromaWidth = (frame.width + 1) / 2;
            frame.chromaHeight = (frame.height + 1) / 2;
            frame.timestamp = surface->pts;
            frame.primaries = static_cast<uint16_t>(surface->color_primaries);
            frame.transfer = static_cast<uint16_t>(surface->color_trc);
            frame.matrix = static_cast<uint16_t>(surface->colorspace);
            frame.fullRange = surface->color_range == AVCOL_RANGE_JPEG;
            frame.buffer = std::move(surface);
            return frame;
        }
    }

    bool StreamDecoder::Download(DecodedFrame& frame)
    {
        if (frame.texture == nullptr)
        {
            return true;
        }
        // The surface stays held by the picture being replaced; the download makes a new one.
        const auto* surface = static_cast<const AVFrame*>(frame.buffer.get());
        std::shared_ptr<AVFrame> copy(av_frame_clone(surface), [](AVFrame* clone) { av_frame_free(&clone); });
        if (!copy)
        {
            return false;
        }
        auto downloaded = InSystemMemory(copy.get());
        if (!downloaded)
        {
            return false;
        }
        frame = std::move(*downloaded);
        return true;
    }

    void StreamDecoder::PacketDeleter::operator()(AVPacket* packet) const noexcept
    {
        av_packet_free(&packet);
    }

    StreamDecoder::StreamDecoder(int threads, std::vector<uint8_t> parameterSets, bool hardware,
                                 const ExternalDevice* external)
        : threads_(threads), hardware_(hardware), parameterSets_(AsAnnexB(parameterSets))
    {
        if (external != nullptr)
        {
            external_ = *external;
        }
        Create();
    }

    StreamDecoder::~StreamDecoder()
    {
        Destroy();
    }

    void StreamDecoder::Create()
    {
        static std::once_flag quiet;
        std::call_once(quiet, [] { av_log_set_level(AV_LOG_QUIET); });

        const AVCodec* codec = avcodec_find_decoder(AV_CODEC_ID_HEVC);
        if (codec == nullptr)
        {
            throw std::runtime_error("FFmpeg has no HEVC decoder");
        }
        context_ = avcodec_alloc_context3(codec);
        received_ = av_frame_alloc();
        if (context_ == nullptr || received_ == nullptr)
        {
            Destroy();
            throw std::bad_alloc();
        }
        context_->max_pixels = kMaxPixels;
        // Crop exactly, also on the left, at the cost of alignment.
        context_->flags |= AV_CODEC_FLAG_UNALIGNED;
        context_->thread_type = FF_THREAD_FRAME | FF_THREAD_SLICE;
        bool onGpu = false;
        if (hardware_)
        {
            // Without a usable GPU (none, or not allowed in a sandboxed process), decoding is in software.
            AVBufferRef* device = external_ ? WrapDevice(*external_) : nullptr;
            if (device != nullptr ||
                (!external_ && av_hwdevice_ctx_create(&device, AV_HWDEVICE_TYPE_D3D11VA, nullptr, nullptr, 0) >= 0))
            {
                const auto info = ParseSequenceInfo(parameterSets_);
                if (!info || GpuDecodes(*device, *info))
                {
                    context_->hw_device_ctx = device;
                    context_->get_format = ChooseFormat;
                    // GpuDecodes checked the features; a profile label such as Samsung's "range
                    // extensions" without extensions would otherwise be refused. Without headers to
                    // check, FFmpeg's own profile check stays.
                    if (info)
                    {
                        context_->hwaccel_flags |= AV_HWACCEL_FLAG_ALLOW_PROFILE_MISMATCH;
                    }
                    // Surfaces for the pictures queued, and held by the caller, while decoding goes on.
                    context_->extra_hw_frames = external_ ? static_cast<int>(kMaxQueuedFrames) + 2 : 0;
                    onGpu = true;
                }
                else
                {
                    av_buffer_unref(&device);
                }
            }
        }
        // Frame threads do not speed up the GPU, but each needs surfaces of its own.
        context_->thread_count = onGpu ? 1 : std::max(threads_, 1);
        if (avcodec_open2(context_, codec, nullptr) < 0)
        {
            Destroy();
            throw std::runtime_error("cannot open FFmpeg's HEVC decoder");
        }
        if (!parameterSets_.empty() && parameterSets_.size() <= kMaxInputBytes)
        {
            const Packet packet(NewPacket(parameterSets_, 0));
            (void)avcodec_send_packet(context_, packet.get());
        }
    }

    void StreamDecoder::Destroy() noexcept
    {
        avcodec_free_context(&context_);
        av_frame_free(&received_);
    }

    bool StreamDecoder::Push(std::span<const uint8_t> data, int64_t timestamp)
    {
        if (data.empty() || data.size() > kMaxInputBytes)
        {
            return false;
        }
        const std::vector<uint8_t> stream = AsAnnexB(data);
        const auto units = AccessUnits(stream);
        for (const auto unit : units)
        {
            packets_.emplace_back(NewPacket(unit, timestamp));
        }
        Continue();
        return !units.empty();
    }

    bool StreamDecoder::PushStream(std::span<const uint8_t> data, std::optional<int64_t> timestamp)
    {
        if (data.empty() || data.size() > kMaxInputBytes - stream_.size())
        {
            // Nothing that looks like a picture for this long is not a stream: start afresh.
            stream_.clear();
            streamTimes_.clear();
            scanned_ = 0;
            sawSlice_ = false;
            return false;
        }
        if (timestamp)
        {
            streamTimes_.emplace_back(stream_.size(), *timestamp);
        }
        stream_.insert(stream_.end(), data.begin(), data.end());
        size_t i = scanned_;
        while (i + 3 <= stream_.size())
        {
            if (!(stream_[i] == 0 && stream_[i + 1] == 0 && stream_[i + 2] == 1))
            {
                ++i;
                continue;
            }
            size_t header = i + 3;
            if (header + 2 >= stream_.size())
            {
                break; // the rest of the NAL unit's header is still to come
            }
            const auto [slice, first] = Classify(stream_, header);
            if (sawSlice_ && first)
            {
                const size_t start = i > 0 && stream_[i - 1] == 0 ? i - 1 : i;
                TakeAccessUnit(start);
                header -= start;
            }
            sawSlice_ = sawSlice_ || slice;
            i = header;
        }
        scanned_ = i;
        Continue();
        return true;
    }

    void StreamDecoder::TakeAccessUnit(size_t end)
    {
        // A timed piece's time goes to the first access unit starting in it, whose start code is at most 4
        // bytes into the unit.
        int64_t timestamp = kNoTimestamp;
        while (!streamTimes_.empty() && streamTimes_.front().first < 4)
        {
            timestamp = streamTimes_.front().second;
            streamTimes_.pop_front();
        }
        packets_.emplace_back(NewPacket(std::span<const uint8_t>(stream_).first(end), timestamp));
        stream_.erase(stream_.begin(), stream_.begin() + static_cast<ptrdiff_t>(end));
        for (auto& piece : streamTimes_)
        {
            piece.first = piece.first > end ? piece.first - end : 0;
        }
        scanned_ = 0;
        sawSlice_ = false;
    }

    void StreamDecoder::Drain()
    {
        if (sawSlice_)
        {
            TakeAccessUnit(stream_.size()); // nothing follows: the last picture is complete
        }
        stream_.clear();
        streamTimes_.clear();
        scanned_ = 0;
        packets_.emplace_back(nullptr);
        draining_ = true;
        Continue();
    }

    void StreamDecoder::Reset() noexcept
    {
        packets_.clear();
        frames_.clear();
        stream_.clear();
        streamTimes_.clear();
        scanned_ = 0;
        sawSlice_ = false;
        draining_ = false;
        errors_ = 0;
        if (context_ != nullptr)
        {
            avcodec_flush_buffers(context_); // keeps the parameter sets and the GPU device
        }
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
        // context_ is null only if re-creating it failed (see CountError).
        for (int step = 0; context_ != nullptr && step < kMaxDecodeSteps && frames_.size() < kMaxQueuedFrames; ++step)
        {
            const int received = avcodec_receive_frame(context_, received_);
            if (received == 0)
            {
                Collect(received_);
                av_frame_unref(received_);
            }
            else if (received == AVERROR_EOF)
            {
                // Everything is out; the decoder takes input again, as a new stream.
                avcodec_flush_buffers(context_);
                draining_ = false;
            }
            else if (received != AVERROR(EAGAIN))
            {
                CountError(); // a damaged picture is skipped
            }
            else
            {
                if (packets_.empty())
                {
                    return;
                }
                const int sent = avcodec_send_packet(context_, packets_.front().get());
                if (sent == AVERROR(EAGAIN))
                {
                    continue;
                }
                packets_.pop_front();
                if (sent < 0 && sent != AVERROR_EOF)
                {
                    CountError();
                }
            }
        }
    }

    void StreamDecoder::Collect(AVFrame* received)
    {
        const bool gpu = received->format == AV_PIX_FMT_D3D11;
        auto frame = gpu && external_ ? OnGpu(received) : InSystemMemory(received);
        if (!frame)
        {
            if (gpu)
            {
                CountError();
            }
            return; // the picture is dropped; decoding goes on
        }
        usedHardware_ = gpu;
        frames_.push_back(std::move(*frame));
        errors_ = 0;
    }

    void StreamDecoder::CountError()
    {
        if (++errors_ <= kMaxHardwareErrors || !hardware_ || context_->pix_fmt != AV_PIX_FMT_D3D11)
        {
            return;
        }
        // Software from here on; pictures show again from the next keyframe.
        hardware_ = false;
        errors_ = 0;
        Destroy();
        Create();
        // A drain the old decoder had taken must reach the new one, or it would never end.
        if (draining_ && std::none_of(packets_.begin(), packets_.end(), [](const Packet& p) { return !p; }))
        {
            packets_.emplace_back(nullptr);
        }
    }
}
