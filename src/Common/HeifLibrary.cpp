// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#include "HeifLibrary.h"

#include <mutex>
#include <stdexcept>

#include <libheif/heif.h>

#include "HardwarePlugin.h"

namespace parity::heif
{
    namespace
    {
        void Init()
        {
            const heif_error error = heif_init(nullptr);
            if (error.code != heif_error_Ok)
            {
                throw std::runtime_error(error.message != nullptr ? error.message : "heif_init failed");
            }
        }

        // libheif forgets registered plugins when its last initialisation ends, and its plugin list is
        // not locked against concurrent decodes. So the first scope keeps libheif initialised for the
        // rest of the process and registers the GPU plugin before any decode can start.
        void RegisterPluginOnce()
        {
            static std::once_flag once;
            std::call_once(once, [] {
                Init();
                (void)heif_register_decoder_plugin(HardwareDecoderPlugin());
            });
        }
    }

    LibraryScope::LibraryScope()
    {
        RegisterPluginOnce();
        Init();
    }

    LibraryScope::~LibraryScope()
    {
        heif_deinit();
    }

    std::string LibraryVersion()
    {
        return heif_get_version();
    }

    bool CanDecodeHevc()
    {
        const LibraryScope scope;
        return heif_have_decoder_for_format(heif_compression_HEVC) != 0;
    }
}
