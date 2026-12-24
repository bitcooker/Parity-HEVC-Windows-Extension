// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#include "HardwarePlugin.h"

#include <libheif/heif.h>
#include <libheif/heif_plugin.h>

#include <atomic>
#include <memory>
#include <new>
#include <string>
#include <vector>

#include "D3d11HevcDecoder.h"
#include "HevcBitstream.h"
#include "Tracing.h"

// libheif's built-in libde265 plugin (libheif/plugins/decoder_libde265.h, linked statically).
const heif_decoder_plugin* get_decoder_plugin_libde265();

namespace parity::heif
{
    namespace
    {
        constexpr int kPriority = 120; // libde265 has 100

        std::atomic<uint64_t> g_gpuPictures{0};
        std::atomic<uint64_t> g_fallbackPictures{0};
        std::atomic<DecoderInputObserver> g_observer{nullptr};

        constexpr heif_error kOk{heif_error_Ok, heif_suberror_Unspecified, "Success"};

        struct Decoder
        {
            heif_decoder_plugin_options options{};
            std::vector<uint8_t> data;
            bool delivered = false;
            std::string message;
        };

        const char* PluginName()
        {
            return "Parity Direct3D 11 HEVC decoder";
        }

        int SupportsFormat(heif_compression_format format)
        {
            return format == heif_compression_HEVC ? kPriority : 0;
        }

        int SupportsFormat2(const heif_decoder_plugin_compressed_format_description* format)
        {
            return format != nullptr ? SupportsFormat(format->format) : 0;
        }

        heif_error NewDecoder2(void** decoder, const heif_decoder_plugin_options* options)
        {
            auto* state = new (std::nothrow) Decoder();
            if (state == nullptr)
            {
                return {heif_error_Memory_allocation_error, heif_suberror_Unspecified, "out of memory"};
            }
            if (options != nullptr)
            {
                state->options = *options;
            }
            state->options.format = heif_compression_HEVC;
            *decoder = state;
            return kOk;
        }

        heif_error NewDecoder(void** decoder)
        {
            return NewDecoder2(decoder, nullptr);
        }

        void FreeDecoder(void* decoder)
        {
            delete static_cast<Decoder*>(decoder);
        }

        heif_error PushData2(void* decoder, const void* data, size_t size, uintptr_t)
        {
            auto* state = static_cast<Decoder*>(decoder);
            try
            {
                const auto* bytes = static_cast<const uint8_t*>(data);
                state->data.insert(state->data.end(), bytes, bytes + size);
            }
            catch (const std::bad_alloc&)
            {
                return {heif_error_Memory_allocation_error, heif_suberror_Unspecified, "out of memory"};
            }
            return kOk;
        }

        heif_error PushData(void* decoder, const void* data, size_t size)
        {
            return PushData2(decoder, data, size, 0);
        }

        heif_error FlushData(void*)
        {
            return kOk;
        }

        void SetStrictDecoding(void* decoder, int flag)
        {
            static_cast<Decoder*>(decoder)->options.strict_decoding = flag;
        }

        void SetColourProfile(heif_image* image, const hevc::ColourDescription& colour)
        {
            heif_color_profile_nclx* nclx = heif_nclx_color_profile_alloc();
            if (nclx == nullptr)
            {
                return;
            }
            // Values the bitstream may not use are left at "unspecified", as libde265's plugin does.
            (void)heif_nclx_color_profile_set_color_primaries(nclx, colour.primaries);
            (void)heif_nclx_color_profile_set_transfer_characteristics(nclx, colour.transfer);
            (void)heif_nclx_color_profile_set_matrix_coefficients(nclx, colour.matrix);
            nclx->full_range_flag = colour.fullRange ? 1 : 0;
            (void)heif_image_set_nclx_color_profile(image, nclx);
            heif_nclx_color_profile_free(nclx);
        }

