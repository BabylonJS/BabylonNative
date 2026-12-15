#pragma once

#include <bimg/bimg.h>
#include <memory>

namespace Babylon::Graphics
{
    // Returns a single 2D image unchanged; consumes volume, array, and cube images.
    inline bimg::ImageContainer* Require2DImage(bimg::ImageContainer* image)
    {
        if (image != nullptr && (bimg::isVolume(*image) || image->m_numLayers != 1 || image->m_cubeMap))
        {
            bimg::imageFree(image);
            return nullptr;
        }
        return image;
    }

    // Consumes image, preserving non-PNG and floating-point texture formats.
    // Returns nullptr on conversion failure; callers report their image-load error.
    inline bimg::ImageContainer* NormalizePngImage(bx::AllocatorI& allocator, bimg::ImageContainer* image)
    {
        const auto format = image->m_format;
        if (image->m_parser != bimg::ImageParser::Png ||
            (format != bimg::TextureFormat::R8 &&
             format != bimg::TextureFormat::RG8 &&
             format != bimg::TextureFormat::R16 &&
             format != bimg::TextureFormat::RG16 &&
             format != bimg::TextureFormat::RGBA16))
        {
            return image;
        }

        using Image = std::unique_ptr<bimg::ImageContainer, decltype(&bimg::imageFree)>;
        Image source{image, bimg::imageFree};
        // bimg expands grayscale (R) and grayscale-alpha (RG) PNGs to (L, L, L, A) when converting.
        // Match the RGBA_F16 intermediate used by browser high-bit-depth PNG decoding.
        // Direct UNORM16-to-8 conversion gives different normal vectors.
        Image half{nullptr, bimg::imageFree};
        if (format == bimg::TextureFormat::R16 || format == bimg::TextureFormat::RG16 || format == bimg::TextureFormat::RGBA16)
        {
            half.reset(bimg::imageConvert(&allocator, bimg::TextureFormat::RGBA16F, *source, false));
            if (!half)
            {
                return nullptr;
            }
        }
        Image output{bimg::imageConvert(&allocator, bimg::TextureFormat::RGBA8, half ? *half : *source, false), bimg::imageFree};
        if (!output)
        {
            return nullptr;
        }
        output->m_hasAlpha = source->m_hasAlpha;
        output->m_srgb = source->m_srgb;
        return output.release();
    }
}
