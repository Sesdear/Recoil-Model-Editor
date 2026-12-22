#include <gtest/gtest.h>

#include "TestUtils.h"

#include "core/Model.h"
#include "exporters/PackageExporter.h"
#include "formats/s3o/S3OFormat.h"
#include "materials/Texture.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <initializer_list>
#include <string>
#include <system_error>
#include <vector>

namespace rme {
namespace {

using namespace rme::test;

struct Pixel {
    uint8_t r = 0;
    uint8_t g = 0;
    uint8_t b = 0;
    uint8_t a = 255;
};

TextureImage makeImageFromPixels(int width, int height, const std::vector<Pixel>& pixels) {
    TextureImage image;
    image.width = width;
    image.height = height;
    image.rgba.resize(pixels.size() * 4u);
    for (size_t i = 0; i < pixels.size(); ++i) {
        image.rgba[i * 4u + 0] = pixels[i].r;
        image.rgba[i * 4u + 1] = pixels[i].g;
        image.rgba[i * 4u + 2] = pixels[i].b;
        image.rgba[i * 4u + 3] = pixels[i].a;
    }
    return image;
}

/// 4x3 image with a distinct colour/alpha value per texel; top and bottom rows
/// differ strongly so flips, channel swaps and alpha loss are all detectable.
TextureImage makeTgaSampleImage() {
    return makeImageFromPixels(
        4, 3,
        {
            {17, 34, 51, 255},   {102, 153, 204, 220}, {255, 128, 64, 128},
            {5, 250, 123, 64},   {200, 10, 70, 255},   {31, 211, 145, 32},
            {90, 80, 240, 200},  {170, 60, 15, 255},   {45, 190, 75, 150},
            {111, 22, 188, 10},  {230, 245, 250, 255}, {64, 128, 192, 99},
        });
}

TextureImage makePatternImage(int width, int height, bool withAlpha) {
    TextureImage image;
    image.width = width;
    image.height = height;
    image.rgba.resize(static_cast<size_t>(width) * static_cast<size_t>(height) * 4u);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const size_t off =
                (static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)) * 4u;
            image.rgba[off + 0] = static_cast<uint8_t>((x * 73 + y * 29 + 17) & 0xFF);
            image.rgba[off + 1] = static_cast<uint8_t>((x * 31 + y * 97 + 43) & 0xFF);
            image.rgba[off + 2] = static_cast<uint8_t>((x * 109 + y * 53 + 71) & 0xFF);
            image.rgba[off + 3] =
                withAlpha ? static_cast<uint8_t>(32 + ((x * 59 + y * 89) % 200)) : 255;
        }
    }
    return image;
}

TextureImage withOpaqueAlpha(TextureImage image) {
    for (size_t i = 3; i < image.rgba.size(); i += 4u) image.rgba[i] = 255;
    return image;
}

Pixel pixelAt(const TextureImage& image, int x, int y) {
    const size_t off =
        (static_cast<size_t>(y) * static_cast<size_t>(image.width) + static_cast<size_t>(x)) * 4u;
    return Pixel{image.rgba[off + 0], image.rgba[off + 1], image.rgba[off + 2],
                 image.rgba[off + 3]};
}

void expectImagesEqual(const TextureImage& actual, const TextureImage& expected,
                       bool compareAlpha, const std::string& label) {
    ASSERT_TRUE(actual.valid()) << label << ": actual image is invalid";
    ASSERT_TRUE(expected.valid()) << label << ": expected image is invalid";
    ASSERT_EQ(actual.width, expected.width) << label;
    ASSERT_EQ(actual.height, expected.height) << label;
    for (int y = 0; y < expected.height; ++y) {
        for (int x = 0; x < expected.width; ++x) {
            const size_t off = (static_cast<size_t>(y) * static_cast<size_t>(expected.width) +
                                static_cast<size_t>(x)) *
                               4u;
            const std::string at =
                label + " at (" + std::to_string(x) + "," + std::to_string(y) + ")";
            EXPECT_EQ(static_cast<int>(actual.rgba[off + 0]),
                      static_cast<int>(expected.rgba[off + 0]))
                << at << " R";
            EXPECT_EQ(static_cast<int>(actual.rgba[off + 1]),
                      static_cast<int>(expected.rgba[off + 1]))
                << at << " G";
            EXPECT_EQ(static_cast<int>(actual.rgba[off + 2]),
                      static_cast<int>(expected.rgba[off + 2]))
                << at << " B";
            const int expectedAlpha =
                compareAlpha ? static_cast<int>(expected.rgba[off + 3]) : 255;
            EXPECT_EQ(static_cast<int>(actual.rgba[off + 3]), expectedAlpha) << at << " A";
        }
    }
}

/// Validates a standard 18-byte true-color TGA header written top-left.
void expectTgaHeader(const std::vector<uint8_t>& data, int width, int height, int bitDepth,
                     int imageType, const std::string& label) {
    SCOPED_TRACE(label);
    ASSERT_GE(data.size(), 18u) << "TGA file is shorter than its header";
    EXPECT_EQ(static_cast<int>(data[0]), 0) << "ID length";
    EXPECT_EQ(static_cast<int>(data[1]), 0) << "colour map type";
    EXPECT_EQ(static_cast<int>(data[2]), imageType) << "image type";
    for (int i = 3; i <= 7; ++i) {
        EXPECT_EQ(static_cast<int>(data[i]), 0) << "colour map spec byte " << i;
    }
    const int headerWidth =
        static_cast<int>(data[12]) | (static_cast<int>(data[13]) << 8);
    const int headerHeight =
        static_cast<int>(data[14]) | (static_cast<int>(data[15]) << 8);
    EXPECT_EQ(headerWidth, width) << "header width (LE)";
    EXPECT_EQ(headerHeight, height) << "header height (LE)";
    EXPECT_EQ(static_cast<int>(data[16]), bitDepth) << "pixel depth";
    EXPECT_EQ(static_cast<int>(data[17]) & 0x20, 0x20) << "descriptor top-left bit";
    EXPECT_EQ(static_cast<int>(data[17]) & 0x0F, bitDepth == 32 ? 8 : 0)
        << "descriptor alpha bits";
}

void expectTgaTextureFile(const std::string& path, const TextureImage& expected,
                          bool compareAlpha, int expectedBitDepth, int expectedImageType,
                          const std::string& label) {
    ASSERT_TRUE(fileExists(path)) << label << ": missing file " << path;
    const std::vector<uint8_t> bytes = readBytes(path);
    ASSERT_FALSE(bytes.empty()) << label << ": empty file " << path;
    expectTgaHeader(bytes, expected.width, expected.height, expectedBitDepth, expectedImageType,
                    label);
    auto decoded = decodeTexture(bytes, path);
    ASSERT_TRUE(decoded.ok()) << label << ": " << joinDiagnostics(decoded.diagnostics);
    expectImagesEqual(*decoded, expected, compareAlpha, label);
}

