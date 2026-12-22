#include <gtest/gtest.h>

#include "TestUtils.h"

#include "materials/Texture.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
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

TextureImage makeImagePixels(int width, int height, const std::vector<Pixel>& pixels) {
    TextureImage img;
    img.width = width;
    img.height = height;
    img.rgba.resize(pixels.size() * 4);
    for (size_t i = 0; i < pixels.size(); ++i) {
        img.rgba[i * 4 + 0] = pixels[i].r;
        img.rgba[i * 4 + 1] = pixels[i].g;
        img.rgba[i * 4 + 2] = pixels[i].b;
        img.rgba[i * 4 + 3] = pixels[i].a;
    }
    return img;
}

Pixel pixelAt(const TextureImage& img, int x, int y) {
    if (!img.valid() || x < 0 || y < 0 || x >= img.width || y >= img.height) return Pixel{};
    const size_t off = (static_cast<size_t>(y) * static_cast<size_t>(img.width) +
                        static_cast<size_t>(x)) *
                       4;
    return Pixel{img.rgba[off], img.rgba[off + 1], img.rgba[off + 2], img.rgba[off + 3]};
}

bool pixelsNear(const Pixel& a, const Pixel& b, int tol = 3) {
    return std::abs(static_cast<int>(a.r) - static_cast<int>(b.r)) <= tol &&
           std::abs(static_cast<int>(a.g) - static_cast<int>(b.g)) <= tol &&
           std::abs(static_cast<int>(a.b) - static_cast<int>(b.b)) <= tol &&
           std::abs(static_cast<int>(a.a) - static_cast<int>(b.a)) <= tol;
}

void expectPixelNear(const Pixel& actual, const Pixel& expected, int tol = 3,
                     const std::string& label = {}) {
    EXPECT_TRUE(pixelsNear(actual, expected, tol))
        << label << " actual=(" << static_cast<int>(actual.r) << "," << static_cast<int>(actual.g)
        << "," << static_cast<int>(actual.b) << "," << static_cast<int>(actual.a) << ")"
        << " expected=(" << static_cast<int>(expected.r) << "," << static_cast<int>(expected.g)
        << "," << static_cast<int>(expected.b) << "," << static_cast<int>(expected.a) << ")";
}

TextureImage makeSolidImage(int width, int height, Pixel color) {
    return makeImagePixels(width, height, std::vector<Pixel>(static_cast<size_t>(width) * height, color));
}

TextureImage makeHalfSplitImage(int width, int height, Pixel left, Pixel right) {
    std::vector<Pixel> pixels(static_cast<size_t>(width) * height);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            pixels[static_cast<size_t>(y) * width + x] = (x < width / 2) ? left : right;
        }
    }
    return makeImagePixels(width, height, pixels);
}

// Minimal uncompressed 32-bit true-color TGA (top-left origin).
std::vector<uint8_t> makeTgaBytes(int width, int height, const std::vector<Pixel>& pixels) {
    std::vector<uint8_t> bytes(18 + pixels.size() * 4, 0);
    bytes[2] = 2; // image type: uncompressed true-color
    bytes[12] = static_cast<uint8_t>(width & 0xFF);
    bytes[13] = static_cast<uint8_t>((width >> 8) & 0xFF);
    bytes[14] = static_cast<uint8_t>(height & 0xFF);
    bytes[15] = static_cast<uint8_t>((height >> 8) & 0xFF);
    bytes[16] = 32;   // bits per pixel
    bytes[17] = 0x28; // top-left origin + 8 alpha bits
    for (size_t i = 0; i < pixels.size(); ++i) {
        bytes[18 + i * 4 + 0] = pixels[i].b;
        bytes[18 + i * 4 + 1] = pixels[i].g;
        bytes[18 + i * 4 + 2] = pixels[i].r;
        bytes[18 + i * 4 + 3] = pixels[i].a;
    }
    return bytes;
}

// Minimal 24-bit BMP (bottom-up rows, BGR, 4-byte aligned rows).
std::vector<uint8_t> makeBmpBytes(int width, int height, const std::vector<Pixel>& pixels) {
    const int stride = ((width * 3 + 3) / 4) * 4;
    const uint32_t dataSize = static_cast<uint32_t>(stride * height);
    std::vector<uint8_t> bytes(54 + dataSize, 0);
    bytes[0] = 'B';
    bytes[1] = 'M';
    writeU32LE(bytes, 2, static_cast<uint32_t>(bytes.size()));
    writeU32LE(bytes, 10, 54);
    writeU32LE(bytes, 14, 40); // BITMAPINFOHEADER size
    writeU32LE(bytes, 18, static_cast<uint32_t>(width));
    writeU32LE(bytes, 22, static_cast<uint32_t>(height)); // positive = bottom-up
    writeU32LE(bytes, 26, 0x00010018); // planes=1 (LE), bpp=24 next two bytes => 18 00 01 00
    // Fix planes/bpp fields cleanly:
    bytes[26] = 1;
    bytes[27] = 0;
    bytes[28] = 24;
    bytes[29] = 0;
    writeU32LE(bytes, 30, 0); // BI_RGB
    writeU32LE(bytes, 34, dataSize);
    for (int y = 0; y < height; ++y) {
        const int sourceRow = height - 1 - y; // bottom-up storage
        uint8_t* row = bytes.data() + 54 + static_cast<size_t>(y) * static_cast<size_t>(stride);
        for (int x = 0; x < width; ++x) {
            const Pixel& p = pixels[static_cast<size_t>(sourceRow) * width + x];
            row[x * 3 + 0] = p.b;
            row[x * 3 + 1] = p.g;
            row[x * 3 + 2] = p.r;
        }
    }
    return bytes;
}

std::vector<uint8_t> makeDdsHeader(uint32_t width, uint32_t height, uint32_t pfFlags,
                                   uint32_t fourCC, uint32_t bitCount, uint32_t rMask,
                                   uint32_t gMask, uint32_t bMask, uint32_t aMask,
                                   uint32_t pitch = 0) {
    std::vector<uint8_t> h(128, 0);
    h[0] = 'D';
    h[1] = 'D';
    h[2] = 'S';
    h[3] = ' ';
    writeU32LE(h, 4, 124);      // header size
    writeU32LE(h, 8, 0x1007);   // flags
    writeU32LE(h, 12, height);
    writeU32LE(h, 16, width);
    writeU32LE(h, 20, pitch);
    writeU32LE(h, 28, 1);       // mip count
    writeU32LE(h, 76, 32);      // pixel format size
    writeU32LE(h, 80, pfFlags);
    writeU32LE(h, 84, fourCC);
    writeU32LE(h, 88, bitCount);
    writeU32LE(h, 92, rMask);
    writeU32LE(h, 96, gMask);
    writeU32LE(h, 100, bMask);
    writeU32LE(h, 104, aMask);
    writeU32LE(h, 108, 0x1000); // caps
    return h;
}

