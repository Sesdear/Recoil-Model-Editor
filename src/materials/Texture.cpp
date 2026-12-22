#include "materials/Texture.h"

#include "core/Model.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <limits>
#include <memory>
#include <new>
#include <string>
#include <utility>
#include <vector>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wtype-limits"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#pragma GCC diagnostic ignored "-Wimplicit-fallthrough"
#endif

#define STB_IMAGE_IMPLEMENTATION
#include "../../third_party/stb/stb_image.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "../../third_party/stb/stb_image_write.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif

namespace rme {
namespace {

constexpr uint64_t kMaxPixels = 128ull * 1024ull * 1024ull;      // 128M pixels
constexpr uint64_t kMaxRgbaBytes = 512ull * 1024ull * 1024ull;   // 512 MiB
constexpr uint64_t kMaxEncodedFileSize = 512ull * 1024ull * 1024ull;

enum class FileFormat { Png, Jpeg, Bmp, Tga, Dds, Unsupported };

struct FormatGuess {
    FileFormat format = FileFormat::Tga;
    const char* unsupportedName = "";
};

bool startsWith(const uint8_t* data, size_t size, const char* prefix, size_t prefixSize) {
    return size >= prefixSize && std::memcmp(data, prefix, prefixSize) == 0;
}

FormatGuess detectFormat(const uint8_t* data, size_t size) {
    if (startsWith(data, size, "DDS ", 4)) return {FileFormat::Dds, ""};
    static const uint8_t kPngMagic[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    if (size >= 8 && std::memcmp(data, kPngMagic, 8) == 0) return {FileFormat::Png, ""};
    if (startsWith(data, size, "\xFF\xD8\xFF", 3)) return {FileFormat::Jpeg, ""};
    if (startsWith(data, size, "BM", 2)) return {FileFormat::Bmp, ""};

    // Formats stb_image can decode but the editor intentionally does not support.
    if (startsWith(data, size, "GIF87a", 6) || startsWith(data, size, "GIF89a", 6))
        return {FileFormat::Unsupported, "GIF"};
    if (startsWith(data, size, "8BPS", 4)) return {FileFormat::Unsupported, "PSD"};
    if (startsWith(data, size, "#?RADIANCE", 10) || startsWith(data, size, "#?RGBE", 6))
        return {FileFormat::Unsupported, "HDR"};
    if (startsWith(data, size, "qoif", 4)) return {FileFormat::Unsupported, "QOI"};
    if (size >= 2 && data[0] == 'P' && data[1] >= '1' && data[1] <= '6')
        return {FileFormat::Unsupported, "PNM"};

    // TGA has no leading signature; let stb_image validate the header.
    return {FileFormat::Tga, ""};
}

std::string formatName(FileFormat format) {
    switch (format) {
    case FileFormat::Png: return "png";
    case FileFormat::Jpeg: return "jpg";
    case FileFormat::Bmp: return "bmp";
    case FileFormat::Tga: return "tga";
    case FileFormat::Dds: return "dds";
    case FileFormat::Unsupported: return "";
    }
    return "";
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

std::string decodeSubject(const std::string& hintName) {
    return hintName.empty() ? std::string("texture") : ("texture '" + hintName + "'");
}

void appendStbFailure(std::string& err, const std::string& prefix) {
    err = prefix;
    const char* reason = stbi_failure_reason();
    if (reason && *reason) {
        err += " (";
        err += reason;
        err += ")";
    }
}

uint32_t readU32LE(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

uint16_t readU16LE(const uint8_t* p) {
    return static_cast<uint16_t>(static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8));
}

bool validateDimensions(int64_t width, int64_t height, std::string& err) {
    if (width <= 0 || height <= 0) {
        err = "invalid texture dimensions";
        return false;
    }
    if (width > std::numeric_limits<int>::max() || height > std::numeric_limits<int>::max()) {
        err = "texture dimensions exceed safety limit";
        return false;
    }
    uint64_t pixels = static_cast<uint64_t>(width) * static_cast<uint64_t>(height);
    if (pixels > kMaxPixels || pixels * 4ull > kMaxRgbaBytes) {
        err = "texture dimensions exceed safety limit (" + std::to_string(width) + "x" +
              std::to_string(height) + ", max " + std::to_string(kMaxPixels) + " pixels)";
        return false;
    }
    return true;
}

// --- DDS decoding -----------------------------------------------------------

struct Rgba8 {
    uint8_t r = 0;
    uint8_t g = 0;
    uint8_t b = 0;
    uint8_t a = 255;
};

uint8_t interpChannel(uint8_t a, uint8_t b, int wa, int wb, int denom) {
    return static_cast<uint8_t>((static_cast<int>(a) * wa + static_cast<int>(b) * wb) / denom);
}

Rgba8 unpack565(uint16_t c) {
    uint8_t r = static_cast<uint8_t>((c >> 11) & 0x1Fu);
    uint8_t g = static_cast<uint8_t>((c >> 5) & 0x3Fu);
    uint8_t b = static_cast<uint8_t>(c & 0x1Fu);
    return {static_cast<uint8_t>((r << 3) | (r >> 2)), static_cast<uint8_t>((g << 2) | (g >> 4)),
            static_cast<uint8_t>((b << 3) | (b >> 2)), 255};
}

void buildColorPalette(const uint8_t* block, bool dxt1, Rgba8 palette[4]) {
    Rgba8 c0 = unpack565(readU16LE(block));
    Rgba8 c1 = unpack565(readU16LE(block + 2));
    palette[0] = c0;
    palette[1] = c1;
    if (dxt1) {
        if (readU16LE(block) > readU16LE(block + 2)) {
            palette[2] = {interpChannel(c0.r, c1.r, 2, 1, 3), interpChannel(c0.g, c1.g, 2, 1, 3),
                          interpChannel(c0.b, c1.b, 2, 1, 3), 255};
            palette[3] = {interpChannel(c0.r, c1.r, 1, 2, 3), interpChannel(c0.g, c1.g, 1, 2, 3),
                          interpChannel(c0.b, c1.b, 1, 2, 3), 255};
        } else {
            palette[2] = {interpChannel(c0.r, c1.r, 1, 1, 2), interpChannel(c0.g, c1.g, 1, 1, 2),
                          interpChannel(c0.b, c1.b, 1, 1, 2), 255};
            palette[3] = {0, 0, 0, 0};
        }
    } else {
        palette[2] = {interpChannel(c0.r, c1.r, 2, 1, 3), interpChannel(c0.g, c1.g, 2, 1, 3),
                      interpChannel(c0.b, c1.b, 2, 1, 3), 255};
        palette[3] = {interpChannel(c0.r, c1.r, 1, 2, 3), interpChannel(c0.g, c1.g, 1, 2, 3),
                      interpChannel(c0.b, c1.b, 1, 2, 3), 255};
    }
}

bool decodeDxt(const uint8_t* data, size_t size, uint32_t width, uint32_t height, uint32_t fourCC,
               TextureImage& out, std::string& err) {
    constexpr uint32_t kDxt1 = 0x31545844u; // "DXT1"
    const bool dxt1 = fourCC == kDxt1;
    const uint64_t blockBytes = dxt1 ? 8ull : 16ull;
    const uint64_t blocksX = (static_cast<uint64_t>(width) + 3ull) / 4ull;
    const uint64_t blocksY = (static_cast<uint64_t>(height) + 3ull) / 4ull;
    if (blocksY != 0 && blocksX > std::numeric_limits<uint64_t>::max() / blocksY) {
        err = "DDS data too large";
        return false;
    }
    const uint64_t blockCount = blocksX * blocksY;
    if (blockCount > (std::numeric_limits<uint64_t>::max() - 128ull) / blockBytes) {
        err = "DDS data too large";
        return false;
    }
    const uint64_t needed = 128ull + blockCount * blockBytes;
    if (needed > static_cast<uint64_t>(size)) {
        err = "truncated DDS data";
        return false;
    }

    out.width = static_cast<int>(width);
    out.height = static_cast<int>(height);
    out.rgba.assign(static_cast<size_t>(width) * static_cast<size_t>(height) * 4u, 0);

    for (uint64_t by = 0; by < blocksY; ++by) {
        for (uint64_t bx = 0; bx < blocksX; ++bx) {
            const uint8_t* block = data + 128u + (by * blocksX + bx) * blockBytes;
            const uint8_t* colorBlock = dxt1 ? block : (block + 8);
            Rgba8 palette[4];
            buildColorPalette(colorBlock, dxt1, palette);

            uint8_t alphaPalette[8] = {};
            if (!dxt1) {
                if (fourCC == 0x33545844u) { // "DXT3": explicit 4-bit alpha per texel
                    for (int i = 0; i < 8; ++i) alphaPalette[i] = static_cast<uint8_t>(i * 17);
                } else { // "DXT5": interpolated 8-entry alpha palette, 3-bit indices
                    const uint8_t a0 = block[0];
                    const uint8_t a1 = block[1];
                    alphaPalette[0] = a0;
                    alphaPalette[1] = a1;
                    if (a0 > a1) {
                        for (int k = 2; k <= 7; ++k) {
                            const int w0 = 8 - k;
                            const int w1 = k - 1;
                            alphaPalette[k] = static_cast<uint8_t>(
                                (w0 * static_cast<int>(a0) + w1 * static_cast<int>(a1)) / 7);
                        }
                    } else {
                        for (int k = 2; k <= 5; ++k) {
                            const int w1 = k - 1;
                            const int w0 = 5 - w1;
                            alphaPalette[k] = static_cast<uint8_t>(
                                (w0 * static_cast<int>(a0) + w1 * static_cast<int>(a1)) / 5);
                        }
                        alphaPalette[6] = 0;
                        alphaPalette[7] = 255;
                    }
                }
            }

            const uint32_t colorIndices = readU32LE(colorBlock + 4);
            uint64_t dxt5AlphaBits = 0;
            if (fourCC == 0x35545844u) {
                for (int i = 0; i < 6; ++i) {
                    dxt5AlphaBits |= static_cast<uint64_t>(block[2 + i]) << (8 * i);
                }
            }

            for (int py = 0; py < 4; ++py) {
                const uint64_t y = by * 4ull + static_cast<uint64_t>(py);
                if (y >= height) continue;
                for (int px = 0; px < 4; ++px) {
                    const uint64_t x = bx * 4ull + static_cast<uint64_t>(px);
                    if (x >= width) continue;
                    const int texel = py * 4 + px;
                    Rgba8 c = palette[(colorIndices >> (2 * texel)) & 3u];
                    if (fourCC == 0x33545844u) { // DXT3
                        const uint8_t byte = block[texel >> 1];
                        const uint8_t nibble = (texel & 1) ? static_cast<uint8_t>(byte >> 4)
                                                           : static_cast<uint8_t>(byte & 0x0Fu);
                        c.a = static_cast<uint8_t>(nibble * 17u);
                    } else if (fourCC == 0x35545844u) { // DXT5
                        const unsigned ai = static_cast<unsigned>((dxt5AlphaBits >> (3 * texel)) & 7ull);
                        c.a = alphaPalette[ai];
                    }
                    const size_t off = (static_cast<size_t>(y) * width + static_cast<size_t>(x)) * 4u;
                    out.rgba[off + 0] = c.r;
                    out.rgba[off + 1] = c.g;
                    out.rgba[off + 2] = c.b;
                    out.rgba[off + 3] = c.a;
                }
            }
        }
    }
    return true;
}

struct MaskInfo {
    uint32_t mask = 0;
    int shift = 0;
    int bits = 0;
};

bool analyzeMask(uint32_t mask, uint32_t bitCount, MaskInfo& info) {
    if (mask == 0) return false;
    if (bitCount < 32 && (mask >> bitCount) != 0) return false;
    const int shift = static_cast<int>(std::countr_zero(mask));
    const uint32_t shifted = mask >> shift;
    const int bits = static_cast<int>(std::popcount(shifted));
    const uint32_t expected = bits == 32 ? 0xFFFFFFFFu : ((1u << bits) - 1u);
    if (shifted != expected) return false;
    info = {mask, shift, bits};
    return true;
}

uint8_t extractMasked(uint32_t pixel, const MaskInfo& info) {
    const uint32_t value = (pixel & info.mask) >> info.shift;
    if (info.bits == 8) return static_cast<uint8_t>(value);
    const uint64_t maxValue = (1ull << info.bits) - 1ull;
    return static_cast<uint8_t>((static_cast<uint64_t>(value) * 255ull + maxValue / 2ull) / maxValue);
}

std::string fourCCString(uint32_t fourCC) {
    char chars[4] = {static_cast<char>(fourCC & 0xFFu), static_cast<char>((fourCC >> 8) & 0xFFu),
                     static_cast<char>((fourCC >> 16) & 0xFFu),
                     static_cast<char>((fourCC >> 24) & 0xFFu)};
    bool printable = true;
    for (char c : chars) {
        const unsigned char uc = static_cast<unsigned char>(c);
        if (uc < 0x20 || uc > 0x7E) printable = false;
    }
    if (printable) return std::string(chars, 4);
    static const char* kHex = "0123456789ABCDEF";
    std::string out = "0x";
    for (int shift = 28; shift >= 0; shift -= 4) out += kHex[(fourCC >> shift) & 0xFu];
    return out;
}

std::string unsupportedPixelFormat(const std::string& detail) {
    return "unsupported DDS pixel format" + (detail.empty() ? std::string() : " (" + detail + ")");
}

bool decodeDdsUncompressed(const uint8_t* data, size_t size, uint32_t width, uint32_t height,
                           uint32_t bitCount, uint32_t rMask, uint32_t gMask, uint32_t bMask,
                           uint32_t aMask, TextureImage& out, std::string& err) {
    if (bitCount != 24 && bitCount != 32) {
        err = unsupportedPixelFormat("bit depth " + std::to_string(bitCount));
        return false;
    }
    MaskInfo ri;
    MaskInfo gi;
    MaskInfo bi;
    if (!analyzeMask(rMask, bitCount, ri) || !analyzeMask(gMask, bitCount, gi) ||
        !analyzeMask(bMask, bitCount, bi)) {
        err = unsupportedPixelFormat("invalid RGB channel masks");
        return false;
    }
    if ((rMask & gMask) != 0 || (rMask & bMask) != 0 || (gMask & bMask) != 0) {
        err = unsupportedPixelFormat("overlapping RGB channel masks");
        return false;
    }
    MaskInfo ai;
    const bool hasAlpha = aMask != 0;
    if (hasAlpha) {
        if (!analyzeMask(aMask, bitCount, ai)) {
            err = unsupportedPixelFormat("invalid alpha channel mask");
            return false;
        }
        if ((aMask & (rMask | gMask | bMask)) != 0) {
            err = unsupportedPixelFormat("overlapping alpha channel mask");
            return false;
        }
    }

    const size_t bytesPerPixel = bitCount / 8u;
    const uint64_t rowBytes = static_cast<uint64_t>(width) * bytesPerPixel;
    const uint64_t tail = static_cast<uint64_t>(size) - 128ull;
    auto pitchFits = [&](uint64_t pitch) {
        if (height > 1) {
            if (pitch > tail / static_cast<uint64_t>(height - 1)) return false;
            const uint64_t used = pitch * static_cast<uint64_t>(height - 1);
            if (used > tail || rowBytes > tail - used) return false;
            return true;
        }
        return rowBytes <= tail;
    };

    uint64_t pitch = rowBytes;
    const uint32_t pitchField = readU32LE(data + 20);
    if (static_cast<uint64_t>(pitchField) >= rowBytes && pitchFits(pitchField)) {
        pitch = pitchField;
    }
    if (!pitchFits(pitch)) {
        err = "truncated DDS data";
        return false;
    }

    out.width = static_cast<int>(width);
    out.height = static_cast<int>(height);
    out.rgba.assign(static_cast<size_t>(width) * static_cast<size_t>(height) * 4u, 255);

    for (uint32_t y = 0; y < height; ++y) {
        const uint8_t* row = data + 128u + static_cast<uint64_t>(y) * pitch;
        uint8_t* dst = out.rgba.data() + static_cast<size_t>(y) * static_cast<size_t>(width) * 4u;
        for (uint32_t x = 0; x < width; ++x) {
            const uint8_t* p = row + static_cast<size_t>(x) * bytesPerPixel;
            uint32_t pixel = 0;
            if (bytesPerPixel == 4) {
                pixel = readU32LE(p);
            } else {
                pixel = static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
                        (static_cast<uint32_t>(p[2]) << 16);
            }
            uint8_t* d = dst + static_cast<size_t>(x) * 4u;
            d[0] = extractMasked(pixel, ri);
            d[1] = extractMasked(pixel, gi);
            d[2] = extractMasked(pixel, bi);
            d[3] = hasAlpha ? extractMasked(pixel, ai) : static_cast<uint8_t>(255);
        }
    }
    return true;
}

bool decodeDds(const uint8_t* data, size_t size, TextureImage& out, std::string& err) {
    if (size < 128) {
        err = "truncated DDS header";
        return false;
    }
    if (readU32LE(data + 4) != 124) {
        err = "invalid DDS header size";
        return false;
    }
    const uint32_t height = readU32LE(data + 12);
    const uint32_t width = readU32LE(data + 16);
    if (width == 0 || height == 0) {
        err = "invalid DDS dimensions";
        return false;
    }
    if (!validateDimensions(static_cast<int64_t>(width), static_cast<int64_t>(height), err)) {
        return false;
    }

    const uint8_t* pf = data + 76;
    if (readU32LE(pf) != 32) {
        err = "invalid DDS pixel format size";
        return false;
    }
    const uint32_t pfFlags = readU32LE(pf + 4);
    const uint32_t fourCC = readU32LE(pf + 8);
    const uint32_t bitCount = readU32LE(pf + 12);
    const uint32_t rMask = readU32LE(pf + 16);
    const uint32_t gMask = readU32LE(pf + 20);
    const uint32_t bMask = readU32LE(pf + 24);
    const uint32_t aMask = readU32LE(pf + 28);

    constexpr uint32_t kDdpfFourCC = 0x4u;
    constexpr uint32_t kDdpfYuv = 0x200u;
    constexpr uint32_t kDdpfLuminance = 0x20000u;

    if ((pfFlags & kDdpfFourCC) != 0) {
        switch (fourCC) {
        case 0x31545844u: // "DXT1" / BC1
        case 0x33545844u: // "DXT3" / BC2
        case 0x35545844u: // "DXT5" / BC3
            return decodeDxt(data, size, width, height, fourCC, out, err);
        default:
            err = unsupportedPixelFormat("fourCC '" + fourCCString(fourCC) + "'");
            return false;
        }
    }
    if ((pfFlags & (kDdpfYuv | kDdpfLuminance)) != 0) {
        err = unsupportedPixelFormat("non-RGB pixel format flags");
        return false;
    }
    return decodeDdsUncompressed(data, size, width, height, bitCount, rMask, gMask, bMask, aMask,
                                 out, err);
}

// --- stb_image decoding -----------------------------------------------------

struct StbiFree {
    void operator()(stbi_uc* pixels) const noexcept { stbi_image_free(pixels); }
};

bool decodeWithStb(const uint8_t* data, size_t size, TextureImage& out, std::string& err) {
    if (size > static_cast<size_t>(std::numeric_limits<int>::max())) {
        err = "texture data too large";
        return false;
    }
    const int len = static_cast<int>(size);
    int infoW = 0;
    int infoH = 0;
    int infoComp = 0;
    if (!stbi_info_from_memory(data, len, &infoW, &infoH, &infoComp)) {
        appendStbFailure(err, "unsupported or corrupt image data");
        return false;
    }
    if (!validateDimensions(infoW, infoH, err)) return false;

    int w = 0;
    int h = 0;
    int comp = 0;
    std::unique_ptr<stbi_uc, StbiFree> pixels(stbi_load_from_memory(data, len, &w, &h, &comp, 4));
    if (!pixels) {
        appendStbFailure(err, "failed to decode image data");
        return false;
    }
    if (!validateDimensions(w, h, err)) return false;

    out.width = w;
    out.height = h;
    out.rgba.resize(static_cast<size_t>(w) * static_cast<size_t>(h) * 4u);
    std::memcpy(out.rgba.data(), pixels.get(), out.rgba.size());
    return true;
}

// --- helpers for previews/assets --------------------------------------------

uint8_t toByte(float v) {
    if (!(v > 0.0f)) return 0;
    if (v >= 1.0f) return 255;
    return static_cast<uint8_t>(std::lround(v * 255.0f));
}

std::string lowerAscii(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

std::string normalizePath(const std::string& path) {
    std::string out = path;
    for (char& c : out) {
        if (c == '\\') c = '/';
    }
    return out;
}

std::string baseNameOf(const std::string& path) {
    const size_t pos = path.find_last_of("/\\");
    if (pos == std::string::npos) return path;
    return path.substr(pos + 1);
}

std::string extensionLower(const std::string& path) {
    const size_t slash = path.find_last_of("/\\");
    const size_t start = slash == std::string::npos ? 0 : slash + 1;
    const size_t dot = path.find_last_of('.');
    if (dot == std::string::npos || dot < start) return {};
    return lowerAscii(path.substr(dot + 1));
}

bool isKnownImageExtension(const std::string& ext) {
    return ext == "png" || ext == "jpg" || ext == "jpeg" || ext == "tga" || ext == "bmp" ||
           ext == "dds";
}

} // namespace

Vec4 TextureImage::texel(int x, int y) const {
    if (!valid() || x < 0 || y < 0 || x >= width || y >= height) return Vec4(0.0f);
    const size_t off = (static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)) * 4u;
    return Vec4(static_cast<float>(rgba[off + 0]) / 255.0f, static_cast<float>(rgba[off + 1]) / 255.0f,
                static_cast<float>(rgba[off + 2]) / 255.0f,
                static_cast<float>(rgba[off + 3]) / 255.0f);
}

Result<TextureImage> decodeTexture(const uint8_t* data, size_t size, const std::string& hintName) {
    try {
        const std::string subject = decodeSubject(hintName);
        if (!data || size == 0) {
            return Result<TextureImage>::failure("Failed to decode " + subject +
                                                 ": empty texture data");
        }
        const FormatGuess guess = detectFormat(data, size);
        TextureImage image;
        std::string err;
        bool ok = false;
        if (guess.format == FileFormat::Dds) {
            ok = decodeDds(data, size, image, err);
        } else if (guess.format == FileFormat::Unsupported) {
            err = std::string("unsupported texture format (") + guess.unsupportedName + ")";
        } else {
            ok = decodeWithStb(data, size, image, err);
        }
        if (!ok) {
            if (err.empty()) err = "unknown error";
            return Result<TextureImage>::failure("Failed to decode " + subject + ": " + err);
        }
        return Result<TextureImage>::success(std::move(image));
    } catch (const std::bad_alloc&) {
        return Result<TextureImage>::failure("Failed to decode texture: out of memory");
    }
}

Result<TextureImage> decodeTexture(const std::vector<uint8_t>& bytes, const std::string& hintName) {
    return decodeTexture(bytes.data(), bytes.size(), hintName);
}

Result<std::vector<uint8_t>> encodePng(const TextureImage& image) {
    if (!image.valid()) {
        return Result<std::vector<uint8_t>>::failure("Failed to encode PNG: invalid texture image");
    }
    try {
        if (static_cast<uint64_t>(image.width) * static_cast<uint64_t>(image.height) > kMaxPixels ||
            static_cast<uint64_t>(image.width) * static_cast<uint64_t>(image.height) * 4ull >
                kMaxRgbaBytes) {
            return Result<std::vector<uint8_t>>::failure(
                "Failed to encode PNG: image dimensions exceed safety limit");
        }
        int len = 0;
        const ptrdiff_t stride = static_cast<ptrdiff_t>(image.width) * 4;
        unsigned char* raw = stbi_write_png_to_mem(image.rgba.data(), stride, image.width, image.height,
                                                   4, &len);
        std::unique_ptr<unsigned char, decltype(&std::free)> guard(raw, &std::free);
        if (!raw || len <= 0) {
            return Result<std::vector<uint8_t>>::failure(
                "Failed to encode PNG: encoder returned no data");
        }
        std::vector<uint8_t> bytes(raw, raw + len);
        return Result<std::vector<uint8_t>>::success(std::move(bytes));
    } catch (const std::bad_alloc&) {
        return Result<std::vector<uint8_t>>::failure("Failed to encode PNG: out of memory");
    }
}

Result<TextureAsset> makeTextureAsset(const std::string& name, const TextureImage& image,
                                      const std::string& sourcePath) {
    try {
        auto encoded = encodePng(image);
        if (!encoded.ok()) {
            const std::string msg = firstErrorMessage(encoded.diagnostics, "Failed to encode PNG");
            return Result<TextureAsset>::failure("Failed to create texture asset" +
                                                 (name.empty() ? std::string() : " '" + name + "'") +
                                                 ": " + msg);
        }
        TextureAsset asset;
        asset.name = name.empty() ? std::string("texture.png") : name;
        asset.originalPath = sourcePath;
        asset.format = "png";
        asset.data = std::move(*encoded);
        asset.width = static_cast<uint32_t>(image.width);
        asset.height = static_cast<uint32_t>(image.height);
        return Result<TextureAsset>::success(std::move(asset));
    } catch (const std::bad_alloc&) {
        return Result<TextureAsset>::failure("Failed to create texture asset: out of memory");
    }
}

Result<TextureAsset> loadTextureAsset(const std::string& filePath, const std::string& logicalName) {
    try {
        if (filePath.empty()) {
            return Result<TextureAsset>::failure("Failed to load texture: empty file path");
        }
        std::ifstream in(filePath, std::ios::binary | std::ios::ate);
        if (!in) {
            return Result<TextureAsset>::failure("Failed to load texture '" + filePath +
                                                 "': file not found or cannot be opened");
        }
        const std::streamoff endPos = in.tellg();
        if (endPos < 0) {
            return Result<TextureAsset>::failure("Failed to load texture '" + filePath +
                                                 "': cannot determine file size");
        }
        const uint64_t fileSize = static_cast<uint64_t>(endPos);
        if (fileSize == 0) {
            return Result<TextureAsset>::failure("Failed to load texture '" + filePath +
                                                 "': file is empty");
        }
        if (fileSize > kMaxEncodedFileSize) {
            return Result<TextureAsset>::failure("Failed to load texture '" + filePath +
                                                 "': file is too large (" +
                                                 std::to_string(fileSize) + " bytes)");
        }
        std::vector<uint8_t> bytes(static_cast<size_t>(fileSize));
        in.seekg(0, std::ios::beg);
        if (!in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(fileSize))) {
            return Result<TextureAsset>::failure("Failed to load texture '" + filePath +
                                                 "': failed to read file data");
        }
        auto decoded = decodeTexture(bytes, filePath);
        if (!decoded.ok()) {
            return Result<TextureAsset>::failure(
                "Failed to load texture '" + filePath + "': " +
                firstErrorMessage(decoded.diagnostics, "decode failed"));
        }

        TextureAsset asset;
        std::string base = baseNameOf(filePath);
        if (base.empty()) base = filePath;
        asset.name = logicalName.empty() ? std::move(base) : logicalName;
        asset.originalPath = filePath;
        const std::string ext = extensionLower(filePath);
        if (isKnownImageExtension(ext)) {
            asset.format = ext;
        } else {
            asset.format = formatName(detectFormat(bytes.data(), bytes.size()).format);
            if (asset.format.empty()) asset.format = "png";
        }
        asset.width = static_cast<uint32_t>(decoded->width);
        asset.height = static_cast<uint32_t>(decoded->height);
        asset.data = std::move(bytes);
        return Result<TextureAsset>::success(std::move(asset));
    } catch (const std::bad_alloc&) {
        return Result<TextureAsset>::failure("Failed to load texture '" + filePath +
                                             "': out of memory");
    }
}

TextureImage extractChannel(const TextureImage& image, int channel) {
    if (!image.valid() || channel < 0 || channel > 3) return {};
    try {
        TextureImage out;
        out.width = image.width;
        out.height = image.height;
        const size_t pixels = static_cast<size_t>(image.width) * static_cast<size_t>(image.height);
        out.rgba.resize(pixels * 4u);
        const size_t srcChannel = static_cast<size_t>(channel);
        for (size_t i = 0; i < pixels; ++i) {
            const uint8_t value = image.rgba[i * 4u + srcChannel];
            out.rgba[i * 4u + 0] = value;
            out.rgba[i * 4u + 1] = value;
            out.rgba[i * 4u + 2] = value;
            out.rgba[i * 4u + 3] = 255;
        }
        return out;
    } catch (const std::bad_alloc&) {
        return {};
    }
}

TextureImage makeTeamColorPreview(const TextureImage& image, const Vec3& teamColor) {
    if (!image.valid()) return {};
    try {
        TextureImage out;
        out.width = image.width;
        out.height = image.height;
        const size_t pixels = static_cast<size_t>(image.width) * static_cast<size_t>(image.height);
        out.rgba.resize(pixels * 4u);
        for (size_t i = 0; i < pixels; ++i) {
            const float r = static_cast<float>(image.rgba[i * 4u + 0]) / 255.0f;
            const float g = static_cast<float>(image.rgba[i * 4u + 1]) / 255.0f;
            const float b = static_cast<float>(image.rgba[i * 4u + 2]) / 255.0f;
            out.rgba[i * 4u + 0] = toByte(r * teamColor.r);
            out.rgba[i * 4u + 1] = toByte(g * teamColor.g);
            out.rgba[i * 4u + 2] = toByte(b * teamColor.b);
            out.rgba[i * 4u + 3] = image.rgba[i * 4u + 3];
        }
        return out;
    } catch (const std::bad_alloc&) {
        return {};
    }
}

TextureImage makeGlowPreview(const TextureImage& image) {
    // Emissive/reflection preview: opaque black background, RGB boosted 2x and
    // clipped to 1.0 (dark texels stay dark, bright texels saturate).
    if (!image.valid()) return {};
    try {
        TextureImage out;
        out.width = image.width;
        out.height = image.height;
        const size_t pixels = static_cast<size_t>(image.width) * static_cast<size_t>(image.height);
        out.rgba.resize(pixels * 4u);
        for (size_t i = 0; i < pixels; ++i) {
            out.rgba[i * 4u + 0] = static_cast<uint8_t>(std::min<int>(255, image.rgba[i * 4u + 0] * 2));
            out.rgba[i * 4u + 1] = static_cast<uint8_t>(std::min<int>(255, image.rgba[i * 4u + 1] * 2));
            out.rgba[i * 4u + 2] = static_cast<uint8_t>(std::min<int>(255, image.rgba[i * 4u + 2] * 2));
            out.rgba[i * 4u + 3] = 255;
        }
        return out;
    } catch (const std::bad_alloc&) {
        return {};
    }
}

TextureImage resizeImage(const TextureImage& image, int newWidth, int newHeight) {
    if (!image.valid()) return {};
    newWidth = std::max(1, newWidth);
    newHeight = std::max(1, newHeight);
    try {
        const uint64_t outPixels = static_cast<uint64_t>(newWidth) * static_cast<uint64_t>(newHeight);
        if (outPixels > kMaxPixels || outPixels * 4ull > kMaxRgbaBytes) return {};
        if (newWidth == image.width && newHeight == image.height) return image;

        TextureImage out;
        out.width = newWidth;
        out.height = newHeight;
        out.rgba.resize(static_cast<size_t>(outPixels) * 4u);

        const int sw = image.width;
        const int sh = image.height;
        constexpr size_t kChannels = 4;

        struct Tap {
            int i0 = 0;
            int i1 = 0;
            float w = 0.0f;
        };
        std::vector<Tap> xTaps(static_cast<size_t>(newWidth));
        std::vector<Tap> yTaps(static_cast<size_t>(newHeight));
        for (int x = 0; x < newWidth; ++x) {
            double fx = (static_cast<double>(x) + 0.5) * static_cast<double>(sw) /
                            static_cast<double>(newWidth) -
                        0.5;
            if (fx < 0.0) fx = 0.0;
            if (fx > static_cast<double>(sw - 1)) fx = static_cast<double>(sw - 1);
            int x0 = static_cast<int>(std::floor(fx));
            if (x0 > sw - 1) x0 = sw - 1;
            const int x1 = std::min(x0 + 1, sw - 1);
            const float w = static_cast<float>(fx - static_cast<double>(x0));
            xTaps[static_cast<size_t>(x)] = {x0, x1, w};
        }
        for (int y = 0; y < newHeight; ++y) {
            double fy = (static_cast<double>(y) + 0.5) * static_cast<double>(sh) /
                            static_cast<double>(newHeight) -
                        0.5;
            if (fy < 0.0) fy = 0.0;
            if (fy > static_cast<double>(sh - 1)) fy = static_cast<double>(sh - 1);
            int y0 = static_cast<int>(std::floor(fy));
            if (y0 > sh - 1) y0 = sh - 1;
            const int y1 = std::min(y0 + 1, sh - 1);
            const float w = static_cast<float>(fy - static_cast<double>(y0));
            yTaps[static_cast<size_t>(y)] = {y0, y1, w};
        }

        for (int y = 0; y < newHeight; ++y) {
            const Tap ty = yTaps[static_cast<size_t>(y)];
            const uint8_t* row0 = image.rgba.data() +
                                  static_cast<size_t>(ty.i0) * static_cast<size_t>(sw) * kChannels;
            const uint8_t* row1 = image.rgba.data() +
                                  static_cast<size_t>(ty.i1) * static_cast<size_t>(sw) * kChannels;
            uint8_t* dst = out.rgba.data() + static_cast<size_t>(y) * static_cast<size_t>(newWidth) * kChannels;
            for (int x = 0; x < newWidth; ++x) {
                const Tap tx = xTaps[static_cast<size_t>(x)];
                const uint8_t* p00 = row0 + static_cast<size_t>(tx.i0) * kChannels;
                const uint8_t* p10 = row0 + static_cast<size_t>(tx.i1) * kChannels;
                const uint8_t* p01 = row1 + static_cast<size_t>(tx.i0) * kChannels;
                const uint8_t* p11 = row1 + static_cast<size_t>(tx.i1) * kChannels;
                uint8_t* d = dst + static_cast<size_t>(x) * kChannels;
                for (size_t c = 0; c < kChannels; ++c) {
                    const float top = static_cast<float>(p00[c]) * (1.0f - tx.w) +
                                      static_cast<float>(p10[c]) * tx.w;
                    const float bottom = static_cast<float>(p01[c]) * (1.0f - tx.w) +
                                         static_cast<float>(p11[c]) * tx.w;
                    const float value = top * (1.0f - ty.w) + bottom * ty.w;
                    const long rounded = std::lround(value);
                    d[c] = static_cast<uint8_t>(std::clamp<long>(rounded, 0, 255));
                }
            }
        }
        return out;
    } catch (const std::bad_alloc&) {
        return {};
    }
}

const TextureAsset* findTexture(const Model& model, const std::string& name) {
    try {
        if (name.empty()) return nullptr;

        for (const TextureAsset& asset : model.textures) {
            if (asset.name == name) return &asset;
        }

        const std::string queryPath = lowerAscii(normalizePath(name));
        for (const TextureAsset& asset : model.textures) {
            if (asset.name.empty()) continue;
            if (lowerAscii(normalizePath(asset.name)) == queryPath) return &asset;
        }

        const std::string queryBase = lowerAscii(baseNameOf(queryPath));
        if (queryBase.empty()) return nullptr;
        for (const TextureAsset& asset : model.textures) {
            if (asset.name.empty()) continue;
            const std::string assetBase = lowerAscii(baseNameOf(normalizePath(asset.name)));
            if (assetBase == queryBase) return &asset;
        }
        return nullptr;
    } catch (const std::bad_alloc&) {
        return nullptr;
    }
}

} // namespace rme