        // Decodes on the GPU; returns nothing when the GPU cannot decode the data.
        heif_image* DecodeOnGpu(const Decoder& state, const heif_security_limits* limits, std::string& reason)
        {
            const hevc::ParseResult parsed = hevc::ParsePicture(state.data);
            if (!parsed.picture)
            {
                reason = parsed.unsupported;
                return nullptr;
            }
            const hevc::PictureInfo& picture = *parsed.picture;
            const int width = static_cast<int>(picture.OutputWidth());
            const int height = static_cast<int>(picture.OutputHeight());
            const int bits = picture.sps.bitDepthLuma;

            heif_image* image = nullptr;
            reason = "cannot allocate the picture";
            if (heif_image_create(width, height, heif_colorspace_YCbCr, heif_chroma_420, &image).code != heif_error_Ok)
            {
                return nullptr;
            }
            std::unique_ptr<heif_image, decltype(&heif_image_release)> owned(image, &heif_image_release);
            const int chromaWidth = (width + 1) / 2;
            const int chromaHeight = (height + 1) / 2;
            if (heif_image_add_plane_safe(image, heif_channel_Y, width, height, bits, limits).code != heif_error_Ok ||
                heif_image_add_plane_safe(image, heif_channel_Cb, chromaWidth, chromaHeight, bits, limits).code !=
                    heif_error_Ok ||
                heif_image_add_plane_safe(image, heif_channel_Cr, chromaWidth, chromaHeight, bits, limits).code !=
                    heif_error_Ok)
            {
                return nullptr;
            }
            gpu::PlaneTarget target;
            target.y = heif_image_get_plane2(image, heif_channel_Y, &target.yStride);
            target.cb = heif_image_get_plane2(image, heif_channel_Cb, &target.cbStride);
            target.cr = heif_image_get_plane2(image, heif_channel_Cr, &target.crStride);
            if (target.y == nullptr || target.cb == nullptr || target.cr == nullptr)
            {
                return nullptr;
            }
            if (!gpu::DecodeHevc(picture, state.data, target, reason))
            {
                return nullptr;
            }
            SetColourProfile(image, picture.sps.colour);
            return owned.release();
        }

        // Replays the data into libde265.
        heif_error DecodeInSoftware(Decoder& state, heif_image** image, uintptr_t* userData,
                                    const heif_security_limits* limits)
        {
            const heif_decoder_plugin* software = get_decoder_plugin_libde265();
            void* decoder = nullptr;
            heif_error error = software->new_decoder2(&decoder, &state.options);
            if (error.code != heif_error_Ok)
            {
                return error;
            }
            std::unique_ptr<void, void (*)(void*)> owned(decoder, software->free_decoder);
            error = software->push_data2(decoder, state.data.data(), state.data.size(), 0);
            if (error.code == heif_error_Ok)
            {
                error = software->flush_data(decoder);
            }
            for (int attempt = 0; error.code == heif_error_Ok && *image == nullptr && attempt < 50; ++attempt)
            {
                error = software->decode_next_image2(decoder, image, userData, limits);
            }
            if (error.code != heif_error_Ok)
            {
                // The message may live in the libde265 decoder, which is freed on return.
                state.message = error.message != nullptr ? error.message : "";
                error.message = state.message.c_str();
            }
            return error;
        }

        heif_error DecodeNextImage2(void* decoder, heif_image** image, uintptr_t* userData,
                                    const heif_security_limits* limits)
        {
            auto* state = static_cast<Decoder*>(decoder);
            *image = nullptr;
            if (state->delivered || state->data.empty())
            {
                return kOk;
            }
            state->delivered = true;
            if (userData != nullptr)
            {
                *userData = 0;
            }
            if (const DecoderInputObserver observer = g_observer.load())
            {
                observer(state->data.data(), state->data.size());
            }
            std::string reason = "out of memory";
            try
            {
                if (heif_image* decoded = DecodeOnGpu(*state, limits, reason))
                {
                    *image = decoded;
                    g_gpuPictures.fetch_add(1, std::memory_order_relaxed);
                    return kOk;
                }
            }
            catch (const std::bad_alloc&)
            {
            }
            g_fallbackPictures.fetch_add(1, std::memory_order_relaxed);
            TraceLoggingWrite(g_parityProvider, "GpuFallback", TraceLoggingString(reason.c_str(), "Reason"),
                              TraceLoggingUInt64(state->data.size(), "Bytes"));
            return DecodeInSoftware(*state, image, userData, limits);
        }

        heif_error DecodeNextImage(void* decoder, heif_image** image, const heif_security_limits* limits)
        {
            return DecodeNextImage2(decoder, image, nullptr, limits);
        }

        heif_error DecodeImage(void* decoder, heif_image** image)
        {
            return DecodeNextImage(decoder, image, heif_get_global_security_limits());
        }

        const heif_decoder_plugin kPlugin{
            5,
            PluginName,
            nullptr,
            nullptr,
            SupportsFormat,
            NewDecoder,
            FreeDecoder,
            PushData,
            DecodeImage,
            SetStrictDecoding,
            kHardwareDecoderId,
            DecodeNextImage,
            LIBHEIF_MAKE_VERSION(1, 21, 0),
            SupportsFormat2,
            NewDecoder2,
            PushData2,
            FlushData,
            DecodeNextImage2,
        };
    }

    const heif_decoder_plugin* HardwareDecoderPlugin() noexcept
    {
        return &kPlugin;
    }

    HardwareDecodingStatistics GetHardwareDecodingStatistics() noexcept
    {
        return {g_gpuPictures.load(std::memory_order_relaxed), g_fallbackPictures.load(std::memory_order_relaxed)};
    }

    void SetDecoderInputObserver(DecoderInputObserver observer) noexcept
    {
        g_observer.store(observer);
    }
}
