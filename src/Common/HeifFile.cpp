#include "HeifFile.h"

#include <algorithm>
#include <array>
#include <thread>
#include <unordered_map>

#include <libheif/heif.h>
#include <libheif/heif_items.h>

#include "HeifError.h"
#include "StreamReader.h"

namespace parity::heif
{
    namespace
    {
        constexpr uint32_t kDerivedImageReference = heif_fourcc('d', 'i', 'm', 'g');
        constexpr int kMaxDerivationDepth = 4;

        template <typename T>
        T MinLimit(T current, T requested)
        {
            // 0 disables a libheif limit.
            return current == 0 ? requested : std::min(current, requested);
        }

        // Decides whether an item is HEVC-coded, or derived (grid, identity, overlay) only from HEVC
        // items. Each item is examined once, so hostile files with many duplicate or cyclic references
        // cannot make the walk explode; the total work is also capped.
        class HevcCheck
        {
        public:
            explicit HevcCheck(const heif_context* context) : context_(context)
            {
            }

            bool IsHevc(heif_item_id id, int depth)
            {
                if (const auto known = results_.find(id); known != results_.end())
                {
                    return known->second;
                }
                // Provisionally false: a reference back to an item being examined is not HEVC.
                results_[id] = false;
                if (results_.size() > kMaxItems)
                {
                    return false;
                }
                const bool result = Examine(id, depth);
                results_[id] = result;
                return result;
            }

        private:
            static constexpr size_t kMaxItems = 4096;

            bool Examine(heif_item_id id, int depth)
            {
                const uint32_t type = heif_item_get_item_type(context_, id);
                if (type == heif_item_type_hvc1)
                {
                    return true;
                }
                const bool derived = type == heif_item_type_grid || type == heif_fourcc('i', 'd', 'e', 'n') ||
                                     type == heif_fourcc('i', 'o', 'v', 'l');
                if (!derived || depth >= kMaxDerivationDepth)
                {
                    return false;
                }

                for (int index = 0; index < 64; ++index)
                {
                    uint32_t referenceType = 0;
                    heif_item_id* targets = nullptr;
                    const size_t count = heif_context_get_item_references(context_, id, index, &referenceType, &targets);
                    if (count == 0)
                    {
                        heif_release_item_references(context_, &targets);
                        return false;
                    }
                    bool result = false;
                    if (referenceType == kDerivedImageReference)
                    {
                        result = std::all_of(targets, targets + count,
                                             [&](heif_item_id target) { return IsHevc(target, depth + 1); });
                    }
                    heif_release_item_references(context_, &targets);
                    if (referenceType == kDerivedImageReference)
                    {
                        return result;
                    }
                }
                return false;
            }

            const heif_context* context_;
            std::unordered_map<heif_item_id, bool> results_;
        };

        int DecodingThreads()
        {
            return static_cast<int>(std::clamp(std::thread::hardware_concurrency(), 1u, 8u));
        }
    }

    HeifFile::~HeifFile()
    {
        if (primary_ != nullptr)
        {
            heif_image_handle_release(primary_);
        }
        if (context_ != nullptr)
        {
            heif_context_free(context_);
        }
    }

    void HeifFile::Check(const heif_error& error) const
    {
        if (error.code != heif_error_Ok && reader_ && reader_->StreamFailed())
        {
            throw Error(ErrorKind::ReadFailed, "reading the stream failed");
        }
        ThrowIfFailed(error);
    }

    std::shared_ptr<HeifFile> HeifFile::Open(IStream* stream, const Limits& limits)
    {
        std::shared_ptr<HeifFile> file(new HeifFile());
        file->reader_ = std::make_unique<StreamReader>(stream);

        std::array<uint8_t, 512> prefix{};
        const size_t prefixSize = file->reader_->Peek(prefix.data(), prefix.size());
        if (file->reader_->StreamFailed())
        {
            throw Error(ErrorKind::ReadFailed, "reading the stream failed");
        }
        if (prefixSize < 12 || heif_check_filetype(prefix.data(), static_cast<int>(prefixSize)) == heif_filetype_no)
        {
            throw Error(ErrorKind::NotHevcHeif, "not a HEIF file");
        }

        file->context_ = heif_context_alloc();
        if (file->context_ == nullptr)
        {
            throw Error(ErrorKind::OutOfMemory, "heif_context_alloc failed");
        }
        heif_security_limits* securityLimits = heif_context_get_security_limits(file->context_);
        securityLimits->max_image_size_pixels = MinLimit(securityLimits->max_image_size_pixels, limits.maxPixels);
        securityLimits->max_total_memory = MinLimit(securityLimits->max_total_memory, limits.maxTotalMemory);
        heif_context_set_max_decoding_threads(file->context_, DecodingThreads());

        file->Check(heif_context_read_from_reader(file->context_, &StreamReader::Callbacks(), file->reader_.get(),
                                                  nullptr));

        heif_item_id primaryId = 0;
        file->Check(heif_context_get_primary_image_ID(file->context_, &primaryId));
        if (!HevcCheck(file->context_).IsHevc(primaryId, 0))
        {
            throw Error(ErrorKind::NotHevcHeif, "the primary picture is not HEVC-coded");
        }
        file->Check(heif_context_get_primary_image_handle(file->context_, &file->primary_));

        const int width = heif_image_handle_get_width(file->primary_);
        const int height = heif_image_handle_get_height(file->primary_);
        if (width <= 0 || height <= 0)
        {
            throw Error(ErrorKind::InvalidData, "invalid picture size");
        }
        if (static_cast<uint64_t>(width) * static_cast<uint64_t>(height) > limits.maxPixels)
        {
            throw Error(ErrorKind::LimitExceeded, "picture too large");
        }
        file->width_ = static_cast<uint32_t>(width);
        file->height_ = static_cast<uint32_t>(height);

        file->ReadColourInformation();
        return file;
    }

