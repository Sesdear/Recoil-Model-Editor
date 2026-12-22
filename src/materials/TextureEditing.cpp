#include "materials/TextureEditing.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <new>
#include <string>
#include <utility>
#include <vector>

namespace rme {
namespace {

constexpr int kMaxTextureDimension = 16384;
constexpr uint64_t kMaxPixels = 128ull * 1024ull * 1024ull;    // 128M pixels
constexpr uint64_t kMaxRgbaBytes = 512ull * 1024ull * 1024ull; // 512 MiB

std::string lowerAscii(std::string text) {
    for (char& c : text) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return text;
}

std::string firstErrorMessage(const std::vector<Diagnostic>& diags, const std::string& fallback) {
    for (const Diagnostic& d : diags) {
        if (d.severity == Severity::Error && !d.message.empty()) return d.message;
    }
    for (const Diagnostic& d : diags) {
        if (!d.message.empty()) return d.message;
    }
    return fallback;
}

// Replaces the last path extension or appends one when the name has none.
// Dots in directory components are not treated as extensions.
std::string replaceExtension(const std::string& name, const std::string& extension) {
    const size_t slash = name.find_last_of("/\\");
    const size_t dot = name.find_last_of('.');
    if (dot != std::string::npos && (slash == std::string::npos || dot > slash)) {
        return name.substr(0, dot + 1) + extension;
    }
    return name + "." + extension;
}

std::string nameWithExtension(const std::string& name, const std::string& extension) {
    if (name.empty()) return "texture." + extension;
    if (textureNameExtension(name) == extension) return name;
    return replaceExtension(name, extension);
}

uint8_t toByte(float value) {
    const long rounded = std::lround(std::clamp(value, 0.0f, 1.0f) * 255.0f);
    return static_cast<uint8_t>(std::clamp<long>(rounded, 0, 255));
}

TextureImage makeFilledImage(int width, int height, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    if (width <= 0 || height <= 0) return {};
    if (width > kMaxTextureDimension || height > kMaxTextureDimension) return {};
    const uint64_t pixels = static_cast<uint64_t>(width) * static_cast<uint64_t>(height);
    if (pixels > kMaxPixels || pixels * 4ull > kMaxRgbaBytes) return {};
    try {
        TextureImage image;
        image.width = width;
        image.height = height;
        image.rgba.resize(static_cast<size_t>(pixels) * 4u);
        uint8_t* dst = image.rgba.data();
        for (size_t i = 0; i < static_cast<size_t>(pixels); ++i) {
            dst[i * 4u + 0u] = r;
            dst[i * 4u + 1u] = g;
            dst[i * 4u + 2u] = b;
            dst[i * 4u + 3u] = a;
        }
        return image;
    } catch (const std::bad_alloc&) {
        return {};
    }
}

std::string assetLabel(const TextureAsset& asset) {
    return asset.name.empty() ? std::string("texture") : ("'" + asset.name + "'");
}

} // namespace

Texture2PresetSettings texture2PresetSettings(Texture2Preset preset) {
    Texture2PresetSettings settings;
    switch (preset) {
    case Texture2Preset::Neutral:
        break;
    case Texture2Preset::Matte:
        settings.useMainTextureSize = true;
        break;
    case Texture2Preset::Reflective:
        settings.g = 160;
        settings.useMainTextureSize = true;
        break;
    case Texture2Preset::Glow:
        settings.r = 160;
        settings.useMainTextureSize = true;
        break;
    case Texture2Preset::Custom:
        break;
    }
    return settings;
}

AlphaStats alphaStats(const TextureImage& image) {
    AlphaStats stats;
    if (!image.valid()) return stats;

    const size_t pixels = static_cast<size_t>(image.width) * static_cast<size_t>(image.height);
    stats.totalPixels = pixels;
    uint64_t sum = 0;
    for (size_t i = 0; i < pixels; ++i) {
        const uint8_t alpha = image.rgba[i * 4u + 3u];
        stats.min = std::min(stats.min, static_cast<int>(alpha));
        stats.max = std::max(stats.max, static_cast<int>(alpha));
        sum += alpha;
        if (alpha == 0) {
            ++stats.transparentPixels;
        } else if (alpha == 255) {
            ++stats.opaquePixels;
        } else {
            ++stats.partialPixels;
        }
    }
    stats.average = static_cast<double>(sum) / static_cast<double>(pixels);
    return stats;
}

TextureImage makeSolidImage(int width, int height, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    return makeFilledImage(width, height, r, g, b, a);
}

TextureImage makeTexture2Image(int width, int height, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    return makeFilledImage(width, height, r, g, b, a);
}

TextureImage fillAlpha(const TextureImage& image, uint8_t alpha) {
    if (!image.valid()) return {};
    try {
        TextureImage out = image;
        for (size_t i = 3; i < out.rgba.size(); i += 4) out.rgba[i] = alpha;
        return out;
    } catch (const std::bad_alloc&) {
        return {};
    }
}

TextureImage invertAlpha(const TextureImage& image) {
    if (!image.valid()) return {};
    try {
        TextureImage out = image;
        for (size_t i = 3; i < out.rgba.size(); i += 4) {
            out.rgba[i] = static_cast<uint8_t>(255u - out.rgba[i]);
        }
        return out;
    } catch (const std::bad_alloc&) {
        return {};
    }
}

TextureImage applyAlphaMask(const TextureImage& image, const TextureImage& mask) {
    if (!image.valid() || !mask.valid()) return {};
    try {
        const TextureImage resized = resizeImage(mask, image.width, image.height);
        if (!resized.valid()) return {};

        bool useAlpha = false;
        for (size_t i = 3; i < resized.rgba.size(); i += 4) {
            if (resized.rgba[i] != 255) {
                useAlpha = true;
                break;
            }
        }

        TextureImage out = image;
        const size_t pixels = static_cast<size_t>(image.width) * static_cast<size_t>(image.height);
        for (size_t i = 0; i < pixels; ++i) {
            uint8_t maskAlpha = 255;
            if (useAlpha) {
                maskAlpha = resized.rgba[i * 4u + 3u];
            } else {
                const float r = static_cast<float>(resized.rgba[i * 4u + 0u]);
                const float g = static_cast<float>(resized.rgba[i * 4u + 1u]);
                const float b = static_cast<float>(resized.rgba[i * 4u + 2u]);
                const long luminance = std::lround(0.299f * r + 0.587f * g + 0.114f * b);
                maskAlpha = static_cast<uint8_t>(std::clamp<long>(luminance, 0, 255));
            }
            out.rgba[i * 4u + 3u] = maskAlpha;
        }
        return out;
    } catch (const std::bad_alloc&) {
        return {};
    }
}

TextureImage alphaMaskImage(const TextureImage& image) {
    if (!image.valid()) return {};
    try {
        TextureImage out;
        out.width = image.width;
        out.height = image.height;
        const size_t pixels = static_cast<size_t>(image.width) * static_cast<size_t>(image.height);
        out.rgba.resize(pixels * 4u);
        for (size_t i = 0; i < pixels; ++i) {
            const uint8_t alpha = image.rgba[i * 4u + 3u];
            out.rgba[i * 4u + 0u] = alpha;
            out.rgba[i * 4u + 1u] = alpha;
            out.rgba[i * 4u + 2u] = alpha;
            out.rgba[i * 4u + 3u] = 255;
        }
        return out;
    } catch (const std::bad_alloc&) {
        return {};
    }
}

TextureImage makeFinalMaterialPreview(const TextureImage& texture1, const TextureImage* texture2,
                                      const Vec3& teamColor) {
    if (!texture1.valid()) return {};
    try {
        TextureImage out;
        out.width = texture1.width;
        out.height = texture1.height;
        const size_t pixels = static_cast<size_t>(texture1.width) * static_cast<size_t>(texture1.height);
        out.rgba.resize(pixels * 4u);

        const bool hasTexture2 = texture2 != nullptr;
        const bool texture2Valid = hasTexture2 && texture2->valid();

        for (int y = 0; y < texture1.height; ++y) {
            for (int x = 0; x < texture1.width; ++x) {
                const size_t index = static_cast<size_t>(y) * static_cast<size_t>(texture1.width) +
                                     static_cast<size_t>(x);
                const uint8_t* src = texture1.rgba.data() + index * 4u;

                const float blend = static_cast<float>(src[3]) / 255.0f;
                float r = (static_cast<float>(src[0]) / 255.0f) * (1.0f - blend) + teamColor.r * blend;
                float g = (static_cast<float>(src[1]) / 255.0f) * (1.0f - blend) + teamColor.g * blend;
                float b = (static_cast<float>(src[2]) / 255.0f) * (1.0f - blend) + teamColor.b * blend;

                uint8_t alpha = 255;
                if (hasTexture2) {
                    if (texture2Valid) {
                        // Sample texture2 with the same UV as texture1, i.e. scale
                        // the texture2 texel coordinates to the texture1 size.
                        const int tx = texture2->width > 0
                                           ? std::clamp(static_cast<int>(static_cast<long long>(x) *
                                                                        texture2->width / texture1.width),
                                                        0, texture2->width - 1)
                                           : 0;
                        const int ty = texture2->height > 0
                                           ? std::clamp(static_cast<int>(static_cast<long long>(y) *
                                                                        texture2->height / texture1.height),
                                                        0, texture2->height - 1)
                                           : 0;
                        const size_t tex2Offset =
                            (static_cast<size_t>(ty) * static_cast<size_t>(texture2->width) +
                             static_cast<size_t>(tx)) *
                            4u;
                        const float glow = static_cast<float>(texture2->rgba[tex2Offset]) / 255.0f;
                        r += glow;
                        g += glow;
                        b += glow;
                        alpha = texture2->rgba[tex2Offset + 3u] >= 128 ? 255 : 0;
                    } else {
                        alpha = 0;
                    }
                }

                out.rgba[index * 4u + 0u] = toByte(r);
                out.rgba[index * 4u + 1u] = toByte(g);
                out.rgba[index * 4u + 2u] = toByte(b);
                out.rgba[index * 4u + 3u] = alpha;
            }
        }
        return out;
    } catch (const std::bad_alloc&) {
        return {};
    }
}

std::string textureNameExtension(const std::string& name) {
    const size_t slash = name.find_last_of("/\\");
    const size_t start = slash == std::string::npos ? 0 : slash + 1;
    const size_t dot = name.find_last_of('.');
    if (dot == std::string::npos || dot < start) return {};
    return lowerAscii(name.substr(dot + 1));
}

Result<std::vector<uint8_t>> encodeTextureImage(const TextureImage& image, const std::string& format) {
    if (!image.valid()) {
        return Result<std::vector<uint8_t>>::failure("Failed to encode texture: invalid texture image");
    }
    const std::string normalizedFormat = lowerAscii(format);
    if (normalizedFormat == "png") {
        return encodePng(image);
    }
    if (normalizedFormat == "tga") {
        return encodeTga(image, textureImageHasAlpha(image) ? 32 : 24, false);
    }
    return Result<std::vector<uint8_t>>::failure("Unsupported texture format '" + format +
                                                "' (supported: png, tga)");
}

Result<TextureImage> decodeTextureAsset(const TextureAsset& asset) {
    if (asset.data.empty()) {
        return Result<TextureImage>::failure("Failed to decode texture asset " + assetLabel(asset) +
                                             ": empty texture data");
    }
    auto decoded = decodeTexture(asset.data, asset.name);
    if (!decoded.ok()) {
        return Result<TextureImage>::failure(
            "Failed to decode texture asset " + assetLabel(asset) + ": " +
                firstErrorMessage(decoded.diagnostics, "decode failed"),
            decoded.diagnostics);
    }
    return decoded;
}

Result<TextureAsset> createTextureAsset(const std::string& name, const TextureImage& image,
                                        const std::string& format, const std::string& sourcePath) {
    try {
        const std::string normalizedFormat = lowerAscii(format);
        auto encoded = encodeTextureImage(image, normalizedFormat);
        if (!encoded.ok()) {
            return Result<TextureAsset>::failure(
                "Failed to create texture asset" +
                (name.empty() ? std::string() : " '" + name + "'") + ": " +
                firstErrorMessage(encoded.diagnostics, "encoding failed"));
        }

        TextureAsset asset;
        asset.name = nameWithExtension(name, normalizedFormat);
        asset.originalPath = sourcePath;
        asset.format = normalizedFormat;
        asset.data = std::move(*encoded);
        asset.width = static_cast<uint32_t>(image.width);
        asset.height = static_cast<uint32_t>(image.height);
        return Result<TextureAsset>::success(std::move(asset));
    } catch (const std::bad_alloc&) {
        return Result<TextureAsset>::failure("Failed to create texture asset: out of memory");
    }
}

Result<TextureAsset> replaceTextureAssetImage(const TextureAsset& asset, const TextureImage& image) {
    try {
        const std::string assetFormat = lowerAscii(asset.format);
        const bool keepFormat = assetFormat == "png" || assetFormat == "tga";
        const std::string targetFormat = keepFormat ? assetFormat : std::string("png");

        auto encoded = encodeTextureImage(image, targetFormat);
        if (!encoded.ok()) {
            return Result<TextureAsset>::failure(
                "Failed to replace texture image in asset " + assetLabel(asset) + ": " +
                firstErrorMessage(encoded.diagnostics, "encoding failed"));
        }

        TextureAsset out = asset;
        out.format = targetFormat;
        if (keepFormat) {
            if (out.name.empty()) out.name = "texture." + targetFormat;
        } else {
            out.name = nameWithExtension(asset.name, targetFormat);
        }
        out.data = std::move(*encoded);
        out.width = static_cast<uint32_t>(image.width);
        out.height = static_cast<uint32_t>(image.height);
        return Result<TextureAsset>::success(std::move(out));
    } catch (const std::bad_alloc&) {
        return Result<TextureAsset>::failure("Failed to replace texture image: out of memory");
    }
}

} // namespace rme
