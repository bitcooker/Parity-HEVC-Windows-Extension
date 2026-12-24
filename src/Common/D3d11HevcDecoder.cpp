// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#include "D3d11HevcDecoder.h"

#include <windows.h>

#include <psapi.h>
#include <d3d11_4.h>
#include <dxgi1_6.h>
#include <dxva.h>
#include <wrl/client.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

#include "Tracing.h"

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "dxguid.lib")

using Microsoft::WRL::ComPtr;

namespace parity::gpu
{
    namespace
    {
        // Surfaces are allocated in multiples of this, as some drivers require for HEVC.
        constexpr uint32_t kSurfaceAlignment = 128;
        // Idle decoders kept for reuse (grid tiles share one size), and the largest surface kept.
        constexpr size_t kMaxIdleSessions = 8;
        constexpr uint64_t kMaxIdleSurfacePixels = 4u << 20;
        // A GPU that has not finished a picture by then is treated as failed.
        constexpr auto kTimeout = std::chrono::seconds(10);

        uint32_t Align(uint32_t value)
        {
            return (value + kSurfaceAlignment - 1) / kSurfaceAlignment * kSurfaceAlignment;
        }

        // Intel's driver, and perhaps others, ends the process when it runs out of memory while setting up
        // video decoding, which no error handling here can catch. So the GPU is used only when the system,
        // and the process's job if it has a memory limit, have clear room left; otherwise libde265 decodes
        // and fails cleanly if memory really is gone.
        bool HasMemoryHeadroom(uint32_t surfaceWidth, uint32_t surfaceHeight, bool tenBit)
        {
            constexpr uint64_t kMargin = 512ull << 20;
            // Decoder surface and its CPU copy, 4:2:0.
            const uint64_t surfaces = uint64_t{surfaceWidth} * surfaceHeight * 3 / 2 * (tenBit ? 2 : 1) * 2;
            const uint64_t needed = surfaces + kMargin;

            MEMORYSTATUSEX status{};
            status.dwLength = sizeof(status);
            if (GlobalMemoryStatusEx(&status) && status.ullAvailPageFile < needed)
            {
                return false;
            }
            JOBOBJECT_EXTENDED_LIMIT_INFORMATION job{};
            if (QueryInformationJobObject(nullptr, JobObjectExtendedLimitInformation, &job, sizeof(job), nullptr) &&
                (job.BasicLimitInformation.LimitFlags & JOB_OBJECT_LIMIT_PROCESS_MEMORY) != 0)
            {
                PROCESS_MEMORY_COUNTERS_EX counters{};
                if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters),
                                         sizeof(counters)) &&
                    (counters.PrivateUsage >= job.ProcessMemoryLimit ||
                     job.ProcessMemoryLimit - counters.PrivateUsage < needed))
                {
                    return false;
                }
            }
            return true;
        }

        bool IsDeviceLost(HRESULT hr)
        {
            return hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET ||
                   hr == DXGI_ERROR_DEVICE_HUNG || hr == DXGI_ERROR_DRIVER_INTERNAL_ERROR;
        }

        struct Device
        {
            ComPtr<ID3D11Device> device;
            ComPtr<ID3D11DeviceContext> context;
            ComPtr<ID3D11VideoDevice> videoDevice;
            ComPtr<ID3D11VideoContext> videoContext;
            // Signals the end of a decode; absent before Windows 10 1703 and on some drivers.
            ComPtr<ID3D11DeviceContext4> context4;
            ComPtr<ID3D11Fence> fence;
            UINT64 fenceValue = 0; // guarded by the context mutex
            bool main10 = false;
        };

        struct EventCloser
        {
            void operator()(HANDLE handle) const noexcept
            {
                CloseHandle(handle);
            }
        };

        // A decoder with its output surface and a CPU-readable copy, for one profile and surface size.
        struct Session
        {
            std::shared_ptr<Device> device;
            GUID profile{};
            uint32_t width = 0;
            uint32_t height = 0;
            ComPtr<ID3D11VideoDecoder> decoder;
            ComPtr<ID3D11Texture2D> surface;
            ComPtr<ID3D11VideoDecoderOutputView> view;
            ComPtr<ID3D11Texture2D> staging;
            std::unique_ptr<void, EventCloser> done;
            UINT64 fenceValue = 0; // the fence value that marks the current decode as done
        };

        bool SupportsProfile(ID3D11VideoDevice* video, const GUID& profile, DXGI_FORMAT format)
        {
            const UINT count = video->GetVideoDecoderProfileCount();
            for (UINT i = 0; i < count; ++i)
            {
                GUID candidate{};
                if (SUCCEEDED(video->GetVideoDecoderProfile(i, &candidate)) && candidate == profile)
                {
                    BOOL supported = FALSE;
                    return SUCCEEDED(video->CheckVideoDecoderFormat(&profile, format, &supported)) && supported;
                }
            }
            return false;
        }

        std::shared_ptr<Device> TryAdapter(IDXGIAdapter1* adapter)
        {
            DXGI_ADAPTER_DESC1 description{};
            if (FAILED(adapter->GetDesc1(&description)) || (description.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0)
            {
                return nullptr;
            }
            constexpr D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0,
                                                    D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0};
            auto device = std::make_shared<Device>();
            if (FAILED(D3D11CreateDevice(adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_VIDEO_SUPPORT,
                                         levels, ARRAYSIZE(levels), D3D11_SDK_VERSION, &device->device, nullptr,
                                         &device->context)) ||
                FAILED(device->device.As(&device->videoDevice)) || FAILED(device->context.As(&device->videoContext)))
            {
                return nullptr;
            }
            if (!SupportsProfile(device->videoDevice.Get(), D3D11_DECODER_PROFILE_HEVC_VLD_MAIN, DXGI_FORMAT_NV12))
            {
                return nullptr;
            }
            device->main10 =
                SupportsProfile(device->videoDevice.Get(), D3D11_DECODER_PROFILE_HEVC_VLD_MAIN10, DXGI_FORMAT_P010);
            TraceLoggingWrite(g_parityProvider, "GpuDeviceCreated", TraceLoggingWideString(description.Description, "Adapter"),
                              TraceLoggingHexUInt32(description.VendorId, "VendorId"),
                              TraceLoggingHexUInt32(description.DeviceId, "DeviceId"),
                              TraceLoggingBool(device->main10, "Main10"));
            ComPtr<ID3D11Multithread> multithread;
            if (SUCCEEDED(device->context.As(&multithread)))
            {
                (void)multithread->SetMultithreadProtected(TRUE);
            }
            ComPtr<ID3D11Device5> device5;
            if (SUCCEEDED(device->device.As(&device5)) && SUCCEEDED(device->context.As(&device->context4)) &&
                FAILED(device5->CreateFence(0, D3D11_FENCE_FLAG_NONE, IID_PPV_ARGS(&device->fence))))
            {
                device->fence = nullptr;
            }
            return device;
        }

        // The integrated GPU comes first, so a discrete GPU is not woken up for photos.
        std::shared_ptr<Device> CreateDevice()
        {
            ComPtr<IDXGIFactory1> factory;
            if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))))
            {
                return nullptr;
            }
            ComPtr<IDXGIFactory6> factory6;
            const bool byPreference = SUCCEEDED(factory.As(&factory6));
            for (UINT index = 0;; ++index)
            {
                ComPtr<IDXGIAdapter1> adapter;
                const HRESULT hr = byPreference ? factory6->EnumAdapterByGpuPreference(
                                                      index, DXGI_GPU_PREFERENCE_MINIMUM_POWER, IID_PPV_ARGS(&adapter))
                                                : factory->EnumAdapters1(index, &adapter);
                if (FAILED(hr))
                {
                    TraceLoggingWrite(g_parityProvider, "GpuUnavailable");
                    return nullptr;
                }
                if (auto device = TryAdapter(adapter.Get()))
                {
                    return device;
                }
            }
        }

        class Service
        {
        public:
            static Service& Instance()
            {
                static Service* instance = new Service(); // never destroyed: no D3D calls in DllMain
                return *instance;
            }

            std::shared_ptr<Device> GetDevice()
            {
                const std::lock_guard lock(mutex_);
                if (!probed_ && !disabled_)
                {
                    probed_ = true;
                    device_ = CreateDevice();
                }
                return device_;
            }

            // A lost device can mean that a file made the GPU reset, which affects the whole desktop, and
            // Windows stops with a bugcheck after a few resets in a row. So the GPU is not used again in
            // this process; everything else decodes in software.
            void DeviceLost(const std::shared_ptr<Device>& device)
            {
                const std::lock_guard lock(mutex_);
                disabled_ = true;
                device_ = nullptr;
                std::erase_if(idle_, [&](const auto& session) { return session->device == device; });
            }

            std::unique_ptr<Session> TakeSession(const std::shared_ptr<Device>& device, const GUID& profile,
                                                 uint32_t width, uint32_t height)
            {
                const std::lock_guard lock(mutex_);
                const auto found = std::find_if(idle_.begin(), idle_.end(), [&](const auto& session) {
                    return session->device == device && session->profile == profile && session->width == width &&
                           session->height == height;
                });
                if (found == idle_.end())
                {
                    return nullptr;
                }
                auto session = std::move(*found);
                idle_.erase(found);
                return session;
            }

            void ReturnSession(std::unique_ptr<Session> session)
            {
                if (uint64_t{session->width} * session->height > kMaxIdleSurfacePixels)
                {
                    return;
                }
                const std::lock_guard lock(mutex_);
                if (session->device != device_)
                {
                    return;
                }
                if (idle_.size() >= kMaxIdleSessions)
                {
                    idle_.erase(idle_.begin());
                }
                idle_.push_back(std::move(session));
            }

            void Release()
            {
                const std::lock_guard lock(mutex_);
                idle_.clear();
                device_ = nullptr;
                probed_ = false;
            }

            // Serialises use of the immediate context, together with its multithread protection.
            std::mutex& ContextMutex()
            {
                return contextMutex_;
            }

            UINT NextFeedbackNumber()
            {
                const std::lock_guard lock(mutex_);
                return ++feedback_;
            }

        private:
            std::mutex mutex_;
            std::mutex contextMutex_;
            bool probed_ = false;
            bool disabled_ = false; // after a lost device, for the rest of the process
            std::shared_ptr<Device> device_;
            std::vector<std::unique_ptr<Session>> idle_;
            UINT feedback_ = 0;
        };

        struct Failure
        {
            HRESULT hr;
            const char* what;
        };

        void Check(HRESULT hr, const char* what)
        {
            if (FAILED(hr))
            {
                throw Failure{hr, what};
            }
        }

        std::unique_ptr<Session> CreateSession(const std::shared_ptr<Device>& device, const GUID& profile,
                                               DXGI_FORMAT format, uint32_t width, uint32_t height)
        {
            auto session = std::make_unique<Session>();
            session->device = device;
            session->profile = profile;
            session->width = width;
            session->height = height;

            const D3D11_VIDEO_DECODER_DESC description{profile, width, height, format};
            UINT configCount = 0;
            Check(device->videoDevice->GetVideoDecoderConfigCount(&description, &configCount), "decoder configurations");
            std::optional<D3D11_VIDEO_DECODER_CONFIG> chosen;
            for (UINT i = 0; i < configCount && !chosen; ++i)
            {
                D3D11_VIDEO_DECODER_CONFIG config{};
                // ConfigBitstreamRaw 1: raw bitstream with DXVA_Slice_HEVC_Short slice control.
                if (SUCCEEDED(device->videoDevice->GetVideoDecoderConfig(&description, i, &config)) &&
                    config.ConfigBitstreamRaw == 1)
                {
                    chosen = config;
                }
            }
            if (!chosen)
            {
                throw Failure{E_NOTIMPL, "no short-slice decoder configuration"};
            }
            Check(device->videoDevice->CreateVideoDecoder(&description, &*chosen, &session->decoder), "CreateVideoDecoder");

            D3D11_TEXTURE2D_DESC texture{};
            texture.Width = width;
            texture.Height = height;
            texture.MipLevels = 1;
            texture.ArraySize = 1;
            texture.Format = format;
            texture.SampleDesc.Count = 1;
            texture.Usage = D3D11_USAGE_DEFAULT;
            texture.BindFlags = D3D11_BIND_DECODER;
            Check(device->device->CreateTexture2D(&texture, nullptr, &session->surface), "CreateTexture2D");

            D3D11_VIDEO_DECODER_OUTPUT_VIEW_DESC view{};
            view.DecodeProfile = profile;
            view.ViewDimension = D3D11_VDOV_DIMENSION_TEXTURE2D;
            Check(device->videoDevice->CreateVideoDecoderOutputView(session->surface.Get(), &view, &session->view),
                  "CreateVideoDecoderOutputView");

            texture.Usage = D3D11_USAGE_STAGING;
            texture.BindFlags = 0;
            texture.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            Check(device->device->CreateTexture2D(&texture, nullptr, &session->staging), "CreateTexture2D (staging)");
            session->done.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
            return session;
        }

        // DXVA_PicParams_HEVC for an intra picture without references; see FFmpeg's dxva2_hevc.c and
        // the DXVA HEVC specification.
        DXVA_PicParams_HEVC PictureParameters(const hevc::PictureInfo& picture, UINT feedback)
        {
            const hevc::Sps& sps = picture.sps;
            const hevc::Pps& pps = picture.pps;
            DXVA_PicParams_HEVC p{};
            p.PicWidthInMinCbsY = static_cast<USHORT>(sps.width >> sps.log2MinCbSize);
            p.PicHeightInMinCbsY = static_cast<USHORT>(sps.height >> sps.log2MinCbSize);
            p.chroma_format_idc = sps.chromaFormatIdc;
            p.separate_colour_plane_flag = sps.separateColourPlane;
            p.bit_depth_luma_minus8 = sps.bitDepthLuma - 8u;
            p.bit_depth_chroma_minus8 = sps.bitDepthChroma - 8u;
            p.log2_max_pic_order_cnt_lsb_minus4 = sps.log2MaxPocLsb - 4u;
            p.CurrPic.Index7Bits = 0; // array slice of the output view
            p.sps_max_dec_pic_buffering_minus1 = sps.maxDecPicBufferingMinus1;
            p.log2_min_luma_coding_block_size_minus3 = sps.log2MinCbSize - 3u;
            p.log2_diff_max_min_luma_coding_block_size = sps.log2DiffMaxMinCbSize;
            p.log2_min_transform_block_size_minus2 = sps.log2MinTbSize - 2u;
            p.log2_diff_max_min_transform_block_size = sps.log2DiffMaxMinTbSize;
            p.max_transform_hierarchy_depth_inter = sps.maxTransformHierarchyDepthInter;
            p.max_transform_hierarchy_depth_intra = sps.maxTransformHierarchyDepthIntra;
            p.num_short_term_ref_pic_sets = static_cast<UCHAR>(sps.shortTermRps.size());
            p.num_long_term_ref_pics_sps = sps.numLongTermRefPicsSps;
            p.num_ref_idx_l0_default_active_minus1 = pps.numRefIdxL0DefaultActiveMinus1;
            p.num_ref_idx_l1_default_active_minus1 = pps.numRefIdxL1DefaultActiveMinus1;
            p.init_qp_minus26 = pps.initQpMinus26;
            p.ucNumDeltaPocsOfRefRpsIdx = picture.numDeltaPocsOfRefRpsIdx;
            p.wNumBitsForShortTermRPSInSlice = picture.shortTermRpsBitsInSlice;

            p.scaling_list_enabled_flag = sps.scalingListEnabled;
            p.amp_enabled_flag = sps.ampEnabled;
            p.sample_adaptive_offset_enabled_flag = sps.saoEnabled;
            p.pcm_enabled_flag = sps.pcmEnabled;
            if (sps.pcmEnabled)
            {
                p.pcm_sample_bit_depth_luma_minus1 = sps.pcmBitDepthLumaMinus1;
                p.pcm_sample_bit_depth_chroma_minus1 = sps.pcmBitDepthChromaMinus1;
                p.log2_min_pcm_luma_coding_block_size_minus3 = sps.log2MinPcmCbSizeMinus3;
                p.log2_diff_max_min_pcm_luma_coding_block_size = sps.log2DiffMaxMinPcmCbSize;
            }
            p.pcm_loop_filter_disabled_flag = sps.pcmLoopFilterDisabled;
            p.long_term_ref_pics_present_flag = sps.longTermRefPicsPresent;
            p.sps_temporal_mvp_enabled_flag = sps.temporalMvpEnabled;
            p.strong_intra_smoothing_enabled_flag = sps.strongIntraSmoothingEnabled;
            p.dependent_slice_segments_enabled_flag = pps.dependentSliceSegmentsEnabled;
            p.output_flag_present_flag = pps.outputFlagPresent;
            p.num_extra_slice_header_bits = pps.numExtraSliceHeaderBits;
            p.sign_data_hiding_enabled_flag = pps.signDataHidingEnabled;
            p.cabac_init_present_flag = pps.cabacInitPresent;

            p.constrained_intra_pred_flag = pps.constrainedIntraPred;
            p.transform_skip_enabled_flag = pps.transformSkipEnabled;
            p.cu_qp_delta_enabled_flag = pps.cuQpDeltaEnabled;
            p.pps_slice_chroma_qp_offsets_present_flag = pps.sliceChromaQpOffsetsPresent;
            p.weighted_pred_flag = pps.weightedPred;
            p.weighted_bipred_flag = pps.weightedBipred;
            p.transquant_bypass_enabled_flag = pps.transquantBypassEnabled;
            p.tiles_enabled_flag = pps.tilesEnabled;
            p.entropy_coding_sync_enabled_flag = pps.entropyCodingSyncEnabled;
            p.uniform_spacing_flag = pps.uniformSpacing;
            p.loop_filter_across_tiles_enabled_flag = pps.tilesEnabled && pps.loopFilterAcrossTilesEnabled;
            p.pps_loop_filter_across_slices_enabled_flag = pps.loopFilterAcrossSlicesEnabled;
            p.deblocking_filter_override_enabled_flag = pps.deblockingFilterOverrideEnabled;
            p.pps_deblocking_filter_disabled_flag = pps.deblockingFilterDisabled;
            p.lists_modification_present_flag = pps.listsModificationPresent;
            p.slice_segment_header_extension_present_flag = pps.sliceSegmentHeaderExtensionPresent;
            p.IrapPicFlag = 1;
            p.IdrPicFlag = picture.idr;
            p.IntraPicFlag = 1;

            p.pps_cb_qp_offset = pps.cbQpOffset;
            p.pps_cr_qp_offset = pps.crQpOffset;
            if (pps.tilesEnabled)
            {
                p.num_tile_columns_minus1 = pps.numTileColumnsMinus1;
                p.num_tile_rows_minus1 = pps.numTileRowsMinus1;
                if (!pps.uniformSpacing)
                {
                    std::copy(pps.columnWidthMinus1.begin(), pps.columnWidthMinus1.end(), p.column_width_minus1);
                    std::copy(pps.rowHeightMinus1.begin(), pps.rowHeightMinus1.end(), p.row_height_minus1);
                }
            }
            p.diff_cu_qp_delta_depth = pps.diffCuQpDeltaDepth;
            p.pps_beta_offset_div2 = pps.betaOffsetDiv2;
            p.pps_tc_offset_div2 = pps.tcOffsetDiv2;
            p.log2_parallel_merge_level_minus2 = pps.log2ParallelMergeLevelMinus2;
            p.CurrPicOrderCntVal = picture.pictureOrderCount;
            for (auto& entry : p.RefPicList)
            {
                entry.bPicEntry = 0xFF;
            }
            std::fill(std::begin(p.RefPicSetStCurrBefore), std::end(p.RefPicSetStCurrBefore), UCHAR{0xFF});
            std::fill(std::begin(p.RefPicSetStCurrAfter), std::end(p.RefPicSetStCurrAfter), UCHAR{0xFF});
            std::fill(std::begin(p.RefPicSetLtCurr), std::end(p.RefPicSetLtCurr), UCHAR{0xFF});
            p.StatusReportFeedbackNumber = feedback;
            return p;
        }

        DXVA_Qmatrix_HEVC QuantisationMatrix(const hevc::ScalingLists& lists)
        {
            DXVA_Qmatrix_HEVC q{};
            for (size_t i = 0; i < 6; ++i)
            {
                std::copy(lists.size4x4[i].begin(), lists.size4x4[i].end(), q.ucScalingLists0[i]);
                std::copy(lists.size8x8[i].begin(), lists.size8x8[i].end(), q.ucScalingLists1[i]);
                std::copy(lists.size16x16[i].begin(), lists.size16x16[i].end(), q.ucScalingLists2[i]);
                q.ucScalingListDCCoefSizeID2[i] = lists.dc16x16[i];
            }
            for (size_t i = 0; i < 2; ++i)
            {
                std::copy(lists.size32x32[i].begin(), lists.size32x32[i].end(), q.ucScalingLists3[i]);
                q.ucScalingListDCCoefSizeID3[i] = lists.dc32x32[i];
            }
            return q;
        }

        class ContextLock
        {
        public:
            ContextLock() : lock_(Service::Instance().ContextMutex())
            {
            }

            void Unlock()
            {
                lock_.unlock();
            }

            void Lock()
            {
                lock_.lock();
            }

        private:
            std::unique_lock<std::mutex> lock_;
        };

        // Copies one decoder buffer's contents and returns the size written.
        template <typename Fill>
        UINT FillBuffer(ID3D11VideoContext* video, ID3D11VideoDecoder* decoder, D3D11_VIDEO_DECODER_BUFFER_TYPE type,
                        Fill&& fill)
        {
            UINT size = 0;
            void* buffer = nullptr;
            Check(video->GetDecoderBuffer(decoder, type, &size, &buffer), "GetDecoderBuffer");
            UINT written = 0;
            bool fits = true;
            try
            {
                fits = fill(static_cast<uint8_t*>(buffer), size, written);
            }
            catch (...)
            {
                (void)video->ReleaseDecoderBuffer(decoder, type);
                throw;
            }
            Check(video->ReleaseDecoderBuffer(decoder, type), "ReleaseDecoderBuffer");
            if (!fits)
            {
                throw Failure{E_OUTOFMEMORY, "decoder buffer too small"};
            }
            return written;
        }

        void Submit(Session& session, const hevc::PictureInfo& picture, std::span<const uint8_t> data)
        {
            ID3D11VideoContext* video = session.device->videoContext.Get();
            ID3D11VideoDecoder* decoder = session.decoder.Get();
            const DXVA_PicParams_HEVC parameters =
                PictureParameters(picture, Service::Instance().NextFeedbackNumber());
            const hevc::ScalingLists* lists = picture.EffectiveScalingLists();

            ContextLock lock;
            HRESULT hr = E_PENDING;
            const auto start = std::chrono::steady_clock::now();
            while ((hr = video->DecoderBeginFrame(decoder, session.view.Get(), 0, nullptr)) == E_PENDING)
            {
                if (std::chrono::steady_clock::now() - start > kTimeout)
                {
                    break;
                }
                lock.Unlock();
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                lock.Lock();
            }
            Check(hr, "DecoderBeginFrame");

            try
            {
                std::vector<D3D11_VIDEO_DECODER_BUFFER_DESC> buffers;
                auto describe = [&](D3D11_VIDEO_DECODER_BUFFER_TYPE type, UINT size, UINT count) {
                    D3D11_VIDEO_DECODER_BUFFER_DESC buffer{};
                    buffer.BufferType = type;
                    buffer.DataSize = size;
                    buffer.NumMBsInBuffer = count;
                    buffers.push_back(buffer);
                };

                describe(D3D11_VIDEO_DECODER_BUFFER_PICTURE_PARAMETERS,
                         FillBuffer(video, decoder, D3D11_VIDEO_DECODER_BUFFER_PICTURE_PARAMETERS,
                                    [&](uint8_t* out, UINT capacity, UINT& written) {
                                        written = sizeof(parameters);
                                        if (capacity < written)
                                        {
                                            return false;
                                        }
                                        std::memcpy(out, &parameters, sizeof(parameters));
                                        return true;
                                    }),
                         0);
                if (lists != nullptr)
                {
                    const DXVA_Qmatrix_HEVC matrix = QuantisationMatrix(*lists);
                    describe(D3D11_VIDEO_DECODER_BUFFER_INVERSE_QUANTIZATION_MATRIX,
                             FillBuffer(video, decoder, D3D11_VIDEO_DECODER_BUFFER_INVERSE_QUANTIZATION_MATRIX,
                                        [&](uint8_t* out, UINT capacity, UINT& written) {
                                            written = sizeof(matrix);
                                            if (capacity < written)
                                            {
                                                return false;
                                            }
                                            std::memcpy(out, &matrix, sizeof(matrix));
                                            return true;
                                        }),
                             0);
                }

                // Slices with start codes; the last one is padded to 128 bytes.
                std::vector<DXVA_Slice_HEVC_Short> slices(picture.slices.size());
                describe(D3D11_VIDEO_DECODER_BUFFER_BITSTREAM,
                         FillBuffer(video, decoder, D3D11_VIDEO_DECODER_BUFFER_BITSTREAM,
                                    [&](uint8_t* out, UINT capacity, UINT& written) {
                                        size_t position = 0;
                                        for (size_t i = 0; i < picture.slices.size(); ++i)
                                        {
                                            const hevc::SliceData& slice = picture.slices[i];
                                            if (capacity - position < slice.size + 3)
                                            {
                                                return false;
                                            }
                                            constexpr uint8_t kStartCode[] = {0, 0, 1};
                                            std::memcpy(out + position, kStartCode, 3);
                                            std::memcpy(out + position + 3, data.data() + slice.offset, slice.size);
                                            slices[i].BSNALunitDataLocation = static_cast<UINT>(position);
                                            slices[i].SliceBytesInBuffer = static_cast<UINT>(slice.size + 3);
                                            position += slice.size + 3;
                                        }
                                        const size_t padding =
                                            std::min<size_t>((128 - position % 128) % 128, capacity - position);
                                        std::memset(out + position, 0, padding);
                                        slices.back().SliceBytesInBuffer += static_cast<UINT>(padding);
                                        written = static_cast<UINT>(position + padding);
                                        return true;
                                    }),
                         0);
                describe(D3D11_VIDEO_DECODER_BUFFER_SLICE_CONTROL,
                         FillBuffer(video, decoder, D3D11_VIDEO_DECODER_BUFFER_SLICE_CONTROL,
                                    [&](uint8_t* out, UINT capacity, UINT& written) {
                                        written = static_cast<UINT>(slices.size() * sizeof(DXVA_Slice_HEVC_Short));
                                        if (capacity < written)
                                        {
                                            return false;
                                        }
                                        std::memcpy(out, slices.data(), written);
                                        return true;
                                    }),
                         static_cast<UINT>(slices.size()));

                Check(video->SubmitDecoderBuffers(decoder, static_cast<UINT>(buffers.size()), buffers.data()),
                      "SubmitDecoderBuffers");
            }
            catch (...)
            {
                (void)video->DecoderEndFrame(decoder);
                throw;
            }
            Check(video->DecoderEndFrame(decoder), "DecoderEndFrame");
            session.device->context->CopyResource(session.staging.Get(), session.surface.Get());
            session.fenceValue = 0;
            if (session.device->fence && session.done)
            {
                const UINT64 value = ++session.device->fenceValue;
                if (SUCCEEDED(session.device->context4->Signal(session.device->fence.Get(), value)) &&
                    SUCCEEDED(session.device->fence->SetEventOnCompletion(value, session.done.get())))
                {
                    session.fenceValue = value;
                }
            }
        }

        template <typename Sample>
        void CopyPlanes(const D3D11_MAPPED_SUBRESOURCE& mapped, uint32_t surfaceHeight, const hevc::PictureInfo& picture,
                        const PlaneTarget& target)
        {
            const uint32_t width = picture.OutputWidth();
            const uint32_t height = picture.OutputHeight();
            const uint32_t left = picture.sps.cropLeft;
            const uint32_t top = picture.sps.cropTop;
            // P010 keeps 10-bit samples in the upper bits.
            constexpr int shift = sizeof(Sample) == 2 ? 6 : 0;
            const auto* base = static_cast<const uint8_t*>(mapped.pData);
            for (uint32_t y = 0; y < height; ++y)
            {
                const auto* in = reinterpret_cast<const Sample*>(base + size_t{top + y} * mapped.RowPitch) + left;
                auto* out = reinterpret_cast<Sample*>(target.y + y * target.yStride);
                for (uint32_t x = 0; x < width; ++x)
                {
                    out[x] = static_cast<Sample>(in[x] >> shift);
                }
            }
            const uint8_t* chroma = base + size_t{mapped.RowPitch} * surfaceHeight;
            for (uint32_t y = 0; y < (height + 1) / 2; ++y)
            {
                const auto* in = reinterpret_cast<const Sample*>(chroma + size_t{top / 2 + y} * mapped.RowPitch) + left;
                auto* cb = reinterpret_cast<Sample*>(target.cb + y * target.cbStride);
                auto* cr = reinterpret_cast<Sample*>(target.cr + y * target.crStride);
                for (uint32_t x = 0; x < (width + 1) / 2; ++x)
                {
                    cb[x] = static_cast<Sample>(in[2 * x] >> shift);
                    cr[x] = static_cast<Sample>(in[2 * x + 1] >> shift);
                }
            }
        }

        void ReadBack(Session& session, const hevc::PictureInfo& picture, const PlaneTarget& target)
        {
            ID3D11DeviceContext* context = session.device->context.Get();
            if (session.fenceValue != 0)
            {
                // The fence wakes this thread when the copy is done, without holding the context.
                const DWORD wait = WaitForSingleObject(
                    session.done.get(),
                    static_cast<DWORD>(std::chrono::duration_cast<std::chrono::milliseconds>(kTimeout).count()));
                if (wait != WAIT_OBJECT_0)
                {
                    throw Failure{HRESULT_FROM_WIN32(WAIT_TIMEOUT), "GPU did not finish"};
                }
            }
            D3D11_MAPPED_SUBRESOURCE mapped{};
            ContextLock lock;
            HRESULT hr = S_OK;
            const auto start = std::chrono::steady_clock::now();
            while ((hr = context->Map(session.staging.Get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped)) ==
                   DXGI_ERROR_WAS_STILL_DRAWING)
            {
                if (std::chrono::steady_clock::now() - start > kTimeout)
                {
                    break;
                }
                lock.Unlock();
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                lock.Lock();
            }
            Check(hr, "Map");
            lock.Unlock(); // the staging texture belongs to this session alone
            try
            {
                if (picture.sps.bitDepthLuma > 8)
                {
                    CopyPlanes<uint16_t>(mapped, session.height, picture, target);
                }
                else
                {
                    CopyPlanes<uint8_t>(mapped, session.height, picture, target);
                }
            }
            catch (...)
            {
                lock.Lock();
                context->Unmap(session.staging.Get(), 0);
                throw;
            }
            lock.Lock();
            context->Unmap(session.staging.Get(), 0);
        }
    }

    bool DecodeHevc(const hevc::PictureInfo& picture, std::span<const uint8_t> data, const PlaneTarget& target,
                    std::string& reason) noexcept
    {
        Service& service = Service::Instance();
        std::shared_ptr<Device> device;
        try
        {
            if (!HasMemoryHeadroom(Align(picture.sps.width), Align(picture.sps.height), picture.sps.bitDepthLuma > 8))
            {
                reason = "low memory";
                return false;
            }
            device = service.GetDevice();
            if (!device)
            {
                reason = "no GPU with HEVC decoding";
                return false;
            }
            const bool tenBit = picture.sps.bitDepthLuma > 8;
            if (tenBit && !device->main10)
            {
                reason = "GPU lacks HEVC Main 10";
                return false;
            }
            const GUID& profile = tenBit ? D3D11_DECODER_PROFILE_HEVC_VLD_MAIN10 : D3D11_DECODER_PROFILE_HEVC_VLD_MAIN;
            const DXGI_FORMAT format = tenBit ? DXGI_FORMAT_P010 : DXGI_FORMAT_NV12;
            const uint32_t width = Align(picture.sps.width);
            const uint32_t height = Align(picture.sps.height);

            auto session = service.TakeSession(device, profile, width, height);
            if (!session)
            {
                session = CreateSession(device, profile, format, width, height);
            }
            Submit(*session, picture, data);
            ReadBack(*session, picture, target);
            service.ReturnSession(std::move(session));
            return true;
        }
        catch (const Failure& failure)
        {
            reason = failure.what;
            if (device && (IsDeviceLost(failure.hr) || IsDeviceLost(device->device->GetDeviceRemovedReason())))
            {
                service.DeviceLost(device);
                TraceLoggingWrite(g_parityProvider, "GpuDeviceLost", TraceLoggingString(failure.what, "Step"),
                                  TraceLoggingHResult(failure.hr, "Result"));
                reason += " (device lost)";
            }
        }
        catch (const std::bad_alloc&)
        {
            reason = "out of memory";
        }
        catch (...)
        {
            reason = "unexpected error";
        }
        return false;
    }

    bool IsHevcDecodingAvailable() noexcept
    {
        try
        {
            return Service::Instance().GetDevice() != nullptr;
        }
        catch (...)
        {
            return false;
        }
    }

    void ReleaseResources() noexcept
    {
        try
        {
            Service::Instance().Release();
        }
        catch (...)
        {
        }
    }
}