    bool HeifFile::IsHevcHeif(IStream* stream) noexcept
    {
        try
        {
            return Open(stream) != nullptr;
        }
        catch (...)
        {
            return false;
        }
    }

    void HeifFile::ReadColourInformation()
    {
        const size_t iccSize = heif_image_handle_get_raw_color_profile_size(primary_);
        if (iccSize > 0)
        {
            std::vector<uint8_t> profile(iccSize);
            if (heif_image_handle_get_raw_color_profile(primary_, profile.data()).code == heif_error_Ok)
            {
                iccProfile_ = std::move(profile);
                return;
            }
        }

        heif_color_profile_nclx* nclx = nullptr;
        if (heif_image_handle_get_nclx_color_profile(primary_, &nclx).code == heif_error_Ok && nclx != nullptr)
        {
            const Chromaticities primaries{
                nclx->color_primary_red_x,   nclx->color_primary_red_y,  nclx->color_primary_green_x,
                nclx->color_primary_green_y, nclx->color_primary_blue_x, nclx->color_primary_blue_y,
                nclx->color_primary_white_x, nclx->color_primary_white_y,
            };
            gamutConverter_ = GamutConverter::ForNclx(nclx->color_primaries, nclx->transfer_characteristics, primaries);
        }
        heif_nclx_color_profile_free(nclx);
    }

    std::shared_ptr<const Picture> HeifFile::Decode()
    {
        const std::lock_guard lock(mutex_);
        if (picture_)
        {
            return picture_;
        }

        const std::unique_ptr<heif_decoding_options, decltype(&heif_decoding_options_free)> options(
            heif_decoding_options_alloc(), &heif_decoding_options_free);
        if (!options)
        {
            throw Error(ErrorKind::OutOfMemory, "heif_decoding_options_alloc failed");
        }
        options->convert_hdr_to_8bit = 1;

        heif_image* decoded = nullptr;
        Check(heif_decode_image(primary_, &decoded, heif_colorspace_RGB, heif_chroma_interleaved_RGB, options.get()));
        const std::unique_ptr<heif_image, decltype(&heif_image_release)> image(decoded, &heif_image_release);

        size_t sourceStride = 0;
        const uint8_t* source = heif_image_get_plane_readonly2(image.get(), heif_channel_interleaved, &sourceStride);
        const int decodedWidth = heif_image_get_width(image.get(), heif_channel_interleaved);
        const int decodedHeight = heif_image_get_height(image.get(), heif_channel_interleaved);
        if (source == nullptr || decodedWidth <= 0 || decodedHeight <= 0 || sourceStride < size_t(decodedWidth) * 3)
        {
            throw Error(ErrorKind::InvalidData, "decoding produced no pixels");
        }

        // The size reported before decoding is what WIC callers allocate for. If the decoded picture
        // differs (malformed files), copy the overlap and leave the rest black.
        auto picture = std::make_shared<Picture>();
        picture->width = width_;
        picture->height = height_;
        picture->stride = size_t(width_) * 4;
        picture->pixels.resize(picture->stride * height_);

        const uint32_t copyWidth = std::min(width_, static_cast<uint32_t>(decodedWidth));
        const uint32_t copyHeight = std::min(height_, static_cast<uint32_t>(decodedHeight));
        for (uint32_t y = 0; y < height_; ++y)
        {
            uint8_t* target = picture->pixels.data() + y * picture->stride;
            const uint32_t width = y < copyHeight ? copyWidth : 0;
            if (width > 0)
            {
                const uint8_t* row = source + y * sourceStride;
                for (uint32_t x = 0; x < width; ++x)
                {
                    target[x * 4 + 0] = row[x * 3 + 2];
                    target[x * 4 + 1] = row[x * 3 + 1];
                    target[x * 4 + 2] = row[x * 3 + 0];
                    target[x * 4 + 3] = 0xFF;
                }
            }
            for (uint32_t x = width; x < width_; ++x)
            {
                target[x * 4 + 3] = 0xFF;
            }
            if (gamutConverter_)
            {
                gamutConverter_->ConvertBgrx(target, width_);
            }
        }

        picture_ = std::move(picture);
        return picture_;
    }
}
