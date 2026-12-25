// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#pragma once

#include <windows.h>

#include <d3d11.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <wrl/client.h>

#include <cstdint>
#include <memory>

#include "Common/HevcStreamDecoder.h"

namespace parity::mft
{
    // The player's Direct3D 11 device, from its DXGI device manager, so that video stays on the GPU: the
    // decoder decodes on it and copies each picture into a texture of Media Foundation's sample
    // allocator, without passing through system memory.
    class GpuOutput final
    {
    public:
        // E_NOINTERFACE when 'manager' is not a Direct3D 11 device manager whose device decodes video.
        static HRESULT Create(IUnknown* manager, std::unique_ptr<GpuOutput>& output) noexcept;
        ~GpuOutput();

        GpuOutput(const GpuOutput&) = delete;
        GpuOutput& operator=(const GpuOutput&) = delete;

        [[nodiscard]] const hevc::ExternalDevice& Device() const noexcept
        {
            return external_;
        }

        [[nodiscard]] IUnknown* Manager() const noexcept
        {
            return manager_.Get();
        }

        // The pipeline gave its manager another device (after a driver reset, say).
        [[nodiscard]] bool DeviceReplaced() const noexcept
        {
            return manager_->TestDevice(handle_) == MF_E_DXGI_NEW_VIDEO_DEVICE;
        }

        // A sample with a texture for pictures of 'type', created with the pipeline's wishes in
        // 'streamAttributes'. MF_E_SAMPLEALLOCATOR_EMPTY while the pipeline holds them all.
        HRESULT Allocate(IMFMediaType* type, IMFAttributes* streamAttributes, IMFSample** sample) noexcept;

        // Copies a picture left on the GPU into 'sample''s texture. S_FALSE when their formats differ
        // (such as 10-bit pictures into NV12).
        HRESULT Copy(const hevc::DecodedFrame& frame, IMFSample* sample, uint32_t width, uint32_t height) noexcept;

        // Drops the textures, for another output type.
        void ResetAllocator() noexcept;

    private:
        GpuOutput() = default;

        static void Lock(void* context) noexcept;
        static void Unlock(void* context) noexcept;

        Microsoft::WRL::ComPtr<IMFDXGIDeviceManager> manager_;
        Microsoft::WRL::ComPtr<ID3D11Device> device_;
        Microsoft::WRL::ComPtr<ID3D11DeviceContext> context_;
        Microsoft::WRL::ComPtr<IMFVideoSampleAllocatorEx> allocator_;
        HANDLE handle_ = nullptr;
        hevc::ExternalDevice external_{};
    };
}
