#include "HeifLibrary.h"

#include <stdexcept>

#include <libheif/heif.h>

namespace parity::heif
{
    LibraryScope::LibraryScope()
    {
        const heif_error error = heif_init(nullptr);
        if (error.code != heif_error_Ok)
        {
            throw std::runtime_error(error.message != nullptr ? error.message : "heif_init failed");
        }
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