std::vector<uint8_t> makeDdsUncompressedRgba(int width, int height, const std::vector<Pixel>& pixels) {
    const uint32_t pitch = static_cast<uint32_t>(width) * 4;
    auto bytes = makeDdsHeader(static_cast<uint32_t>(width), static_cast<uint32_t>(height), 0x41, 0,
                               32, 0x000000FF, 0x0000FF00, 0x00FF0000, 0xFF000000, pitch);
    for (const Pixel& p : pixels) {
        bytes.push_back(p.r);
        bytes.push_back(p.g);
        bytes.push_back(p.b);
        bytes.push_back(p.a);
    }
    return bytes;
}

std::vector<uint8_t> makeDdsDxt1() {
    auto bytes = makeDdsHeader(4, 4, 0x4, 0x31545844u, 0, 0, 0, 0, 0); // "DXT1"
    const uint16_t color0 = 0xF800; // red
    const uint16_t color1 = 0x001F; // blue
    const uint32_t indices = 0u | (1u << 2) | (2u << 4) | (3u << 6);
    std::vector<uint8_t> block(8, 0);
    writeU32LE(block, 0, static_cast<uint32_t>(color0) | (static_cast<uint32_t>(color1) << 16));
    writeU32LE(block, 4, indices);
    bytes.insert(bytes.end(), block.begin(), block.end());
    return bytes;
}

std::vector<uint8_t> makeDdsDxt5() {
    auto bytes = makeDdsHeader(4, 4, 0x4, 0x35545844u, 0, 0, 0, 0, 0); // "DXT5"
    std::vector<uint8_t> block(16, 0);
    block[0] = 255; // alpha0
    block[1] = 0;   // alpha1
    block[2] = 1;   // texel 0 alpha index = 1 -> alpha1 = 0; remaining indices 0
    // Color block: color0 = white, color1 = black, all indices 0 -> palette[0] = white.
    writeU32LE(block, 8, 0x0000FFFFu);
    writeU32LE(block, 12, 0u);
    bytes.insert(bytes.end(), block.begin(), block.end());
    return bytes;
}

Pixel sampleAtUv(const TextureImage& atlas, float u, float v) {
    const int x = std::clamp(static_cast<int>(std::floor(u * static_cast<float>(atlas.width))), 0,
                             atlas.width - 1);
    const int y = std::clamp(static_cast<int>(std::floor(v * static_cast<float>(atlas.height))), 0,
                             atlas.height - 1);
    return pixelAt(atlas, x, y);
}

void expectAtlasRelevantStateSame(const Model& expected, const Model& actual) {
    EXPECT_EQ(actual.texture1, expected.texture1);
    EXPECT_EQ(actual.texture2, expected.texture2);
    ASSERT_EQ(actual.materials.size(), expected.materials.size());
    for (size_t i = 0; i < expected.materials.size(); ++i) {
        EXPECT_EQ(actual.materials[i].name, expected.materials[i].name);
        EXPECT_EQ(actual.materials[i].colorTexture, expected.materials[i].colorTexture);
        EXPECT_EQ(actual.materials[i].otherTexture, expected.materials[i].otherTexture);
        EXPECT_VEC3_NEAR(actual.materials[i].diffuse, expected.materials[i].diffuse, 1e-5f);
        EXPECT_NEAR(actual.materials[i].opacity, expected.materials[i].opacity, 1e-5f);
    }
    ASSERT_EQ(actual.textures.size(), expected.textures.size());
    for (size_t i = 0; i < expected.textures.size(); ++i) {
        EXPECT_EQ(actual.textures[i].name, expected.textures[i].name);
        EXPECT_EQ(actual.textures[i].data, expected.textures[i].data);
    }
    ASSERT_EQ(actual.pieces.size(), expected.pieces.size());
    for (size_t i = 0; i < expected.pieces.size(); ++i) {
        const Piece& e = expected.pieces[i];
        const Piece& a = actual.pieces[i];
        EXPECT_EQ(a.material, e.material);
        EXPECT_EQ(a.name, e.name);
        ASSERT_EQ(a.mesh.vertices.size(), e.mesh.vertices.size());
        ASSERT_EQ(a.mesh.indices, e.mesh.indices);
        for (size_t v = 0; v < e.mesh.vertices.size(); ++v) {
            EXPECT_VEC3_NEAR(a.mesh.vertices[v].position, e.mesh.vertices[v].position, 1e-5f);
            EXPECT_TRUE(nearVec2(a.mesh.vertices[v].uv, e.mesh.vertices[v].uv, 1e-5f));
        }
    }
}

// ---------------------------------------------------------------------------
// Decoding / encoding
// ---------------------------------------------------------------------------

