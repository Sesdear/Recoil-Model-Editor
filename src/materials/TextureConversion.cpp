#include "materials/Texture.h"

#include <cstdint>
#include <cstring>
#include <limits>
#include <new>
#include <string>
#include <utility>
#include <vector>

namespace rme {
namespace {

constexpr uint64_t kMaxPixels = 128ull * 1024ull * 1024ull;      // 128M pixels
constexpr uint64_t kMaxRgbaBytes = 512ull * 1024ull * 1024ull;   // 512 MiB
constexpr int kTgaMaxDimension = 65535;

bool startsWith(const uint8_t* data, size_t size, const char* prefix, size_t prefixSize) {
    return data != nullptr && size >= prefixSize && std::memcmp(data, prefix, prefixSize) == 0;
}

bool hasPngSignature(const uint8_t* data, size_t size) {
    static const uint8_t kPngMagic[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    return data != nullptr && size >= 8 && std::memcmp(data, kPngMagic, 8) == 0;
}

std::string lowerAscii(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

std::string extensionLower(const std::string& path) {
    const size_t slash = path.find_last_of("/\\");
    const size_t start = slash == std::string::npos ? 0 : slash + 1;
    const size_t dot = path.find_last_of('.');
    if (dot == std::string::npos || dot < start || dot + 1 >= path.size()) return {};
    return lowerAscii(path.substr(dot + 1));
}

bool extensionIsTga(const std::string& path) {
    return extensionLower(path) == "tga";
}

std::string assetName(const TextureAsset& asset) {
    if (!asset.name.empty()) return asset.name;
    if (!asset.originalPath.empty()) return asset.originalPath;
    return "texture";
}

std::string assetReference(const TextureAsset& asset) {
    const std::string name = assetName(asset);
    if (!asset.name.empty() && !asset.originalPath.empty() && asset.originalPath != asset.name) {
        return "'" + name + "' (" + asset.originalPath + ")";
    }
    return "'" + name + "'";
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

bool assetLooksLikeTga(const TextureAsset& asset) {
    std::string fmt = lowerAscii(asset.format);
    if (!fmt.empty() && fmt[0] == '.') fmt.erase(0, 1);
    if (!fmt.empty()) return fmt == "tga";
    return extensionIsTga(asset.originalPath) || extensionIsTga(asset.name);
}

struct HeaderAlphaInfo {
    bool detected = false;
    bool hasAlpha = false;
};

HeaderAlphaInfo inspectHeaderAlpha(const TextureAsset& asset) {
    const uint8_t* data = asset.data.data();
    const size_t size = asset.data.size();

    if (hasPngSignature(data, size)) {
        if (size >= 26 && data[12] == 'I' && data[13] == 'H' && data[14] == 'D' && data[15] == 'R') {
            const uint8_t colorType = data[25];
            return {true, colorType == 4 || colorType == 6};
        }
        return {false, false};
    }

    if (assetLooksLikeTga(asset) && size >= 18) {
        const uint8_t pixelDepth = data[16];
        const uint8_t descriptor = data[17];
        return {true, pixelDepth == 32 || (descriptor & 0x0Fu) != 0};
    }

    return {false, false};
}

bool sourceHasAlphaChannel(const TextureAsset& asset, const TextureImage* decoded) {
    const HeaderAlphaInfo info = inspectHeaderAlpha(asset);
    if (info.detected) return info.hasAlpha;
    if (decoded != nullptr) return textureImageHasAlpha(*decoded);
    return false;
}

std::string detectOriginalFormat(const TextureAsset& asset) {
    if (!asset.format.empty()) return asset.format;

    const uint8_t* data = asset.data.data();
    const size_t size = asset.data.size();
    if (hasPngSignature(data, size)) return "png";
    if (startsWith(data, size, "DDS ", 4)) return "dds";
    if (startsWith(data, size, "\xFF\xD8\xFF", 3)) return "jpg";
    if (startsWith(data, size, "BM", 2)) return "bmp";

    std::string ext = extensionLower(asset.originalPath);
    if (ext.empty()) ext = extensionLower(asset.name);
    if (!ext.empty()) return ext;
    return "original";
}

void writeU16LE(uint8_t* dst, uint32_t value) {
    dst[0] = static_cast<uint8_t>(value & 0xFFu);
    dst[1] = static_cast<uint8_t>((value >> 8) & 0xFFu);
}

void writeRgbaPixel(uint8_t* dst, const uint8_t* rgba, bool alpha) {
    dst[0] = rgba[2];
    dst[1] = rgba[1];
    dst[2] = rgba[0];
    if (alpha) dst[3] = rgba[3];
}

bool samePixel(const uint8_t* a, const uint8_t* b, bool alpha) {
    if (a[0] != b[0] || a[1] != b[1] || a[2] != b[2]) return false;
    return !alpha || a[3] == b[3];
}

} // namespace

bool textureImageHasAlpha(const TextureImage& image) {
    if (!image.valid()) return false;
    for (size_t i = 3; i < image.rgba.size(); i += 4) {
        if (image.rgba[i] != 255) return true;
    }
    return false;
}

Result<std::vector<uint8_t>> encodeTga(const TextureImage& image, int bitDepth, bool rleCompression) {
    if (!image.valid()) {
        return Result<std::vector<uint8_t>>::failure("Failed to encode TGA: invalid texture image");
    }
    if (bitDepth != 24 && bitDepth != 32) {
        return Result<std::vector<uint8_t>>::failure("Failed to encode TGA: unsupported bit depth " +
                                                     std::to_string(bitDepth) +
                                                     " (expected 24 or 32)");
    }
    if (image.width > kTgaMaxDimension || image.height > kTgaMaxDimension) {
        return Result<std::vector<uint8_t>>::failure(
            "Failed to encode TGA: image dimensions exceed TGA limit (max " +
            std::to_string(kTgaMaxDimension) + " per side)");
    }
    const uint64_t pixels = static_cast<uint64_t>(image.width) * static_cast<uint64_t>(image.height);
    if (pixels > kMaxPixels || pixels * 4ull > kMaxRgbaBytes) {
        return Result<std::vector<uint8_t>>::failure(
            "Failed to encode TGA: image dimensions exceed safety limit");
    }

    try {
        const bool alpha = bitDepth == 32;
        const size_t bytesPerPixel = alpha ? 4u : 3u;
        const int width = image.width;
        const int height = image.height;
        const uint8_t* src = image.rgba.data();

        std::vector<uint8_t> out;
        if (!rleCompression) {
            out.resize(18u + static_cast<size_t>(pixels) * bytesPerPixel);
            uint8_t* header = out.data();
            header[2] = 2; // uncompressed true-colour
            writeU16LE(header + 12, static_cast<uint32_t>(width));
            writeU16LE(header + 14, static_cast<uint32_t>(height));
            header[16] = static_cast<uint8_t>(bitDepth);
            header[17] = static_cast<uint8_t>(0x20 | (alpha ? 8 : 0)); // top-left origin
            uint8_t* dst = out.data() + 18;
            const size_t pixelCount = static_cast<size_t>(pixels);
            for (size_t i = 0; i < pixelCount; ++i) {
                writeRgbaPixel(dst, src + i * 4u, alpha);
                dst += bytesPerPixel;
            }
        } else {
            out.reserve(18u + static_cast<size_t>(pixels) * bytesPerPixel);
            out.resize(18u, 0);
            out[2] = 10; // RLE true-colour
            writeU16LE(out.data() + 12, static_cast<uint32_t>(width));
            writeU16LE(out.data() + 14, static_cast<uint32_t>(height));
            out[16] = static_cast<uint8_t>(bitDepth);
            out[17] = static_cast<uint8_t>(0x20 | (alpha ? 8 : 0)); // top-left origin

            auto appendPixel = [&](const uint8_t* pixel) {
                out.push_back(pixel[2]);
                out.push_back(pixel[1]);
                out.push_back(pixel[0]);
                if (alpha) out.push_back(pixel[3]);
            };

            for (int y = 0; y < height; ++y) {
                const uint8_t* row = src + static_cast<size_t>(y) * static_cast<size_t>(width) * 4u;
                int x = 0;
                while (x < width) {
                    const uint8_t* first = row + static_cast<size_t>(x) * 4u;
                    int run = 1;
                    while (run < 128 && x + run < width &&
                           samePixel(first, row + static_cast<size_t>(x + run) * 4u, alpha)) {
                        ++run;
                    }
                    if (run >= 2) {
                        out.push_back(static_cast<uint8_t>(0x80 | (run - 1)));
                        appendPixel(first);
                        x += run;
                        continue;
                    }

                    const int start = x;
                    int count = 0;
                    while (x < width && count < 128) {
                        if (count > 0) {
                            const bool pair = (x + 1 < width) &&
                                              samePixel(row + static_cast<size_t>(x) * 4u,
                                                        row + static_cast<size_t>(x + 1) * 4u, alpha);
                            if (pair) break;
                        }
                        ++x;
                        ++count;
                    }
                    out.push_back(static_cast<uint8_t>(count - 1));
                    for (int i = 0; i < count; ++i) {
                        appendPixel(row + static_cast<size_t>(start + i) * 4u);
                    }
                }
            }
        }
        return Result<std::vector<uint8_t>>::success(std::move(out));
    } catch (const std::bad_alloc&) {
        return Result<std::vector<uint8_t>>::failure("Failed to encode TGA: out of memory");
    }
}

Result<TextureConversionResult> convertTextureAsset(const TextureAsset& asset,
                                                    const TextureExportOptions& options) {
    try {
        if (asset.data.empty()) {
            return Result<TextureConversionResult>::failure("Failed to convert texture '" +
                                                            assetName(asset) +
                                                            "': empty texture data");
        }

        if (options.format == TextureExportFormat::Original) {
            TextureConversionResult result;
            result.data = asset.data;
            result.format = detectOriginalFormat(asset);
            result.width = asset.width;
            result.height = asset.height;
            result.sourceBytes = asset.data.size();

            TextureImage decoded;
            bool hasDecoded = false;
            if (result.width == 0 || result.height == 0) {
                auto decodedResult = decodeTexture(asset.data, assetName(asset));
                if (decodedResult.ok()) {
                    decoded = std::move(*decodedResult);
                    hasDecoded = true;
                    if (result.width == 0) result.width = static_cast<uint32_t>(decoded.width);
                    if (result.height == 0) result.height = static_cast<uint32_t>(decoded.height);
                }
            }

            const bool hasAlpha =
                sourceHasAlphaChannel(asset, hasDecoded ? &decoded : nullptr);
            result.hasAlpha = hasAlpha;
            result.channels = hasAlpha ? 4 : 3;
            result.bitDepth = hasAlpha ? 32 : 24;
            return Result<TextureConversionResult>::success(std::move(result));
        }

        auto decodedResult = decodeTexture(asset.data, assetName(asset));
        if (!decodedResult.ok()) {
            return Result<TextureConversionResult>::failure(
                "Failed to convert texture " + assetReference(asset) + ": " +
                firstErrorMessage(decodedResult.diagnostics, "decode failed"));
        }
        TextureImage decoded = std::move(*decodedResult);

        // Opaque RGBA containers (all alpha bytes == 255) are treated as RGB:
        // writing 24-bit keeps every channel value unchanged, while any actual
        // alpha value makes the texture RGBA and preserves the channel.
        const bool pixelAlpha = textureImageHasAlpha(decoded);
        const bool hasAlphaChannel = pixelAlpha;

        TextureConversionResult result;
        result.width = static_cast<uint32_t>(decoded.width);
        result.height = static_cast<uint32_t>(decoded.height);
        result.sourceBytes = asset.data.size();

        if (options.format == TextureExportFormat::Png) {
            auto encoded = encodePng(decoded);
            if (!encoded.ok()) {
                return Result<TextureConversionResult>::failure(
                    "Failed to convert texture " + assetReference(asset) + ": " +
                    firstErrorMessage(encoded.diagnostics, "PNG encoding failed"));
            }
            result.data = std::move(*encoded);
            result.format = "png";
            result.bitDepth = 32;
            result.channels = 4;
            result.hasAlpha = hasAlphaChannel;
            return Result<TextureConversionResult>::success(std::move(result));
        }

        int bitDepth = 24;
        if (!options.preserveAlpha) {
            bitDepth = 24;
        } else if (options.colorDepth == TgaColorDepth::Rgb24) {
            bitDepth = 24;
        } else if (options.colorDepth == TgaColorDepth::Rgba32) {
            bitDepth = 32;
        } else {
            bitDepth = hasAlphaChannel ? 32 : 24;
        }

        auto encoded = encodeTga(decoded, bitDepth, options.rleCompression);
        if (!encoded.ok()) {
            return Result<TextureConversionResult>::failure(
                "Failed to convert texture " + assetReference(asset) + ": " +
                firstErrorMessage(encoded.diagnostics, "TGA encoding failed"));
        }
        result.data = std::move(*encoded);
        result.format = "tga";
        result.bitDepth = bitDepth;
        result.channels = bitDepth == 32 ? 4 : 3;
        result.hasAlpha = bitDepth == 32;
        return Result<TextureConversionResult>::success(std::move(result));
    } catch (const std::bad_alloc&) {
        return Result<TextureConversionResult>::failure(
            "Failed to convert texture " + assetReference(asset) + ": out of memory");
    }
}

std::string textureExportExtension(TextureExportFormat format) {
    switch (format) {
    case TextureExportFormat::Tga: return "tga";
    case TextureExportFormat::Png: return "png";
    case TextureExportFormat::Original: return "";
    }
    return "";
}

} // namespace rme