void expectPngTextureFile(const std::string& path, const TextureImage& expected,
                          const std::string& label) {
    ASSERT_TRUE(fileExists(path)) << label << ": missing file " << path;
    const std::vector<uint8_t> bytes = readBytes(path);
    ASSERT_GE(bytes.size(), 8u) << label << ": file too short for PNG";
    static constexpr uint8_t kPngMagic[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    EXPECT_EQ(std::memcmp(bytes.data(), kPngMagic, sizeof(kPngMagic)), 0)
        << label << ": missing PNG signature";
    auto decoded = decodeTexture(bytes, path);
    ASSERT_TRUE(decoded.ok()) << label << ": " << joinDiagnostics(decoded.diagnostics);
    expectImagesEqual(*decoded, expected, true, label);
}

std::string diagnosticsText(const std::vector<Diagnostic>& diagnostics) {
    std::string text;
    for (const Diagnostic& diagnostic : diagnostics) {
        text += diagnostic.message;
        text += '\n';
    }
    return text;
}

std::string asciiLower(std::string text) {
    for (char& c : text) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return text;
}

bool containsAnyIgnoreCase(const std::string& text,
                           std::initializer_list<const char*> needles) {
    const std::string lower = asciiLower(text);
    for (const char* needle : needles) {
        if (lower.find(asciiLower(needle)) != std::string::npos) return true;
    }
    return false;
}

std::vector<std::string> listRelativeFiles(const std::string& root) {
    std::vector<std::string> files;
    std::error_code ec;
    if (!std::filesystem::is_directory(root, ec) || ec) return files;
    for (std::filesystem::recursive_directory_iterator it(root, ec), end;
         !ec && it != end; it.increment(ec)) {
        std::error_code entryEc;
        if (!it->is_regular_file(entryEc) || entryEc) continue;
        const std::filesystem::path relative = it->path().lexically_relative(root);
        files.push_back(relative.generic_string());
    }
    std::sort(files.begin(), files.end());
    return files;
}

void expectFileSet(const std::string& root, std::vector<std::string> expected,
                   const std::string& label) {
    std::sort(expected.begin(), expected.end());
    const std::vector<std::string> actual = listRelativeFiles(root);
    EXPECT_EQ(actual, expected) << label;
}

void expectNoFilesWritten(const std::string& root, const std::string& label) {
    const std::vector<std::string> files = listRelativeFiles(root);
    EXPECT_TRUE(files.empty()) << label << ": unexpected files written";
}

bool containsEntry(const std::vector<std::string>& entries, const std::string& value) {
    return std::find(entries.begin(), entries.end(), value) != entries.end();
}

std::string normalizePathForCompare(const std::string& path) {
    return std::filesystem::path(path).lexically_normal().generic_string();
}

bool filesWrittenContainsPath(const std::vector<std::string>& entries,
                              const std::string& expectedPath,
                              const std::string& relativeSuffix) {
    const std::string expected = normalizePathForCompare(expectedPath);
    const std::string suffix = normalizePathForCompare(relativeSuffix);
    for (const std::string& entry : entries) {
        const std::string normalized = normalizePathForCompare(entry);
        if (normalized == expected) return true;
        if (normalized.size() >= suffix.size() &&
            normalized.compare(normalized.size() - suffix.size(), suffix.size(), suffix) == 0) {
            return true;
        }
    }
    return false;
}

TextureAsset makePngAsset(const std::string& name, const TextureImage& image) {
    auto result = makeTextureAsset(name, image);
    EXPECT_TRUE(result.ok()) << joinDiagnostics(result.diagnostics);
    return result.ok() ? *result : TextureAsset{};
}

Model makeTwoTextureModel(const std::string& unitName, const TextureImage& rgbImage,
                          const TextureImage& rgbaImage) {
    Model model = makeDefaultModelWithCube(unitName);
    model.name = unitName;
    model.textures.clear();
    model.textures.push_back(makePngAsset("unittextures/unit_tex1.png", rgbImage));
    model.textures.push_back(makePngAsset("unittextures/unit_tex2.png", rgbaImage));
    model.texture1 = "unittextures/unit_tex1.png";
    model.texture2 = "unittextures/unit_tex2.png";
    model.materials[0].colorTexture = model.texture1;
    model.materials[0].otherTexture = model.texture2;

    ExportSettings& settings = model.exportSettings;
    settings.outputDirectory.clear();
    settings.unitName = unitName;
    settings.objectName = unitName + ".s3o";
    settings.scriptName = unitName;
    settings.modelRelativePath.clear();
    settings.unitDefRelativePath.clear();
    settings.scriptRelativePath.clear();
    settings.collisionLuaRelativePath.clear();
    settings.textureDir = "unittextures";
    settings.exportTextures = true;
    settings.textureFormat = TextureExportFormat::Tga;
    settings.textureColorDepth = TgaColorDepth::Auto;
    settings.texturePreserveAlpha = true;
    settings.textureRleCompression = false;
    settings.textureConvertOnExport = true;
    return model;
}

Result<PackageExportResult> exportTexturesOnly(const Model& model,
                                               const std::string& outputDirectory) {
    PackageExportOptions options;
    options.outputDirectory = outputDirectory;
    options.exportScripts = false;
    options.exportTextures = true;
    return exportFullPackage(model, options);
}

// ---------------------------------------------------------------------------
// TGA codec
// ---------------------------------------------------------------------------

TEST(TextureConversionTest, TgaEncodingRgb24AndRgba32PixelPerfect) {
    const TextureImage image = makeTgaSampleImage();
    ASSERT_TRUE(image.valid());
    EXPECT_EQ(image.width, 4);
    EXPECT_EQ(image.height, 3);
    EXPECT_TRUE(textureImageHasAlpha(image));
    EXPECT_FALSE(textureImageHasAlpha(withOpaqueAlpha(image)));

    // 24-bit uncompressed: header, raw BGR top-left payload order and decode.
    {
        auto encoded = encodeTga(image, 24, false);
        ASSERT_TRUE(encoded.ok()) << joinDiagnostics(encoded.diagnostics);
        const std::vector<uint8_t> bytes = *encoded;
        expectTgaHeader(bytes, 4, 3, 24, 2, "TGA 24-bit uncompressed");
        ASSERT_EQ(bytes.size(), 18u + 4u * 3u * 3u);
        const Pixel first = pixelAt(image, 0, 0);
        EXPECT_EQ(static_cast<int>(bytes[18]), static_cast<int>(first.b));
        EXPECT_EQ(static_cast<int>(bytes[19]), static_cast<int>(first.g));
        EXPECT_EQ(static_cast<int>(bytes[20]), static_cast<int>(first.r));
        const size_t lastOff = 18u + (4u * 3u - 1u) * 3u;
        const Pixel last = pixelAt(image, 3, 2);
        EXPECT_EQ(static_cast<int>(bytes[lastOff + 0]), static_cast<int>(last.b));
        EXPECT_EQ(static_cast<int>(bytes[lastOff + 1]), static_cast<int>(last.g));
        EXPECT_EQ(static_cast<int>(bytes[lastOff + 2]), static_cast<int>(last.r));

        auto decoded = decodeTexture(bytes, "rgb24.tga");
        ASSERT_TRUE(decoded.ok()) << joinDiagnostics(decoded.diagnostics);
        expectImagesEqual(*decoded, image, false, "TGA 24-bit uncompressed decode");
    }

    // 24-bit RLE.
    {
        auto encoded = encodeTga(image, 24, true);
        ASSERT_TRUE(encoded.ok()) << joinDiagnostics(encoded.diagnostics);
        const std::vector<uint8_t> bytes = *encoded;
        expectTgaHeader(bytes, 4, 3, 24, 10, "TGA 24-bit RLE");
        auto decoded = decodeTexture(bytes, "rgb24_rle.tga");
        ASSERT_TRUE(decoded.ok()) << joinDiagnostics(decoded.diagnostics);
        expectImagesEqual(*decoded, image, false, "TGA 24-bit RLE decode");
    }

    // 32-bit uncompressed preserves every RGBA channel and raw BGRA order.
    {
        auto encoded = encodeTga(image, 32, false);
        ASSERT_TRUE(encoded.ok()) << joinDiagnostics(encoded.diagnostics);
        const std::vector<uint8_t> bytes = *encoded;
        expectTgaHeader(bytes, 4, 3, 32, 2, "TGA 32-bit uncompressed");
        ASSERT_EQ(bytes.size(), 18u + 4u * 3u * 4u);
        const Pixel first = pixelAt(image, 0, 0);
        EXPECT_EQ(static_cast<int>(bytes[18]), static_cast<int>(first.b));
        EXPECT_EQ(static_cast<int>(bytes[19]), static_cast<int>(first.g));
        EXPECT_EQ(static_cast<int>(bytes[20]), static_cast<int>(first.r));
        EXPECT_EQ(static_cast<int>(bytes[21]), static_cast<int>(first.a));
        const size_t lastOff = 18u + (4u * 3u - 1u) * 4u;
        const Pixel last = pixelAt(image, 3, 2);
        EXPECT_EQ(static_cast<int>(bytes[lastOff + 0]), static_cast<int>(last.b));
        EXPECT_EQ(static_cast<int>(bytes[lastOff + 1]), static_cast<int>(last.g));
        EXPECT_EQ(static_cast<int>(bytes[lastOff + 2]), static_cast<int>(last.r));
        EXPECT_EQ(static_cast<int>(bytes[lastOff + 3]), static_cast<int>(last.a));

        auto decoded = decodeTexture(bytes, "rgba32.tga");
        ASSERT_TRUE(decoded.ok()) << joinDiagnostics(decoded.diagnostics);
        expectImagesEqual(*decoded, image, true, "TGA 32-bit uncompressed decode");
    }

    // 32-bit RLE preserves alpha and orientation losslessly.
    {
        auto encoded = encodeTga(image, 32, true);
        ASSERT_TRUE(encoded.ok()) << joinDiagnostics(encoded.diagnostics);
        const std::vector<uint8_t> bytes = *encoded;
        expectTgaHeader(bytes, 4, 3, 32, 10, "TGA 32-bit RLE");
        auto decoded = decodeTexture(bytes, "rgba32_rle.tga");
        ASSERT_TRUE(decoded.ok()) << joinDiagnostics(decoded.diagnostics);
        expectImagesEqual(*decoded, image, true, "TGA 32-bit RLE decode");
    }

    // Invalid images fail cleanly.
    {
        TextureImage empty;
        auto result = encodeTga(empty, 24);
        EXPECT_FALSE(result.ok());
        EXPECT_TRUE(hasError(result.diagnostics));

        TextureImage truncated = image;
        truncated.rgba.resize(truncated.rgba.size() - 1u);
        result = encodeTga(truncated, 32);
        EXPECT_FALSE(result.ok());
        EXPECT_TRUE(hasError(result.diagnostics));

        TextureImage negative = image;
        negative.width = -4;
        result = encodeTga(negative, 24);
        EXPECT_FALSE(result.ok());
        EXPECT_TRUE(hasError(result.diagnostics));
    }

    // Only 24-bit and 32-bit TGA are supported, for both RLE modes.
    for (int bitDepth : {0, 8, 16, -24, 48}) {
        SCOPED_TRACE(bitDepth);
        auto plain = encodeTga(image, bitDepth, false);
        EXPECT_FALSE(plain.ok());
        EXPECT_TRUE(hasError(plain.diagnostics));
        auto rle = encodeTga(image, bitDepth, true);
        EXPECT_FALSE(rle.ok());
        EXPECT_TRUE(hasError(rle.diagnostics));
    }
}

TEST(TextureConversionTest, ConvertTextureAssetFormatsAndOptions) {
    const TextureImage rgbImage = makePatternImage(4, 3, false);
    const TextureImage rgbaImage = makePatternImage(4, 3, true);
    ASSERT_TRUE(rgbImage.valid());
    ASSERT_TRUE(rgbaImage.valid());
    EXPECT_FALSE(textureImageHasAlpha(rgbImage));
    EXPECT_TRUE(textureImageHasAlpha(rgbaImage));

    auto rgbAssetRes = makeTextureAsset("unittextures/rgb_tex.png", rgbImage, "source/rgb_tex.png");
    ASSERT_TRUE(rgbAssetRes.ok()) << joinDiagnostics(rgbAssetRes.diagnostics);
    const TextureAsset rgbAsset = *rgbAssetRes;
    ASSERT_EQ(rgbAsset.format, "png");
    ASSERT_FALSE(rgbAsset.data.empty());
    const std::vector<uint8_t> rgbOriginalData = rgbAsset.data;
    auto rgbPng = decodeTexture(rgbAsset.data, rgbAsset.name);
    ASSERT_TRUE(rgbPng.ok()) << joinDiagnostics(rgbPng.diagnostics);
    expectImagesEqual(*rgbPng, rgbImage, false, "source RGB PNG");

    auto rgbaAssetRes =
        makeTextureAsset("unittextures/rgba_tex.png", rgbaImage, "source/rgba_tex.png");
    ASSERT_TRUE(rgbaAssetRes.ok()) << joinDiagnostics(rgbaAssetRes.diagnostics);
    const TextureAsset rgbaAsset = *rgbaAssetRes;
    ASSERT_EQ(rgbaAsset.format, "png");
    ASSERT_FALSE(rgbaAsset.data.empty());
    const std::vector<uint8_t> rgbaOriginalData = rgbaAsset.data;
    auto rgbaPng = decodeTexture(rgbaAsset.data, rgbaAsset.name);
    ASSERT_TRUE(rgbaPng.ok()) << joinDiagnostics(rgbaPng.diagnostics);
    expectImagesEqual(*rgbaPng, rgbaImage, true, "source RGBA PNG");

    // Defaults: TGA, Auto -> 24-bit RGB for opaque image.
    {
        auto converted = convertTextureAsset(rgbAsset);
        ASSERT_TRUE(converted.ok()) << joinDiagnostics(converted.diagnostics);
        const TextureConversionResult& result = *converted;
        EXPECT_EQ(result.format, "tga");
        EXPECT_EQ(result.bitDepth, 24);
        EXPECT_EQ(result.channels, 3);
        EXPECT_FALSE(result.hasAlpha);
        EXPECT_EQ(result.width, 4u);
        EXPECT_EQ(result.height, 3u);
        EXPECT_EQ(result.sourceBytes, rgbOriginalData.size());
        expectTgaHeader(result.data, 4, 3, 24, 2, "convert RGB default TGA");
        auto decoded = decodeTexture(result.data, "rgb_tex.tga");
        ASSERT_TRUE(decoded.ok()) << joinDiagnostics(decoded.diagnostics);
        expectImagesEqual(*decoded, *rgbPng, false, "convert RGB default TGA decode");
        EXPECT_EQ(rgbAsset.data, rgbOriginalData);
    }

    // Defaults: TGA, Auto -> 32-bit RGBA when the image has alpha.
    {
        auto converted = convertTextureAsset(rgbaAsset);
        ASSERT_TRUE(converted.ok()) << joinDiagnostics(converted.diagnostics);
        const TextureConversionResult& result = *converted;
        EXPECT_EQ(result.format, "tga");
        EXPECT_EQ(result.bitDepth, 32);
        EXPECT_EQ(result.channels, 4);
        EXPECT_TRUE(result.hasAlpha);
        EXPECT_EQ(result.width, 4u);
        EXPECT_EQ(result.height, 3u);
        EXPECT_EQ(result.sourceBytes, rgbaOriginalData.size());
        expectTgaHeader(result.data, 4, 3, 32, 2, "convert RGBA default TGA");
        auto decoded = decodeTexture(result.data, "rgba_tex.tga");
        ASSERT_TRUE(decoded.ok()) << joinDiagnostics(decoded.diagnostics);
        expectImagesEqual(*decoded, *rgbaPng, true, "convert RGBA default TGA decode");
        EXPECT_EQ(rgbaAsset.data, rgbaOriginalData);
    }

    // preserveAlpha=false drops the alpha channel to 24-bit opaque RGB.
    {
        TextureExportOptions options;
        options.preserveAlpha = false;
        auto converted = convertTextureAsset(rgbaAsset, options);
        ASSERT_TRUE(converted.ok()) << joinDiagnostics(converted.diagnostics);
        EXPECT_EQ(converted->format, "tga");
        EXPECT_EQ(converted->bitDepth, 24);
        EXPECT_EQ(converted->channels, 3);
        EXPECT_FALSE(converted->hasAlpha);
        expectTgaHeader(converted->data, 4, 3, 24, 2, "convert RGBA preserveAlpha=false");
        auto decoded = decodeTexture(converted->data, "rgba_tex_24.tga");
        ASSERT_TRUE(decoded.ok()) << joinDiagnostics(decoded.diagnostics);
        expectImagesEqual(*decoded, *rgbaPng, false, "convert RGBA preserveAlpha=false decode");
    }

    // Explicit Rgba32 forces a 32-bit TGA even for an opaque source.
    {
        TextureExportOptions options;
        options.colorDepth = TgaColorDepth::Rgba32;
        auto converted = convertTextureAsset(rgbAsset, options);
        ASSERT_TRUE(converted.ok()) << joinDiagnostics(converted.diagnostics);
        EXPECT_EQ(converted->format, "tga");
        EXPECT_EQ(converted->bitDepth, 32);
        EXPECT_EQ(converted->channels, 4);
        expectTgaHeader(converted->data, 4, 3, 32, 2, "convert RGB forced Rgba32");
        auto decoded = decodeTexture(converted->data, "rgb_tex_32.tga");
        ASSERT_TRUE(decoded.ok()) << joinDiagnostics(decoded.diagnostics);
        expectImagesEqual(*decoded, *rgbPng, true, "convert RGB forced Rgba32 decode");
    }

    // Explicit Rgb24 overrides the auto alpha detection.
    {
        TextureExportOptions options;
        options.colorDepth = TgaColorDepth::Rgb24;
        auto converted = convertTextureAsset(rgbaAsset, options);
        ASSERT_TRUE(converted.ok()) << joinDiagnostics(converted.diagnostics);
        EXPECT_EQ(converted->format, "tga");
        EXPECT_EQ(converted->bitDepth, 24);
        EXPECT_EQ(converted->channels, 3);
        expectTgaHeader(converted->data, 4, 3, 24, 2, "convert RGBA forced Rgb24");
        auto decoded = decodeTexture(converted->data, "rgba_tex_forced24.tga");
        ASSERT_TRUE(decoded.ok()) << joinDiagnostics(decoded.diagnostics);
        expectImagesEqual(*decoded, *rgbaPng, false, "convert RGBA forced Rgb24 decode");
    }

    // RLE emits image type 10 for both 24-bit and 32-bit output and decodes
    // pixel-exactly.
    {
        TextureExportOptions options;
        options.rleCompression = true;
        auto convertedRgb = convertTextureAsset(rgbAsset, options);
        ASSERT_TRUE(convertedRgb.ok()) << joinDiagnostics(convertedRgb.diagnostics);
        EXPECT_EQ(convertedRgb->format, "tga");
        EXPECT_EQ(convertedRgb->bitDepth, 24);
        expectTgaHeader(convertedRgb->data, 4, 3, 24, 10, "convert RGB RLE TGA");
        auto decodedRgb = decodeTexture(convertedRgb->data, "rgb_tex_rle.tga");
        ASSERT_TRUE(decodedRgb.ok()) << joinDiagnostics(decodedRgb.diagnostics);
        expectImagesEqual(*decodedRgb, *rgbPng, false, "convert RGB RLE TGA decode");

        auto convertedRgba = convertTextureAsset(rgbaAsset, options);
        ASSERT_TRUE(convertedRgba.ok()) << joinDiagnostics(convertedRgba.diagnostics);
        EXPECT_EQ(convertedRgba->format, "tga");
        EXPECT_EQ(convertedRgba->bitDepth, 32);
        expectTgaHeader(convertedRgba->data, 4, 3, 32, 10, "convert RGBA RLE TGA");
        auto decodedRgba = decodeTexture(convertedRgba->data, "rgba_tex_rle.tga");
        ASSERT_TRUE(decodedRgba.ok()) << joinDiagnostics(decodedRgba.diagnostics);
        expectImagesEqual(*decodedRgba, *rgbaPng, true, "convert RGBA RLE TGA decode");
    }

    // PNG output decodes pixel-exactly for both opaque RGB and RGBA sources.
    {
        TextureExportOptions options;
        options.format = TextureExportFormat::Png;
        auto convertedRgb = convertTextureAsset(rgbAsset, options);
        ASSERT_TRUE(convertedRgb.ok()) << joinDiagnostics(convertedRgb.diagnostics);
        EXPECT_EQ(convertedRgb->format, "png");
        EXPECT_EQ(convertedRgb->width, 4u);
        EXPECT_EQ(convertedRgb->height, 3u);
        EXPECT_EQ(convertedRgb->sourceBytes, rgbOriginalData.size());
        ASSERT_GE(convertedRgb->data.size(), 8u);
        static constexpr uint8_t kPngMagic[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
        EXPECT_EQ(std::memcmp(convertedRgb->data.data(), kPngMagic, sizeof(kPngMagic)), 0);
        auto decodedRgb = decodeTexture(convertedRgb->data, "rgb_tex_out.png");
        ASSERT_TRUE(decodedRgb.ok()) << joinDiagnostics(decodedRgb.diagnostics);
        expectImagesEqual(*decodedRgb, *rgbPng, false, "convert RGB to PNG decode");

        auto convertedRgba = convertTextureAsset(rgbaAsset, options);
        ASSERT_TRUE(convertedRgba.ok()) << joinDiagnostics(convertedRgba.diagnostics);
        EXPECT_EQ(convertedRgba->format, "png");
        EXPECT_EQ(convertedRgba->width, 4u);
        EXPECT_EQ(convertedRgba->height, 3u);
        EXPECT_EQ(convertedRgba->sourceBytes, rgbaOriginalData.size());
        ASSERT_GE(convertedRgba->data.size(), 8u);
        EXPECT_EQ(std::memcmp(convertedRgba->data.data(), kPngMagic, sizeof(kPngMagic)), 0);
        auto decodedRgba = decodeTexture(convertedRgba->data, "rgba_tex_out.png");
        ASSERT_TRUE(decodedRgba.ok()) << joinDiagnostics(decodedRgba.diagnostics);
        expectImagesEqual(*decodedRgba, *rgbaPng, true, "convert RGBA to PNG decode");

        EXPECT_EQ(rgbAsset.data, rgbOriginalData);
        EXPECT_EQ(rgbaAsset.data, rgbaOriginalData);
    }

    // Original returns the embedded bytes untouched.
    {
        TextureExportOptions options;
        options.format = TextureExportFormat::Original;
        auto convertedRgb = convertTextureAsset(rgbAsset, options);
        ASSERT_TRUE(convertedRgb.ok()) << joinDiagnostics(convertedRgb.diagnostics);
        EXPECT_EQ(convertedRgb->format, "png");
        EXPECT_EQ(convertedRgb->data, rgbOriginalData);
        EXPECT_EQ(convertedRgb->width, 4u);
        EXPECT_EQ(convertedRgb->height, 3u);
        EXPECT_EQ(convertedRgb->sourceBytes, rgbOriginalData.size());

        auto convertedRgba = convertTextureAsset(rgbaAsset, options);
        ASSERT_TRUE(convertedRgba.ok()) << joinDiagnostics(convertedRgba.diagnostics);
        EXPECT_EQ(convertedRgba->format, "png");
        EXPECT_EQ(convertedRgba->data, rgbaOriginalData);
        EXPECT_EQ(convertedRgba->width, 4u);
        EXPECT_EQ(convertedRgba->height, 3u);
        EXPECT_EQ(convertedRgba->sourceBytes, rgbaOriginalData.size());
    }

    EXPECT_EQ(textureExportExtension(TextureExportFormat::Tga), "tga");
    EXPECT_EQ(textureExportExtension(TextureExportFormat::Png), "png");
    EXPECT_EQ(textureExportExtension(TextureExportFormat::Original), "");

    // Corrupt PNG bytes fail with diagnostics naming the asset; no result data.
    {
        TextureAsset corrupt;
        corrupt.name = "unittextures/broken_tex.png";
        corrupt.originalPath = "source/broken_tex.png";
        corrupt.format = "png";
        corrupt.width = 4;
        corrupt.height = 3;
        corrupt.data = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x01};
        auto failed = convertTextureAsset(corrupt);
        EXPECT_FALSE(failed.ok());
        EXPECT_TRUE(hasError(failed.diagnostics));
        const std::string diag = diagnosticsText(failed.diagnostics);
        EXPECT_NE(diag.find("broken_tex.png"), std::string::npos) << diag;
    }

    // Empty asset data likewise fails cleanly with the asset named.
    {
        TextureAsset empty;
        empty.name = "unittextures/empty_tex.png";
        empty.originalPath = "source/empty_tex.png";
        empty.format = "png";
        auto failed = convertTextureAsset(empty);
        EXPECT_FALSE(failed.ok());
        EXPECT_TRUE(hasError(failed.diagnostics));
        const std::string diag = diagnosticsText(failed.diagnostics);
        EXPECT_NE(diag.find("empty_tex.png"), std::string::npos) << diag;
    }
}

// ---------------------------------------------------------------------------
// Package export integration
// ---------------------------------------------------------------------------

TEST(TgaExportIntegrationTest, ExportPackageConvertsTexture1AndTexture2ToTga) {
    const TextureImage rgbImage = makePatternImage(4, 4, false);
    const TextureImage rgbaImage = makePatternImage(4, 4, true);
    ASSERT_TRUE(rgbImage.valid());
    ASSERT_TRUE(rgbaImage.valid());

    const Model baseModel = makeTwoTextureModel("unit", rgbImage, rgbaImage);
    ASSERT_EQ(baseModel.textures.size(), 2u);
    ASSERT_EQ(baseModel.textures[0].name, "unittextures/unit_tex1.png");
    ASSERT_EQ(baseModel.textures[1].name, "unittextures/unit_tex2.png");
    const std::vector<uint8_t> originalTex1Bytes = baseModel.textures[0].data;
    const std::vector<uint8_t> originalTex2Bytes = baseModel.textures[1].data;
    ASSERT_FALSE(originalTex1Bytes.empty());
    ASSERT_FALSE(originalTex2Bytes.empty());

    auto expectedRgb = decodeTexture(originalTex1Bytes, baseModel.textures[0].name);
    auto expectedRgba = decodeTexture(originalTex2Bytes, baseModel.textures[1].name);
    ASSERT_TRUE(expectedRgb.ok()) << joinDiagnostics(expectedRgb.diagnostics);
    ASSERT_TRUE(expectedRgba.ok()) << joinDiagnostics(expectedRgba.diagnostics);
    expectImagesEqual(*expectedRgb, rgbImage, false, "embedded RGB PNG");
    expectImagesEqual(*expectedRgba, rgbaImage, true, "embedded RGBA PNG");

    // Default export settings: PNG assets become 24/32-bit TGA files and the
    // S3O references their basenames.
    {
        TempDir tmp("package_tga_");
        const std::string outDir = tmp.file("out");
        Model model = baseModel;
        auto res = exportTexturesOnly(model, outDir);
        ASSERT_TRUE(res.ok()) << joinDiagnostics(res.diagnostics);
        EXPECT_FALSE(hasError(res->diagnostics));

        const std::vector<std::string> expectedFiles = {
            "objects3d/unit.s3o",
            "unittextures/unit_tex1.tga",
            "unittextures/unit_tex2.tga",
        };
        for (const std::string& rel : expectedFiles) {
            EXPECT_TRUE(containsEntry(res->filesWritten, rel)) << rel;
            EXPECT_TRUE(fileExists(tmp.file("out/" + rel))) << rel;
        }
        EXPECT_EQ(res->filesWritten.size(), expectedFiles.size());
        EXPECT_FALSE(containsEntry(res->filesWritten, "unittextures/unit_tex1.png"));
        EXPECT_FALSE(containsEntry(res->filesWritten, "unittextures/unit_tex2.png"));
        expectFileSet(outDir, expectedFiles, "default TGA package output");
        EXPECT_FALSE(fileExists(outDir + "/unittextures/unit_tex1.png"));
        EXPECT_FALSE(fileExists(outDir + "/unittextures/unit_tex2.png"));

        auto parsed = s3o::readFile(outDir + "/objects3d/unit.s3o");
        ASSERT_TRUE(parsed.ok()) << joinDiagnostics(parsed.diagnostics);
        EXPECT_EQ(parsed->texture1, "unit_tex1.tga");
        EXPECT_EQ(parsed->texture2, "unit_tex2.tga");

        expectTgaTextureFile(outDir + "/unittextures/unit_tex1.tga", *expectedRgb, false, 24, 2,
                             "default texture1 TGA");
        expectTgaTextureFile(outDir + "/unittextures/unit_tex2.tga", *expectedRgba, true, 32, 2,
                             "default texture2 TGA");

        ASSERT_EQ(model.textures.size(), 2u);
        EXPECT_EQ(model.textures[0].name, "unittextures/unit_tex1.png");
        EXPECT_EQ(model.textures[0].data, originalTex1Bytes);
        EXPECT_EQ(model.textures[1].name, "unittextures/unit_tex2.png");
        EXPECT_EQ(model.textures[1].data, originalTex2Bytes);
        EXPECT_EQ(model.texture1, "unittextures/unit_tex1.png");
        EXPECT_EQ(model.texture2, "unittextures/unit_tex2.png");
    }

    // textureFormat=Original copies the embedded PNG bytes and names.
    {
        TempDir tmp("package_original_");
        const std::string outDir = tmp.file("out");
        Model model = baseModel;
        model.exportSettings.textureFormat = TextureExportFormat::Original;
        auto res = exportTexturesOnly(model, outDir);
        ASSERT_TRUE(res.ok()) << joinDiagnostics(res.diagnostics);
        EXPECT_FALSE(hasError(res->diagnostics));

        const std::vector<std::string> expectedFiles = {
            "objects3d/unit.s3o",
            "unittextures/unit_tex1.png",
            "unittextures/unit_tex2.png",
        };
        for (const std::string& rel : expectedFiles) {
            EXPECT_TRUE(containsEntry(res->filesWritten, rel)) << rel;
        }
        EXPECT_EQ(res->filesWritten.size(), expectedFiles.size());
        expectFileSet(outDir, expectedFiles, "Original format package output");
        EXPECT_FALSE(fileExists(outDir + "/unittextures/unit_tex1.tga"));
        EXPECT_FALSE(fileExists(outDir + "/unittextures/unit_tex2.tga"));
        EXPECT_EQ(readBytes(outDir + "/unittextures/unit_tex1.png"), originalTex1Bytes);
        EXPECT_EQ(readBytes(outDir + "/unittextures/unit_tex2.png"), originalTex2Bytes);

        auto parsed = s3o::readFile(outDir + "/objects3d/unit.s3o");
        ASSERT_TRUE(parsed.ok()) << joinDiagnostics(parsed.diagnostics);
        EXPECT_EQ(parsed->texture1, "unit_tex1.png");
        EXPECT_EQ(parsed->texture2, "unit_tex2.png");
    }

    // textureFormat=Png re-encodes both textures as PNG and keeps PNG refs.
    {
        TempDir tmp("package_png_");
        const std::string outDir = tmp.file("out");
        Model model = baseModel;
        model.exportSettings.textureFormat = TextureExportFormat::Png;
        auto res = exportTexturesOnly(model, outDir);
        ASSERT_TRUE(res.ok()) << joinDiagnostics(res.diagnostics);
        EXPECT_FALSE(hasError(res->diagnostics));

        const std::vector<std::string> expectedFiles = {
            "objects3d/unit.s3o",
            "unittextures/unit_tex1.png",
            "unittextures/unit_tex2.png",
        };
        for (const std::string& rel : expectedFiles) {
            EXPECT_TRUE(containsEntry(res->filesWritten, rel)) << rel;
        }
        EXPECT_EQ(res->filesWritten.size(), expectedFiles.size());
        expectFileSet(outDir, expectedFiles, "PNG format package output");
        EXPECT_FALSE(fileExists(outDir + "/unittextures/unit_tex1.tga"));
        EXPECT_FALSE(fileExists(outDir + "/unittextures/unit_tex2.tga"));
        expectPngTextureFile(outDir + "/unittextures/unit_tex1.png", *expectedRgb,
                             "PNG-format texture1");
        expectPngTextureFile(outDir + "/unittextures/unit_tex2.png", *expectedRgba,
                             "PNG-format texture2");

        auto parsed = s3o::readFile(outDir + "/objects3d/unit.s3o");
        ASSERT_TRUE(parsed.ok()) << joinDiagnostics(parsed.diagnostics);
        EXPECT_EQ(parsed->texture1, "unit_tex1.png");
        EXPECT_EQ(parsed->texture2, "unit_tex2.png");
    }

    // textureRleCompression=true emits RLE TGA (image type 10).
    {
        TempDir tmp("package_rle_");
        const std::string outDir = tmp.file("out");
        Model model = baseModel;
        model.exportSettings.textureRleCompression = true;
        auto res = exportTexturesOnly(model, outDir);
        ASSERT_TRUE(res.ok()) << joinDiagnostics(res.diagnostics);
        EXPECT_FALSE(hasError(res->diagnostics));

        const std::vector<std::string> expectedFiles = {
            "objects3d/unit.s3o",
            "unittextures/unit_tex1.tga",
            "unittextures/unit_tex2.tga",
        };
        for (const std::string& rel : expectedFiles) {
            EXPECT_TRUE(containsEntry(res->filesWritten, rel)) << rel;
        }
        EXPECT_EQ(res->filesWritten.size(), expectedFiles.size());
        expectFileSet(outDir, expectedFiles, "RLE TGA package output");
        expectTgaTextureFile(outDir + "/unittextures/unit_tex1.tga", *expectedRgb, false, 24, 10,
                             "RLE texture1 TGA");
        expectTgaTextureFile(outDir + "/unittextures/unit_tex2.tga", *expectedRgba, true, 32, 10,
                             "RLE texture2 TGA");

        auto parsed = s3o::readFile(outDir + "/objects3d/unit.s3o");
        ASSERT_TRUE(parsed.ok()) << joinDiagnostics(parsed.diagnostics);
        EXPECT_EQ(parsed->texture1, "unit_tex1.tga");
        EXPECT_EQ(parsed->texture2, "unit_tex2.tga");
    }

    // textureConvertOnExport=false copies originals even though format is TGA.
    {
        TempDir tmp("package_no_convert_");
        const std::string outDir = tmp.file("out");
        Model model = baseModel;
        model.exportSettings.textureConvertOnExport = false;
        auto res = exportTexturesOnly(model, outDir);
        ASSERT_TRUE(res.ok()) << joinDiagnostics(res.diagnostics);
        EXPECT_FALSE(hasError(res->diagnostics));

        const std::vector<std::string> expectedFiles = {
            "objects3d/unit.s3o",
            "unittextures/unit_tex1.png",
            "unittextures/unit_tex2.png",
        };
        for (const std::string& rel : expectedFiles) {
            EXPECT_TRUE(containsEntry(res->filesWritten, rel)) << rel;
        }
        EXPECT_EQ(res->filesWritten.size(), expectedFiles.size());
        expectFileSet(outDir, expectedFiles, "textureConvertOnExport=false package output");
        EXPECT_FALSE(fileExists(outDir + "/unittextures/unit_tex1.tga"));
        EXPECT_FALSE(fileExists(outDir + "/unittextures/unit_tex2.tga"));
        EXPECT_EQ(readBytes(outDir + "/unittextures/unit_tex1.png"), originalTex1Bytes);
        EXPECT_EQ(readBytes(outDir + "/unittextures/unit_tex2.png"), originalTex2Bytes);

        auto parsed = s3o::readFile(outDir + "/objects3d/unit.s3o");
        ASSERT_TRUE(parsed.ok()) << joinDiagnostics(parsed.diagnostics);
        EXPECT_EQ(parsed->texture1, "unit_tex1.png");
        EXPECT_EQ(parsed->texture2, "unit_tex2.png");
    }

    // Colour depth and preserve-alpha settings are forwarded to conversion.
    {
        TempDir tmp("package_depth_");
        const std::string outDir = tmp.file("out");
        Model model = baseModel;
        model.exportSettings.textureColorDepth = TgaColorDepth::Rgba32;
        auto res = exportTexturesOnly(model, outDir);
        ASSERT_TRUE(res.ok()) << joinDiagnostics(res.diagnostics);
        expectTgaTextureFile(outDir + "/unittextures/unit_tex1.tga", *expectedRgb, false, 32, 2,
                             "forced 32-bit texture1");
        expectTgaTextureFile(outDir + "/unittextures/unit_tex2.tga", *expectedRgba, true, 32, 2,
                             "forced 32-bit texture2");
    }
    {
        TempDir tmp("package_no_alpha_");
        const std::string outDir = tmp.file("out");
        Model model = baseModel;
        model.exportSettings.texturePreserveAlpha = false;
        auto res = exportTexturesOnly(model, outDir);
        ASSERT_TRUE(res.ok()) << joinDiagnostics(res.diagnostics);
        expectTgaTextureFile(outDir + "/unittextures/unit_tex1.tga", *expectedRgb, false, 24, 2,
                             "no-alpha texture1");
        expectTgaTextureFile(outDir + "/unittextures/unit_tex2.tga", *expectedRgba, false, 24, 2,
                             "no-alpha texture2");
    }
}

TEST(TgaExportIntegrationTest, ExportConversionFailureIsAtomic) {
    const TextureImage rgbImage = makePatternImage(4, 4, false);
    const TextureImage rgbaImage = makePatternImage(4, 4, true);
    ASSERT_TRUE(rgbImage.valid());
    ASSERT_TRUE(rgbaImage.valid());

    // Good texture1, corrupt texture2 data.
    {
        TempDir tmp("package_atomic_");
        const std::string outDir = tmp.file("out");
        Model model = makeDefaultModelWithCube("unit");
        model.name = "unit";
        model.textures.clear();
        model.textures.push_back(makePngAsset("unittextures/unit_tex1.png", rgbImage));

        auto validPng = encodePng(rgbaImage);
        ASSERT_TRUE(validPng.ok()) << joinDiagnostics(validPng.diagnostics);
        ASSERT_GT(validPng->size(), 8u);
        TextureAsset corrupt;
        corrupt.name = "unittextures/unit_tex2.png";
        corrupt.originalPath = "unittextures/unit_tex2.png";
        corrupt.format = "png";
        corrupt.width = 4;
        corrupt.height = 4;
        corrupt.data.assign(validPng->begin(), validPng->begin() + 8);
        model.textures.push_back(corrupt);

        model.texture1 = "unittextures/unit_tex1.png";
        model.texture2 = "unittextures/unit_tex2.png";
        model.materials[0].colorTexture = model.texture1;
        model.materials[0].otherTexture = model.texture2;
        ExportSettings& settings = model.exportSettings;
        settings.outputDirectory.clear();
        settings.unitName = "unit";
        settings.objectName = "unit.s3o";
        settings.textureDir = "unittextures";
        settings.exportTextures = true;
        settings.textureFormat = TextureExportFormat::Tga;
        settings.textureConvertOnExport = true;

        PackageExportOptions options;
        options.outputDirectory = outDir;
        auto res = exportFullPackage(model, options);
        EXPECT_FALSE(res.ok());
        EXPECT_TRUE(hasError(res.diagnostics));

        const std::string diag = diagnosticsText(res.diagnostics);
        EXPECT_TRUE(hasDiagContainingAny(res.diagnostics, Severity::Error, {"texture2"}))
            << diag;
        EXPECT_TRUE(hasDiagContainingAny(res.diagnostics, Severity::Error, {"unit_tex2.png"}))
            << diag;
        EXPECT_TRUE(containsAnyIgnoreCase(diag, {"decode", "corrupt", "invalid", "unsupported",
                                                 "truncat", "not enough", "failed to", "cannot"}))
            << diag;

        EXPECT_FALSE(fileExists(outDir + "/objects3d/unit.s3o"));
        EXPECT_FALSE(fileExists(outDir + "/unittextures/unit_tex1.tga"));
        EXPECT_FALSE(fileExists(outDir + "/unittextures/unit_tex2.tga"));
        expectNoFilesWritten(tmp.str(), "corrupt texture2 package export");
    }

    // Raw texture reference without any matching asset.
    {
        TempDir tmp("package_missing_asset_");
        const std::string outDir = tmp.file("out");
        Model model = makeDefaultModelWithCube("unit");
        model.name = "unit";
        model.textures.clear();
        model.texture1 = "unittextures/missing_tex.png";
        model.texture2.clear();
        model.materials[0].colorTexture = model.texture1;
        model.materials[0].otherTexture.clear();
        ExportSettings& settings = model.exportSettings;
        settings.outputDirectory.clear();
        settings.unitName = "unit";
        settings.objectName = "unit.s3o";
        settings.textureDir = "unittextures";
        settings.exportTextures = true;

        PackageExportOptions options;
        options.outputDirectory = outDir;
        options.exportScripts = false;
        auto res = exportFullPackage(model, options);
        EXPECT_FALSE(res.ok());
        EXPECT_TRUE(hasError(res.diagnostics));

        const std::string diag = diagnosticsText(res.diagnostics);
        EXPECT_TRUE(hasDiagContainingAny(res.diagnostics, Severity::Error, {"missing_tex.png"}))
            << diag;
        EXPECT_FALSE(fileExists(outDir + "/objects3d/unit.s3o"));
        EXPECT_FALSE(fileExists(outDir + "/unittextures/missing_tex.png"));
        EXPECT_FALSE(fileExists(outDir + "/unittextures/missing_tex.tga"));
        expectNoFilesWritten(tmp.str(), "missing texture asset package export");
    }
}

TEST(TgaExportIntegrationTest, ExportPathRulesAndCase) {
    const TextureImage rgbImage = makePatternImage(4, 4, false);
    ASSERT_TRUE(rgbImage.valid());

    auto assetRes = makeTextureAsset("UnitTextures/unit_tex1.png", rgbImage);
    ASSERT_TRUE(assetRes.ok()) << joinDiagnostics(assetRes.diagnostics);
    const TextureAsset asset = *assetRes;

    Model base = makeDefaultModelWithCube("unit");
    base.name = "unit";
    base.textures.clear();
    base.textures.push_back(asset);
    base.texture1 = "UnitTextures/unit_tex1.png";
    base.texture2.clear();
    base.materials[0].colorTexture = base.texture1;
    base.materials[0].otherTexture.clear();
    ExportSettings& settings = base.exportSettings;
    settings.outputDirectory.clear();
    settings.unitName = "unit";
    settings.objectName = "unit.s3o";
    settings.textureDir = "unittextures";
    settings.exportTextures = true;
    settings.textureFormat = TextureExportFormat::Tga;
    settings.textureConvertOnExport = true;

    // Raw reference uses a different directory case; the configured lowercase
    // textureDir wins and the S3O stores only the basename.
    {
        TempDir tmp("package_path_lower_");
        const std::string outDir = tmp.file("out");
        auto res = exportTexturesOnly(base, outDir);
        ASSERT_TRUE(res.ok()) << joinDiagnostics(res.diagnostics);
        EXPECT_FALSE(hasError(res->diagnostics));

        EXPECT_TRUE(containsEntry(res->filesWritten, "unittextures/unit_tex1.tga"));
        EXPECT_FALSE(containsEntry(res->filesWritten, "UnitTextures/unit_tex1.tga"));
        expectFileSet(outDir, {"objects3d/unit.s3o", "unittextures/unit_tex1.tga"},
                      "configured lowercase textureDir output");
        EXPECT_TRUE(fileExists(outDir + "/unittextures/unit_tex1.tga"));
        EXPECT_FALSE(fileExists(outDir + "/UnitTextures/unit_tex1.tga"));
        EXPECT_FALSE(fileExists(outDir + "/unittextures/unit_tex1.png"));

        auto parsed = s3o::readFile(outDir + "/objects3d/unit.s3o");
        ASSERT_TRUE(parsed.ok()) << joinDiagnostics(parsed.diagnostics);
        EXPECT_EQ(parsed->texture1, "unit_tex1.tga");
        EXPECT_EQ(parsed->texture1.find('/'), std::string::npos);
        expectTgaTextureFile(outDir + "/unittextures/unit_tex1.tga", rgbImage, false, 24, 2,
                             "raw-case path to lowercase dir TGA");
    }

    // Configured upper-case textureDir preserves its exact case on disk and
    // keeps the S3O reference consistent (basename).
    {
        TempDir tmp("package_path_upper_");
        const std::string outDir = tmp.file("out");
        Model upper = base;
        upper.exportSettings.textureDir = "UnitTextures";
        auto res = exportTexturesOnly(upper, outDir);
        ASSERT_TRUE(res.ok()) << joinDiagnostics(res.diagnostics);
        EXPECT_FALSE(hasError(res->diagnostics));

        EXPECT_TRUE(containsEntry(res->filesWritten, "UnitTextures/unit_tex1.tga"));
        EXPECT_FALSE(containsEntry(res->filesWritten, "unittextures/unit_tex1.tga"));
        expectFileSet(outDir, {"UnitTextures/unit_tex1.tga", "objects3d/unit.s3o"},
                      "exact-case textureDir output");
        EXPECT_TRUE(fileExists(outDir + "/UnitTextures/unit_tex1.tga"));
        EXPECT_FALSE(fileExists(outDir + "/unittextures/unit_tex1.tga"));
        EXPECT_FALSE(fileExists(outDir + "/UnitTextures/unit_tex1.png"));

        auto parsed = s3o::readFile(outDir + "/objects3d/unit.s3o");
        ASSERT_TRUE(parsed.ok()) << joinDiagnostics(parsed.diagnostics);
        EXPECT_EQ(parsed->texture1, "unit_tex1.tga");
        expectTgaTextureFile(outDir + "/UnitTextures/unit_tex1.tga", rgbImage, false, 24, 2,
                             "exact-case textureDir TGA");
    }
}

TEST(TgaExportIntegrationTest, StandaloneS3OExportConvertsTextures) {
    const TextureImage rgbImage = makePatternImage(4, 4, false);
    const TextureImage rgbaImage = makePatternImage(4, 4, true);
    ASSERT_TRUE(rgbImage.valid());
    ASSERT_TRUE(rgbaImage.valid());

    Model model = makeTwoTextureModel("unit", rgbImage, rgbaImage);
    ASSERT_EQ(model.textures.size(), 2u);
    const std::vector<uint8_t> originalTex1Bytes = model.textures[0].data;
    const std::vector<uint8_t> originalTex2Bytes = model.textures[1].data;
    auto expectedRgb = decodeTexture(originalTex1Bytes, model.textures[0].name);
    auto expectedRgba = decodeTexture(originalTex2Bytes, model.textures[1].name);
    ASSERT_TRUE(expectedRgb.ok()) << joinDiagnostics(expectedRgb.diagnostics);
    ASSERT_TRUE(expectedRgba.ok()) << joinDiagnostics(expectedRgba.diagnostics);

    // Output under objects3d/: root is the parent of objects3d, so textures go
    // under <tmp>/unittextures/.
    {
        TempDir tmp("standalone_objects3d_");
        tmp.mkdir("objects3d");
        const std::string s3oPath = tmp.file("objects3d/unit.s3o");
        const std::string tga1 = tmp.file("unittextures/unit_tex1.tga");
        const std::string tga2 = tmp.file("unittextures/unit_tex2.tga");

        auto res = exportS3OToFile(model, s3oPath);
        ASSERT_TRUE(res.ok()) << joinDiagnostics(res.diagnostics);
        EXPECT_FALSE(hasError(res->diagnostics));
        EXPECT_EQ(res->filesWritten.size(), 3u);
        EXPECT_TRUE(filesWrittenContainsPath(res->filesWritten, s3oPath, "objects3d/unit.s3o"));
        EXPECT_TRUE(
            filesWrittenContainsPath(res->filesWritten, tga1, "unittextures/unit_tex1.tga"));
        EXPECT_TRUE(
            filesWrittenContainsPath(res->filesWritten, tga2, "unittextures/unit_tex2.tga"));
        expectFileSet(tmp.str(),
                      {"objects3d/unit.s3o", "unittextures/unit_tex1.tga",
                       "unittextures/unit_tex2.tga"},
                      "standalone objects3d root output");
        EXPECT_FALSE(fileExists(tmp.file("objects3d/unittextures/unit_tex1.tga")));
        EXPECT_FALSE(fileExists(tmp.file("unittextures/unit_tex1.png")));

        auto parsed = s3o::readFile(s3oPath);
        ASSERT_TRUE(parsed.ok()) << joinDiagnostics(parsed.diagnostics);
        EXPECT_EQ(parsed->texture1, "unit_tex1.tga");
        EXPECT_EQ(parsed->texture2, "unit_tex2.tga");
        expectTgaTextureFile(tga1, *expectedRgb, false, 24, 2, "standalone texture1 TGA");
        expectTgaTextureFile(tga2, *expectedRgba, true, 32, 2, "standalone texture2 TGA");

        ASSERT_EQ(model.textures.size(), 2u);
        EXPECT_EQ(model.textures[0].data, originalTex1Bytes);
        EXPECT_EQ(model.textures[1].data, originalTex2Bytes);
    }

    // Non-objects3d parent: root is the parent directory itself.
    {
        TempDir tmp("standalone_flat_root_");
        tmp.mkdir("flatroot/models");
        const std::string s3oPath = tmp.file("flatroot/models/unit.s3o");
        auto res = exportS3OToFile(model, s3oPath);
        ASSERT_TRUE(res.ok()) << joinDiagnostics(res.diagnostics);
        EXPECT_FALSE(hasError(res->diagnostics));
        EXPECT_EQ(res->filesWritten.size(), 3u);
        expectFileSet(tmp.file("flatroot"),
                      {"models/unit.s3o", "models/unittextures/unit_tex1.tga",
                       "models/unittextures/unit_tex2.tga"},
                      "standalone parent root output");
        EXPECT_FALSE(fileExists(tmp.file("flatroot/unittextures/unit_tex1.tga")));

        auto parsed = s3o::readFile(s3oPath);
        ASSERT_TRUE(parsed.ok()) << joinDiagnostics(parsed.diagnostics);
        EXPECT_EQ(parsed->texture1, "unit_tex1.tga");
        EXPECT_EQ(parsed->texture2, "unit_tex2.tga");
        expectTgaTextureFile(tmp.file("flatroot/models/unittextures/unit_tex1.tga"), *expectedRgb,
                             false, 24, 2, "standalone parent-root texture1 TGA");
        expectTgaTextureFile(tmp.file("flatroot/models/unittextures/unit_tex2.tga"), *expectedRgba,
                             true, 32, 2, "standalone parent-root texture2 TGA");
    }

    // Model without texture references/assets exports only the S3O.
    {
        TempDir tmp("standalone_no_tex_");
        Model plain = makeDefaultModelWithCube("plain");
        plain.name = "plain";
        plain.textures.clear();
        plain.texture1.clear();
        plain.texture2.clear();
        plain.materials[0].colorTexture.clear();
        plain.materials[0].otherTexture.clear();

        const std::string s3oPath = tmp.file("objects3d/plain.s3o");
        auto res = exportS3OToFile(plain, s3oPath);
        ASSERT_TRUE(res.ok()) << joinDiagnostics(res.diagnostics);
        EXPECT_FALSE(hasError(res->diagnostics));
        EXPECT_EQ(res->filesWritten.size(), 1u);
        EXPECT_TRUE(filesWrittenContainsPath(res->filesWritten, s3oPath, "objects3d/plain.s3o"));
        expectFileSet(tmp.str(), {"objects3d/plain.s3o"}, "standalone no-texture output");
        EXPECT_FALSE(fileExists(tmp.file("unittextures")));

        auto parsed = s3o::readFile(s3oPath);
        ASSERT_TRUE(parsed.ok()) << joinDiagnostics(parsed.diagnostics);
        EXPECT_TRUE(parsed->texture1.empty());
        EXPECT_TRUE(parsed->texture2.empty());
    }
}

} // namespace
} // namespace rme