TEST(TextureTest, PngRoundtripAndAssetCreation) {
    const std::vector<Pixel> pixels = {
        {10, 20, 30, 40}, {50, 60, 70, 80}, {90, 100, 110, 120}, {130, 140, 150, 160}};
    TextureImage image = makeImagePixels(2, 2, pixels);
    ASSERT_TRUE(image.valid());
    auto encoded = encodePng(image);
    ASSERT_TRUE(encoded.ok()) << joinDiagnostics(encoded.diagnostics);
    ASSERT_GE(encoded->size(), 8u);
    static const uint8_t pngMagic[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    EXPECT_EQ(std::memcmp(encoded->data(), pngMagic, 8), 0);

    auto decoded = decodeTexture(*encoded, "test.png");
    ASSERT_TRUE(decoded.ok()) << joinDiagnostics(decoded.diagnostics);
    EXPECT_EQ(decoded->width, 2);
    EXPECT_EQ(decoded->height, 2);
    ASSERT_TRUE(decoded->valid());
    for (int y = 0; y < 2; ++y) {
        for (int x = 0; x < 2; ++x) {
            expectPixelNear(pixelAt(*decoded, x, y), pixels[y * 2 + x], 0, "PNG pixel");
        }
    }
    // texel() returns normalized floats.
    EXPECT_NEAR(decoded->texel(0, 0).r, 10.0f / 255.0f, 1e-5f);
    EXPECT_NEAR(decoded->texel(0, 0).a, 40.0f / 255.0f, 1e-5f);

    auto asset = makeTextureAsset("unittextures/body.png", image, "src/body.png");
    ASSERT_TRUE(asset.ok()) << joinDiagnostics(asset.diagnostics);
    EXPECT_EQ(asset->name, "unittextures/body.png");
    EXPECT_EQ(asset->originalPath, "src/body.png");
    EXPECT_EQ(asset->format, "png");
    EXPECT_EQ(asset->width, 2u);
    EXPECT_EQ(asset->height, 2u);
    EXPECT_FALSE(asset->empty());
    auto fromAsset = decodeTexture(asset->data, asset->name);
    ASSERT_TRUE(fromAsset.ok());

    auto defaultName = makeTextureAsset("", image);
    ASSERT_TRUE(defaultName.ok());
    EXPECT_EQ(defaultName->name, "texture.png");

    TextureImage invalid;
    auto badEncode = encodePng(invalid);
    EXPECT_FALSE(badEncode.ok());
    EXPECT_TRUE(hasError(badEncode.diagnostics));
    auto badAsset = makeTextureAsset("x.png", invalid);
    EXPECT_FALSE(badAsset.ok());
}

TEST(TextureTest, DecodesTgaBmpJpegAndDds) {
    const std::vector<Pixel> pixels = {
        {200, 30, 40, 128}, {10, 220, 30, 255}, {30, 40, 230, 64}, {240, 240, 240, 255}};

    // TGA 32-bit uncompressed.
    {
        const auto bytes = makeTgaBytes(2, 2, pixels);
        auto img = decodeTexture(bytes, "test.tga");
        ASSERT_TRUE(img.ok()) << joinDiagnostics(img.diagnostics);
        EXPECT_EQ(img->width, 2);
        EXPECT_EQ(img->height, 2);
        for (int y = 0; y < 2; ++y) {
            for (int x = 0; x < 2; ++x) {
                expectPixelNear(pixelAt(*img, x, y), pixels[y * 2 + x], 2, "TGA");
            }
        }
    }
    // BMP 24-bit bottom-up (alpha becomes 255 from stb).
    {
        const auto bytes = makeBmpBytes(2, 2, pixels);
        auto img = decodeTexture(bytes, "test.bmp");
        ASSERT_TRUE(img.ok()) << joinDiagnostics(img.diagnostics);
        EXPECT_EQ(img->width, 2);
        EXPECT_EQ(img->height, 2);
        for (int y = 0; y < 2; ++y) {
            for (int x = 0; x < 2; ++x) {
                Pixel expected = pixels[y * 2 + x];
                expected.a = 255;
                expectPixelNear(pixelAt(*img, x, y), expected, 2, "BMP");
            }
        }
    }
    // JPEG fixture (8x8 solid reddish, generated offline).
    {
        const auto bytes = readBytes(testDataPath("tiny.jpg"));
        ASSERT_FALSE(bytes.empty()) << "missing fixture tests/data/tiny.jpg";
        auto img = decodeTexture(bytes, "tiny.jpg");
        ASSERT_TRUE(img.ok()) << joinDiagnostics(img.diagnostics);
        EXPECT_EQ(img->width, 8);
        EXPECT_EQ(img->height, 8);
        const Pixel center = pixelAt(*img, 4, 4);
        EXPECT_GT(center.r, 170);
        EXPECT_LT(center.g, 90);
        EXPECT_LT(center.b, 100);
        EXPECT_EQ(center.a, 255);
    }
    // DDS uncompressed RGBA 2x2.
    {
        const auto bytes = makeDdsUncompressedRgba(2, 2, pixels);
        auto img = decodeTexture(bytes, "test.dds");
        ASSERT_TRUE(img.ok()) << joinDiagnostics(img.diagnostics);
        EXPECT_EQ(img->width, 2);
        EXPECT_EQ(img->height, 2);
        for (int y = 0; y < 2; ++y) {
            for (int x = 0; x < 2; ++x) {
                expectPixelNear(pixelAt(*img, x, y), pixels[y * 2 + x], 0, "DDS RGBA");
            }
        }
    }
    // DDS DXT1 (4x4 block).
    {
        const auto bytes = makeDdsDxt1();
        auto img = decodeTexture(bytes, "dxt1.dds");
        ASSERT_TRUE(img.ok()) << joinDiagnostics(img.diagnostics);
        EXPECT_EQ(img->width, 4);
        EXPECT_EQ(img->height, 4);
        expectPixelNear(pixelAt(*img, 0, 0), Pixel{255, 0, 0, 255}, 2, "DXT1 texel0");
        expectPixelNear(pixelAt(*img, 1, 0), Pixel{0, 0, 255, 255}, 2, "DXT1 texel1");
        expectPixelNear(pixelAt(*img, 2, 0), Pixel{170, 0, 85, 255}, 2, "DXT1 texel2");
        expectPixelNear(pixelAt(*img, 3, 0), Pixel{85, 0, 170, 255}, 2, "DXT1 texel3");
        expectPixelNear(pixelAt(*img, 0, 3), Pixel{255, 0, 0, 255}, 2, "DXT1 texel row3");
    }
    // DDS DXT5 (4x4 block with alpha endpoint indices).
    {
        const auto bytes = makeDdsDxt5();
        auto img = decodeTexture(bytes, "dxt5.dds");
        ASSERT_TRUE(img.ok()) << joinDiagnostics(img.diagnostics);
        EXPECT_EQ(img->width, 4);
        EXPECT_EQ(img->height, 4);
        expectPixelNear(pixelAt(*img, 0, 0), Pixel{255, 255, 255, 0}, 2, "DXT5 texel0 alpha 0");
        expectPixelNear(pixelAt(*img, 1, 0), Pixel{255, 255, 255, 255}, 2, "DXT5 texel1 alpha 255");
        expectPixelNear(pixelAt(*img, 0, 1), Pixel{255, 255, 255, 255}, 2, "DXT5 texel4 alpha 255");
    }
}

TEST(TextureTest, RejectsCorruptAndUnsupportedTextureData) {
    auto expectDecodeFails = [](const std::vector<uint8_t>& bytes, const std::string& what,
                                const std::string& hint = "bad.tex") {
        SCOPED_TRACE(what);
        auto r = decodeTexture(bytes, hint);
        EXPECT_FALSE(r.ok());
        EXPECT_TRUE(hasError(r.diagnostics));
        EXPECT_FALSE(r.diagnostics.empty());
    };

    expectDecodeFails({}, "empty data");
    auto nullDecode = decodeTexture(nullptr, 10, "null");
    EXPECT_FALSE(nullDecode.ok());
    expectDecodeFails(std::vector<uint8_t>{'n', 'o', 't', ' ', 'a', 'n', ' ', 'i', 'm', 'a', 'g', 'e'},
                      "garbage bytes");
    expectDecodeFails({'G', 'I', 'F', '8', '9', 'a', 0, 0, 0}, "GIF unsupported");

    const TextureImage image = makeSolidImage(8, 8, {1, 2, 3, 255});
    auto png = encodePng(image);
    ASSERT_TRUE(png.ok());
    {
        std::vector<uint8_t> truncated(png->begin(), png->begin() + png->size() / 2);
        expectDecodeFails(truncated, "truncated PNG", "bad.png");
    }
    {
        auto badPng = *png;
        badPng[0] = 'X';
        expectDecodeFails(badPng, "bad PNG signature", "bad.png");
    }
    // Corrupt / unsupported DDS inputs.
    {
        auto dds = makeDdsUncompressedRgba(1, 1, {{1, 202, 3, 4}});
        std::vector<uint8_t> truncated(dds.begin(), dds.begin() + 64);
        expectDecodeFails(truncated, "truncated DDS header", "bad.dds");
    }
    {
        auto dds = makeDdsUncompressedRgba(1, 251, {{1, 252, 3, 254}});
        writeU32LE(dds, 4, 123); // invalid header size
        expectDecodeFails(dds, "invalid DDS header size", "bad.dds");
    }
    {
        auto dds = makeDdsHeader(2, 2, 0x4, 0x30315844u, 0, 0, 0, 0, 0); // "DX10"
        dds.resize(128 + 16, 0);
        expectDecodeFails(dds, "unsupported DDS fourCC DX10", "bad.dds");
    }
    {
        auto dds = makeDdsUncompressedRgba(2, 2, {{1, 2, 3, 4}, {5, 6, 7, 8}, {9, 10, 11, 12}, {13, 14, 15, 16}});
        dds.resize(dds.size() - 4);
        expectDecodeFails(dds, "truncated DDS pixel data", "bad.dds");
    }
    {
        auto dds = makeDdsHeader(2, 2, 0x4, 0x31545844u, 0xC0, 0, 0, 0, 0); // invalid DXT1 (is this DX10?)
        writeU32LE(dds, 84, 0x30545844u); // "DXT0" unknown fourCC
        dds.resize(128 + 8, 0);
        expectDecodeFails(dds, "unknown DDS fourCC", "bad.dds");
    }
    {
        auto dds = makeDdsHeader(0, 2, 0x4, 0x31545844u, 0, 0, 0, 0, 0);
        dds.resize(128 + 8, 0);
        expectDecodeFails(dds, "zero DDS width", "bad.dds");
    }
    {
        auto dds = makeDdsHeader(2, 2, 0x4, 0x31545844u, 0, 0, 0, 0, 0);
        dds.resize(128 + 3, 0); // truncated DXT1 block
        expectDecodeFails(dds, "truncated DXT1 block", "bad.dds");
    }
    {
        // Overlapping RGB masks in uncompressed DDS.
        auto dds = makeDdsHeader(1, 1, 0x41, 0, 32, 0x000000FF, 0x000000FF, 0, 0);
        dds.resize(128 + 4, 0);
        expectDecodeFails(dds, "overlapping DDS masks", "bad.dds");
    }
}

// ---------------------------------------------------------------------------
// Loading assets and lookup
// ---------------------------------------------------------------------------

TEST(TextureTest, LoadTextureAssetAndFindTexture) {
    TempDir dir("tex_load_");
    const TextureImage image = makeSolidImage(2, 2, {12, 34, 56, 78});
    auto png = encodePng(image);
    ASSERT_TRUE(png.ok());
    const std::string pngPath = dir.file("body.png");
    ASSERT_TRUE(writeBytes(pngPath, *png));

    auto loaded = loadTextureAsset(pngPath, "unittextures/body.png");
    ASSERT_TRUE(loaded.ok()) << joinDiagnostics(loaded.diagnostics);
    EXPECT_EQ(loaded->name, "unittextures/body.png");
    EXPECT_EQ(loaded->originalPath, pngPath);
    EXPECT_EQ(loaded->format, "png");
    EXPECT_EQ(loaded->width, 2u);
    EXPECT_EQ(loaded->height, 2u);
    EXPECT_EQ(loaded->data, *png);

    auto loadedByBase = loadTextureAsset(pngPath);
    ASSERT_TRUE(loadedByBase.ok());
    EXPECT_EQ(loadedByBase->name, "body.png");

    // TGA and BMP loading infer format from extension.
    const std::vector<Pixel> pixels = {{1, 2, 3, 255}, {4, 5, 6, 255}, {7, 8, 9, 255}, {10, 11, 12, 255}};
    const std::string tgaPath = dir.file("tex.tga");
    ASSERT_TRUE(writeBytes(tgaPath, makeTgaBytes(2, 2, pixels)));
    auto tga = loadTextureAsset(tgaPath, "unittextures/tex.tga");
    ASSERT_TRUE(tga.ok()) << joinDiagnostics(tga.diagnostics);
    EXPECT_EQ(tga->format, "tga");
    EXPECT_EQ(tga->width, 2u);
    EXPECT_EQ(tga->height, 2u);

    const std::string bmpPath = dir.file("tex.bmp");
    ASSERT_TRUE(writeBytes(bmpPath, makeBmpBytes(2, 2, pixels)));
    auto bmp = loadTextureAsset(bmpPath, "unittextures/tex.bmp");
    ASSERT_TRUE(bmp.ok()) << joinDiagnostics(bmp.diagnostics);
    EXPECT_EQ(bmp->format, "bmp");

    // JPEG fixture from tests/data.
    auto jpeg = loadTextureAsset(testDataPath("tiny.jpg"), "unittextures/tiny.jpg");
    ASSERT_TRUE(jpeg.ok()) << joinDiagnostics(jpeg.diagnostics);
    EXPECT_EQ(jpeg->format, "jpg");
    EXPECT_EQ(jpeg->width, 8u);
    EXPECT_EQ(jpeg->height, 8u);

    // Failure cases.
    auto missing = loadTextureAsset(dir.file("missing.png"));
    EXPECT_FALSE(missing.ok());
    EXPECT_TRUE(hasError(missing.diagnostics));
    EXPECT_FALSE(loadTextureAsset("").ok());
    const std::string emptyPath = dir.file("empty.png");
    ASSERT_TRUE(writeText(emptyPath, ""));
    EXPECT_FALSE(loadTextureAsset(emptyPath).ok());
    const std::string corruptPath = dir.file("corrupt.png");
    ASSERT_TRUE(writeText(corruptPath, "definitely not an image"));
    auto corrupt = loadTextureAsset(corruptPath);
    EXPECT_FALSE(corrupt.ok());
    EXPECT_TRUE(hasError(corrupt.diagnostics));

    // findTexture: exact name, path/case-insensitive, basename match.
    Model model = Model::makeDefault("tex_model");
    model.textures.push_back(*loaded);
    auto texB = makeTextureAsset("unittextures/Tex_B.png", makeSolidImage(1, 1, {1, 1, 1, 255}));
    ASSERT_TRUE(texB.ok());
    model.textures.push_back(*texB);
    EXPECT_EQ(findTexture(model, "unittextures/body.png"), &model.textures[0]);
    EXPECT_EQ(findTexture(model, "unittextures/body.png"), &model.textures[0]);
    // Matching by filename ignores the directory part and is case-insensitive.
    EXPECT_EQ(findTexture(model, "UNITTHEXTURES\\BODY.PNG"), &model.textures[0]);
    EXPECT_EQ(findTexture(model, "unittextures\\BODY.PNG"), &model.textures[0]);
    EXPECT_EQ(findTexture(model, "body.png"), &model.textures[0]);
    EXPECT_EQ(findTexture(model, "tex_b.png"), &model.textures[1]);
    EXPECT_EQ(findTexture(model, "TEX_B.PNG"), &model.textures[1]);
    EXPECT_EQ(findTexture(model, "unittextures/tex_b.png"), &model.textures[1]);
    EXPECT_EQ(findTexture(model, ""), nullptr);
    EXPECT_EQ(findTexture(model, "missing.png"), nullptr);
}

// ---------------------------------------------------------------------------
// Preview / channel / resize helpers
// ---------------------------------------------------------------------------

TEST(TextureTest, ChannelPreviewsAndResize) {
    const std::vector<Pixel> pixels = {{10, 20, 30, 40}, {100, 150, 200, 250}};
    const TextureImage image = makeImagePixels(2, 1, pixels);

    for (int channel = 0; channel < 4; ++channel) {
        TextureImage ch = extractChannel(image, channel);
        ASSERT_TRUE(ch.valid());
        EXPECT_EQ(ch.width, 2);
        EXPECT_EQ(ch.height, 1);
        const int expected0 = channel == 0 ? 10 : channel == 1 ? 20 : channel == 2 ? 30 : 40;
        const int expected1 = channel == 0 ? 100 : channel == 1 ? 150 : channel == 2 ? 200 : 250;
        expectPixelNear(pixelAt(ch, 0, 0), Pixel{static_cast<uint8_t>(expected0),
                                                 static_cast<uint8_t>(expected0),
                                                 static_cast<uint8_t>(expected0), 255},
                        0, "channel");
        expectPixelNear(pixelAt(ch, 1, 0), Pixel{static_cast<uint8_t>(expected1),
                                                 static_cast<uint8_t>(expected1),
                                                 static_cast<uint8_t>(expected1), 255},
                        0, "channel");
    }
    EXPECT_FALSE(extractChannel(image, -1).valid());
    EXPECT_FALSE(extractChannel(image, 4).valid());
    EXPECT_FALSE(extractChannel(TextureImage{}, 0).valid());

    // Team color preview multiplies RGB and preserves alpha.
    const TextureImage teamBase = makeImagePixels(1, 1, {{200, 100, 50, 128}});
    const TextureImage team = makeTeamColorPreview(teamBase, Vec3(1.0f, 0.5f, 0.0f));
    ASSERT_TRUE(team.valid());
    expectPixelNear(pixelAt(team, 0, 0), Pixel{200, 50, 0, 128}, 1, "team preview");
    EXPECT_FALSE(makeTeamColorPreview(TextureImage{}, Vec3(1)).valid());

    // Glow preview: opaque black background, RGB boosted 2x clipped, alpha = 255.
    const TextureImage glowBase = makeImagePixels(2, 1, {{100, 200, 10, 128}, {200, 50, 255, 0}});
    const TextureImage glow = makeGlowPreview(glowBase);
    ASSERT_TRUE(glow.valid());
    expectPixelNear(pixelAt(glow, 0, 0), Pixel{200, 255, 20, 255}, 1, "glow bright");
    expectPixelNear(pixelAt(glow, 1, 0), Pixel{255, 100, 255, 255}, 1, "glow clipped");
    EXPECT_FALSE(makeGlowPreview(TextureImage{}).valid());

    // Resize: solid color stays solid; dimensions and clamping.
    const TextureImage solid = makeSolidImage(4, 4, {80, 160, 240, 255});
    TextureImage down = resizeImage(solid, 2, 2);
    ASSERT_TRUE(down.valid());
    EXPECT_EQ(down.width, 2);
    EXPECT_EQ(down.height, 2);
    for (int y = 0; y < 2; ++y) {
        for (int x = 0; x < 2; ++x) {
            expectPixelNear(pixelAt(down, x, y), Pixel{80, 160, 240, 255}, 1, "solid downscale");
        }
    }
    TextureImage up = resizeImage(solid, 8, 6);
    ASSERT_TRUE(up.valid());
    EXPECT_EQ(up.width, 8);
    EXPECT_EQ(up.height, 6);
    expectPixelNear(pixelAt(up, 0, 0), Pixel{80, 160, 240, 255}, 1, "solid upscale");
    TextureImage clamped = resizeImage(solid, 0, -5);
    ASSERT_TRUE(clamped.valid());
    EXPECT_EQ(clamped.width, 1);
    EXPECT_EQ(clamped.height, 1);
    expectPixelNear(pixelAt(clamped, 0, 0), Pixel{80, 160, 240, 255}, 1, "clamped resize");

    // Checkerboard 2x2 -> 1x1 averages to ~50% gray.
    const TextureImage checker = makeImagePixels(
        2, 2, {{255, 255, 255, 255}, {0, 0, 0, 255}, {0, 0, 0, 255}, {255, 255, 255, 255}});
    TextureImage avg = resizeImage(checker, 1, 1);
    ASSERT_TRUE(avg.valid());
    const Pixel mid = pixelAt(avg, 0, 0);
    EXPECT_NEAR(static_cast<int>(mid.r), 128, 3);
    EXPECT_NEAR(static_cast<int>(mid.g), 128, 3);
    EXPECT_NEAR(static_cast<int>(mid.b), 128, 3);

    // Same-size resize returns the same pixel data; invalid input -> empty.
    TextureImage same = resizeImage(solid, 4, 4);
    ASSERT_TRUE(same.valid());
    EXPECT_EQ(same.rgba, solid.rgba);
    EXPECT_FALSE(resizeImage(TextureImage{}, 2, 2).valid());
}

// ---------------------------------------------------------------------------
// Texture atlas
// ---------------------------------------------------------------------------

Mesh makeAtlasQuadWithUvs(const std::vector<Vec2>& uvs) {
    Mesh m;
    for (const Vec2& uv : uvs) {
        m.vertices.push_back(makeVertex({uv.x, uv.y, 0.0f}, {0.0f, 0.0f, 1.0f}, uv));
    }
    m.indices = {0, 1, 2, 0, 2, 3};
    return m;
}

TEST(TextureAtlasTest, PacksTwoTexturedMaterialsAndRemapsUvs) {
    TempDir dir("atlas_");
    const Pixel red{200, 30, 40, 255};
    const Pixel blue{30, 60, 220, 255};
    const Pixel green{20, 180, 60, 255};

    Model model = Model::makeDefault("atlas_unit");
    const TextureImage imageA = makeHalfSplitImage(8, 8, red, blue);
    const TextureImage imageB = makeSolidImage(4, 4, green);
    auto assetA = makeTextureAsset("unittextures/tex_a.png", imageA);
    auto assetB = makeTextureAsset("unittextures/tex_b.png", imageB);
    ASSERT_TRUE(assetA.ok());
    ASSERT_TRUE(assetB.ok());
    model.textures.push_back(*assetA);
    model.textures.push_back(*assetB);
    const std::vector<uint8_t> originalAData = assetA->data;
    const std::vector<uint8_t> originalBData = assetB->data;

    model.materials.clear();
    Material matA;
    matA.name = "mat_a";
    matA.colorTexture = "unittextures/tex_a.png";
    Material matB;
    matB.name = "mat_b";
    matB.colorTexture = "unittextures/tex_b.png";
    model.materials.push_back(matA);
    model.materials.push_back(matB);
    model.texture1 = matA.colorTexture;
    model.texture2 = "unittextures/old_second.png";

    model.root().name = "root";
    model.root().material = 0;
    // Vertex 0 uses u = 1.0 to verify UV wrapping into the tile (1.0 -> 0.0).
    model.root().mesh = makeAtlasQuadWithUvs({{1.0f, 0.25f}, {0.75f, 0.25f}, {0.75f, 0.75f}, {0.25f, 0.75f}});
    PieceId child = addTestPiece(
        model, kRootPieceId, "child",
        makeAtlasQuadWithUvs({{0.5f, 0.5f}, {0.5f, 0.5f}, {0.5f, 0.5f}, {0.5f, 0.5f}}), {}, 1);
    (void)child;

    AtlasOptions options;
    options.outputName = "unittextures/atlas.png";
    auto built = buildTextureAtlas(model, options);
    ASSERT_TRUE(built.ok()) << joinDiagnostics(built.diagnostics);
    const AtlasBuildResult& result = *built;
    EXPECT_EQ(result.materialsMerged, 2u);
    EXPECT_EQ(result.piecesRemapped, 2u);
    EXPECT_GE(result.sourceTextures, 2u);
    EXPECT_EQ(result.texture.name, "unittextures/atlas.png");
    EXPECT_GT(result.texture.width, 0u);
    EXPECT_GT(result.texture.height, 0u);
    EXPECT_LE(result.texture.width, 2048u);
    EXPECT_LE(result.texture.height, 2048u);
    EXPECT_FALSE(hasError(result.diagnostics));
    EXPECT_TRUE(hasSeverity(result.diagnostics, Severity::Info));

    // Model materials collapsed to one atlas material; UVs remapped.
    ASSERT_EQ(model.materials.size(), 1u);
    EXPECT_EQ(model.materials[0].name, "atlas");
    EXPECT_EQ(model.materials[0].colorTexture, result.texture.name);
    EXPECT_TRUE(model.materials[0].otherTexture.empty());
    EXPECT_EQ(model.texture1, result.texture.name);
    EXPECT_TRUE(model.texture2.empty());
    for (const Piece& p : model.pieces) EXPECT_EQ(p.material, 0);

    // Original textures remain embedded and unchanged, atlas added.
    ASSERT_EQ(model.textures.size(), 3u);
    const TextureAsset* keptA = findTexture(model, "unittextures/tex_a.png");
    const TextureAsset* keptB = findTexture(model, "unittextures/tex_b.png");
    ASSERT_NE(keptA, nullptr);
    ASSERT_NE(keptB, nullptr);
    EXPECT_EQ(keptA->data, originalAData);
    EXPECT_EQ(keptB->data, originalBData);
    const TextureAsset* atlasAsset = findTexture(model, result.texture.name);
    ASSERT_NE(atlasAsset, nullptr);
    EXPECT_EQ(atlasAsset->data, result.texture.data);

    auto decoded = decodeTexture(result.texture.data, result.texture.name);
    ASSERT_TRUE(decoded.ok()) << joinDiagnostics(decoded.diagnostics);
    EXPECT_EQ(static_cast<uint32_t>(decoded->width), result.texture.width);
    EXPECT_EQ(static_cast<uint32_t>(decoded->height), result.texture.height);
    EXPECT_EQ(decoded->width & (decoded->width - 1), 0); // power of two
    EXPECT_EQ(decoded->height & (decoded->height - 1), 0);

    // Sampling the atlas at remapped UVs yields the expected source colors.
    const Piece& root = model.root();
    ASSERT_EQ(root.mesh.vertices.size(), 4u);
    expectPixelNear(sampleAtUv(*decoded, root.mesh.vertices[0].uv.x, root.mesh.vertices[0].uv.y),
                    red, 4, "root v0 (left half)");
    expectPixelNear(sampleAtUv(*decoded, root.mesh.vertices[1].uv.x, root.mesh.vertices[1].uv.y),
                    blue, 4, "root v1 (right half)");
    expectPixelNear(sampleAtUv(*decoded, root.mesh.vertices[2].uv.x, root.mesh.vertices[2].uv.y),
                    blue, 4, "root v2 (right half)");
    expectPixelNear(sampleAtUv(*decoded, root.mesh.vertices[3].uv.x, root.mesh.vertices[3].uv.y),
                    red, 4, "root v3 (left half)");
    const Piece* childPiece = model.findPiece(2);
    ASSERT_NE(childPiece, nullptr);
    ASSERT_EQ(childPiece->mesh.vertices.size(), 4u);
    for (size_t i = 0; i < 4; ++i) {
        expectPixelNear(sampleAtUv(*decoded, childPiece->mesh.vertices[i].uv.x,
                                   childPiece->mesh.vertices[i].uv.y),
                        green, 4, "child green");
    }
}

TEST(TextureAtlasTest, SupportsOtherTextureAndUntexturedTiles) {
    const Pixel colorA{200, 30, 95};
    const Pixel glow{10, 250, 20};
    const Pixel colorB{20, 180, 60};

    Model model = Model::makeDefault("atlas_other");
    auto assetA = makeTextureAsset("unittextures/a.png", makeSolidImage(4, 4, colorA));
    auto assetGlow = makeTextureAsset("unittextures/a_glow.png", makeSolidImage(4, 4, glow));
    auto assetB = makeTextureAsset("unittextures/b.png", makeSolidImage(4, 4, colorB));
    ASSERT_TRUE(assetA.ok());
    ASSERT_TRUE(assetGlow.ok());
    ASSERT_TRUE(assetB.ok());
    model.textures.push_back(*assetA);
    model.textures.push_back(*assetGlow);
    model.textures.push_back(*assetB);
    const size_t originalTextureCount = model.textures.size();

    model.materials.clear();
    Material matA;
    matA.name = "mat_a";
    matA.colorTexture = "unittextures/a.png";
    matA.otherTexture = "unittextures/a_glow.png";
    Material matPlain;
    matPlain.name = "mat_plain";
    matPlain.colorTexture.clear();
    matPlain.otherTexture.clear();
    matPlain.diffuse = Vec3(0.2f, 0.4f, 0.6f);
    matPlain.opacity = 0.5f;
    Material matB;
    matB.name = "mat_b";
    matB.colorTexture = "unittextures/b.png";
    model.materials.push_back(matA);
    model.materials.push_back(matPlain);
    model.materials.push_back(matB);

    model.root().name = "root";
    model.root().material = 0;
    model.root().mesh = makeAtlasQuadWithUvs({{0.5f, 0.5f}, {0.5f, 0.5f}, {0.5f, 0.5f}, {0.5f, 0.5f}});
    PieceId plainPiece = addTestPiece(
        model, kRootPieceId, "plain",
        makeAtlasQuadWithUvs({{0.1f, 0.2f}, {0.9f, 0.2f}, {0.9f, 0.8f}, {0.1f, 0.8f}}), {}, 1);
    PieceId texturedB = addTestPiece(
        model, kRootPieceId, "textured_b",
        makeAtlasQuadWithUvs({{0.25f, 0.25f}, {0.75f, 0.25f}, {0.75f, 0.75f}, {0.25f, 0.75f}}), {}, 2);

    AtlasOptions options;
    options.maxSize = 512;
    options.padding = 4;
    options.powerOfTwo = true;
    options.outputName = "unittextures/atlas.png";
    auto built = buildTextureAtlas(model, options);
    ASSERT_TRUE(built.ok()) << joinDiagnostics(built.diagnostics);
    const AtlasBuildResult& result = *built;
    EXPECT_EQ(result.materialsMerged, 3u);
    EXPECT_EQ(result.piecesRemapped, 3u);
    EXPECT_EQ(result.texture.name, "unittextures/atlas.png");

    ASSERT_EQ(model.materials.size(), 1u);
    const Material& atlasMat = model.materials[0];
    EXPECT_EQ(atlasMat.name, "atlas");
    EXPECT_EQ(atlasMat.colorTexture, "unittextures/atlas.png");
    ASSERT_FALSE(atlasMat.otherTexture.empty());
    EXPECT_EQ(atlasMat.otherTexture, "unittextures/atlas_other.png");
    EXPECT_EQ(model.texture1, "unittextures/atlas.png");
    EXPECT_EQ(model.texture2, "unittextures/atlas_other.png");

    // Original textures retained, both atlases added.
    EXPECT_EQ(model.textures.size(), originalTextureCount + 2);
    EXPECT_NE(findTexture(model, "unittextures/a.png"), nullptr);
    EXPECT_NE(findTexture(model, "unittextures/a_glow.png"), nullptr);
    EXPECT_NE(findTexture(model, "unittextures/b.png"), nullptr);
    const TextureAsset* atlasColorAsset = findTexture(model, "unittextures/atlas.png");
    const TextureAsset* atlasOtherAsset = findTexture(model, "unittextures/atlas_other.png");
    ASSERT_NE(atlasColorAsset, nullptr);
    ASSERT_NE(atlasOtherAsset, nullptr);
    EXPECT_EQ(atlasColorAsset->width, atlasOtherAsset->width);
    EXPECT_EQ(atlasColorAsset->height, atlasOtherAsset->height);

    auto colorImg = decodeTexture(atlasColorAsset->data, atlasColorAsset->name);
    auto otherImg = decodeTexture(atlasOtherAsset->data, atlasOtherAsset->name);
    ASSERT_TRUE(colorImg.ok()) << joinDiagnostics(colorImg.diagnostics);
    ASSERT_TRUE(otherImg.ok()) << joinDiagnostics(otherImg.diagnostics);
    EXPECT_EQ(colorImg->width, otherImg->width);
    EXPECT_EQ(colorImg->height, otherImg->height);

    const Piece* root = model.findPiece(kRootPieceId);
    const Piece* plain = model.findPiece(plainPiece);
    const Piece* bPiece = model.findPiece(texturedB);
    ASSERT_NE(root, nullptr);
    ASSERT_NE(plain, nullptr);
    ASSERT_NE(bPiece, nullptr);

    // Textured material A with other texture.
    expectPixelNear(sampleAtUv(*colorImg, root->mesh.vertices[0].uv.x, root->mesh.vertices[0].uv.y),
                    colorA, 4, "mat_a color");
    expectPixelNear(sampleAtUv(*otherImg, root->mesh.vertices[0].uv.x, root->mesh.vertices[0].uv.y),
                    glow, 4, "mat_a other");

    // Untextured material: all UVs collapse to the solid tile center; color =
    // diffuse * 255, alpha = opacity * 255; missing other tile is opaque black.
    for (size_t i = 1; i < plain->mesh.vertices.size(); ++i) {
        EXPECT_TRUE(nearVec2(plain->mesh.vertices[i].uv, plain->mesh.vertices[0].uv, 1e-6f));
    }
    const Pixel plainColor = sampleAtUv(*colorImg, plain->mesh.vertices[0].uv.x,
                                        plain->mesh.vertices[0].uv.y);
    expectPixelNear(plainColor, Pixel{51, 102, 153, 128}, 3, "plain solid tile");
    const Pixel plainOther = sampleAtUv(*otherImg, plain->mesh.vertices[0].uv.x,
                                        plain->mesh.vertices[0].uv.y);
    expectPixelNear(plainOther, Pixel{0, 0, 0, 255}, 1, "plain neutral other");

    // Textured material B without other texture.
    expectPixelNear(sampleAtUv(*colorImg, bPiece->mesh.vertices[0].uv.x, bPiece->mesh.vertices[0].uv.y),
                    colorB, 4, "mat_b color");
    expectPixelNear(sampleAtUv(*otherImg, bPiece->mesh.vertices[0].uv.x, bPiece->mesh.vertices[0].uv.y),
                    Pixel{0, 0, 0, 255}, 1, "mat_b neutral other");

    // Diagnostics mention the second atlas layout.
    EXPECT_TRUE(hasSeverity(result.diagnostics, Severity::Info));
}

TEST(TextureAtlasTest, FailuresLeaveModelUnchanged) {
    auto expectFailure = [](Model& model, const AtlasOptions& options, const std::string& what) {
        SCOPED_TRACE(what);
        const Model snapshot = model;
        auto r = buildTextureAtlas(model, options);
        EXPECT_FALSE(r.ok());
        EXPECT_TRUE(hasError(r.diagnostics));
        expectAtlasRelevantStateSame(snapshot, model);
    };

    // Missing color texture.
    {
        Model m = Model::makeDefault("missing_color");
        m.root().mesh = makeQuadMesh();
        m.materials[0].colorTexture = "unittextures/does_not_exist.png";
        expectFailure(m, AtlasOptions{}, "missing color texture");
    }
    // Missing other texture.
    {
        Model m = Model::makeDefault("missing_other");
        m.root().mesh = makeQuadMesh();
        auto a = makeTextureAsset("unittextures/a.png", makeSolidImage(2, 2, {1, 2, 3, 255}));
        ASSERT_TRUE(a.ok());
        m.textures.push_back(*a);
        m.materials[0].colorTexture = "unittextures/a.png";
        m.materials[0].otherTexture = "unittextures/missing_other.png";
        expectFailure(m, AtlasOptions{}, "missing other texture");
    }
    // Corrupt texture data.
    {
        Model m = Model::makeDefault("corrupt");
        m.root().mesh = makeQuadMesh();
        TextureAsset bad;
        bad.name = "unittextures/bad.png";
        bad.format = "png";
        bad.data = {'n', 'o', 't', ' ', 'p', 'n', 'g'};
        bad.width = 4;
        bad.height = 4;
        m.textures.push_back(bad);
        m.materials[0].colorTexture = bad.name;
        expectFailure(m, AtlasOptions{}, "corrupt texture data");
    }
    // No materials.
    {
        Model m = Model::makeDefault("no_materials");
        m.root().mesh = makeQuadMesh();
        m.materials.clear();
        expectFailure(m, AtlasOptions{}, "no materials");
    }
    // Cannot fit even 1x1 tiles within max size (padding makes packing fail).
    {
        Model m = Model::makeDefault("tiny_atlas");
        m.root().mesh = makeQuadMesh();
        m.root().material = 0;
        PieceId child = addTestPiece(m, kRootPieceId, "child", makeQuadMesh(), {}, 1);
        (void)child;
        Material second = m.materials[0];
        second.name = "second";
        m.materials.push_back(second);
        AtlasOptions options;
        options.maxSize = 1;
        options.padding = 4;
        options.powerOfTwo = true;
        expectFailure(m, options, "tiles cannot fit within max size");
    }
}

// ---------------------------------------------------------------------------
// Texture optimization
// ---------------------------------------------------------------------------

TEST(TextureTest, OptimizeTextureAssetResizesAndReencodesPng) {
    // 16x8 gradient image.
    std::vector<Pixel> pixels(16 * 8);
    for (int y = 0; y < 8; ++y) {
        for (int x = 0; x < 16; ++x) {
            pixels[static_cast<size_t>(y) * 16 + x] = Pixel{static_cast<uint8_t>(x * 16),
                                                            static_cast<uint8_t>(y * 32), 128, 255};
        }
    }
    const TextureImage image = makeImagePixels(16, 8, pixels);
    auto assetRes = makeTextureAsset("unittextures/big.png", image, "external/big_src.png");
    ASSERT_TRUE(assetRes.ok());
    const TextureAsset original = *assetRes;

    auto optimized = optimizeTextureAsset(original, 8);
    ASSERT_TRUE(optimized.ok()) << joinDiagnostics(optimized.diagnostics);
    EXPECT_EQ(optimized->name, "unittextures/big.png");
    EXPECT_EQ(optimized->originalPath, "external/big_src.png");
    EXPECT_EQ(optimized->format, "png");
    EXPECT_EQ(optimized->width, 8u);
    EXPECT_EQ(optimized->height, 4u);
    auto decoded = decodeTexture(optimized->data, optimized->name);
    ASSERT_TRUE(decoded.ok()) << joinDiagnostics(decoded.diagnostics);
    EXPECT_EQ(decoded->width, 8);
    EXPECT_EQ(decoded->height, 4);
    // Original asset unchanged.
    EXPECT_EQ(original.width, 16u);
    EXPECT_EQ(original.height, 8u);
    EXPECT_EQ(original.data, assetRes->data);

    // Limit larger than image: dimensions preserved, still re-encoded PNG.
    auto untouched = optimizeTextureAsset(original, 100);
    ASSERT_TRUE(untouched.ok());
    EXPECT_EQ(untouched->width, 16u);
    EXPECT_EQ(untouched->height, 8u);
    EXPECT_EQ(untouched->format, "png");
    auto untouchedDecoded = decodeTexture(untouched->data, untouched->name);
    ASSERT_TRUE(untouchedDecoded.ok());
    EXPECT_EQ(untouchedDecoded->width, 16);
    EXPECT_EQ(untouchedDecoded->height, 8);

    // TGA input gets re-encoded as PNG and respects max dimension 1.
    TextureAsset tgaAsset;
    tgaAsset.name = "unittextures/small.tga";
    tgaAsset.originalPath = "small.tga";
    tgaAsset.format = "tga";
    tgaAsset.width = 2;
    tgaAsset.height = 2;
    tgaAsset.data = makeTgaBytes(2, 2, {{1, 2, 3, 255}, {4, 5, 6, 255}, {7, 8, 9, 255}, {10, 11, 12, 255}});
    auto tgaOpt = optimizeTextureAsset(tgaAsset, 1);
    ASSERT_TRUE(tgaOpt.ok()) << joinDiagnostics(tgaOpt.diagnostics);
    EXPECT_EQ(tgaOpt->format, "png");
    EXPECT_EQ(tgaOpt->width, 1u);
    EXPECT_EQ(tgaOpt->height, 1u);
    EXPECT_EQ(tgaOpt->name, tgaAsset.name);
    EXPECT_EQ(tgaOpt->originalPath, tgaAsset.originalPath);
    auto tgaDecoded = decodeTexture(tgaOpt->data, tgaOpt->name);
    ASSERT_TRUE(tgaDecoded.ok());

    // Failures: empty and corrupt data.
    TextureAsset empty;
    empty.name = "empty.png";
    auto emptyOpt = optimizeTextureAsset(empty, 64);
    EXPECT_FALSE(emptyOpt.ok());
    EXPECT_TRUE(hasError(emptyOpt.diagnostics));
    TextureAsset corrupt;
    corrupt.name = "corrupt.png";
    corrupt.data = {'b', 'a', 'd'};
    auto corruptOpt = optimizeTextureAsset(corrupt, 64);
    EXPECT_FALSE(corruptOpt.ok());
    EXPECT_TRUE(hasError(corruptOpt.diagnostics));
}

} // namespace
} // namespace rme
