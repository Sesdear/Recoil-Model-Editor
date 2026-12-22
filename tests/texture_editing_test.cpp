#include <gtest/gtest.h>

#include "TestUtils.h"

#include "materials/Texture.h"
#include "materials/TextureEditing.h"

#include <cmath>
#include <cstdint>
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

void expectImagesEqual(const TextureImage& actual, const TextureImage& expected, int tolerance = 0) {
    ASSERT_TRUE(actual.valid());
    ASSERT_EQ(actual.width, expected.width);
    ASSERT_EQ(actual.height, expected.height);
    for (int y = 0; y < expected.height; ++y) {
        for (int x = 0; x < expected.width; ++x) {
            const Pixel a = pixelAt(actual, x, y);
            const Pixel e = pixelAt(expected, x, y);
            EXPECT_LE(std::abs(static_cast<int>(a.r) - static_cast<int>(e.r)), tolerance)
                << "R at (" << x << "," << y << ")";
            EXPECT_LE(std::abs(static_cast<int>(a.g) - static_cast<int>(e.g)), tolerance)
                << "G at (" << x << "," << y << ")";
            EXPECT_LE(std::abs(static_cast<int>(a.b) - static_cast<int>(e.b)), tolerance)
                << "B at (" << x << "," << y << ")";
            EXPECT_LE(std::abs(static_cast<int>(a.a) - static_cast<int>(e.a)), tolerance)
                << "A at (" << x << "," << y << ")";
        }
    }
}

// ---------------------------------------------------------------------------
// Image construction
// ---------------------------------------------------------------------------

TEST(TextureEditingTest, MakeSolidImageFillsRgba) {
    const TextureImage image = makeSolidImage(3, 2, 10, 20, 30, 40);
    ASSERT_TRUE(image.valid());
    EXPECT_EQ(image.width, 3);
    EXPECT_EQ(image.height, 2);
    for (int y = 0; y < image.height; ++y) {
        for (int x = 0; x < image.width; ++x) {
            const Pixel p = pixelAt(image, x, y);
            EXPECT_EQ(p.r, 10);
            EXPECT_EQ(p.g, 20);
            EXPECT_EQ(p.b, 30);
            EXPECT_EQ(p.a, 40);
        }
    }

    EXPECT_FALSE(makeSolidImage(0, 4, 1, 2, 3, 255).valid());
    EXPECT_FALSE(makeSolidImage(4, -2, 1, 2, 3, 255).valid());
    EXPECT_FALSE(makeSolidImage(16385, 1, 1, 2, 3, 255).valid());

    const TextureImage tex2 = makeTexture2Image(2, 2, 5, 6, 7, 8);
    ASSERT_TRUE(tex2.valid());
    const Pixel p = pixelAt(tex2, 1, 1);
    EXPECT_EQ(p.r, 5);
    EXPECT_EQ(p.g, 6);
    EXPECT_EQ(p.b, 7);
    EXPECT_EQ(p.a, 8);
}

// ---------------------------------------------------------------------------
// Alpha channel editing
// ---------------------------------------------------------------------------

TEST(TextureEditingTest, FillAndInvertAlphaPreserveRgb) {
    const TextureImage image = makeImagePixels(2, 1, {{10, 20, 30, 0}, {40, 50, 60, 200}});

    const TextureImage filled = fillAlpha(image, 77);
    ASSERT_TRUE(filled.valid());
    EXPECT_EQ(pixelAt(filled, 0, 0).a, 77);
    EXPECT_EQ(pixelAt(filled, 1, 0).a, 77);
    EXPECT_EQ(pixelAt(filled, 0, 0).r, 10);
    EXPECT_EQ(pixelAt(filled, 1, 0).g, 50);
    EXPECT_EQ(pixelAt(filled, 1, 0).b, 60);

    const TextureImage inverted = invertAlpha(image);
    ASSERT_TRUE(inverted.valid());
    EXPECT_EQ(pixelAt(inverted, 0, 0).a, 255);
    EXPECT_EQ(pixelAt(inverted, 1, 0).a, 55);
    EXPECT_EQ(pixelAt(inverted, 0, 0).r, 10);
    EXPECT_EQ(pixelAt(inverted, 1, 0).g, 50);
    EXPECT_EQ(pixelAt(inverted, 1, 0).b, 60);

    EXPECT_FALSE(fillAlpha(TextureImage{}, 12).valid());
    EXPECT_FALSE(invertAlpha(TextureImage{}).valid());
}

TEST(TextureEditingTest, ApplyAlphaMaskPreservesRgb) {
    const TextureImage image =
        makeImagePixels(2, 2, {{10, 20, 30, 255}, {40, 50, 60, 255}, {70, 80, 90, 255}, {100, 110, 120, 255}});
    const TextureImage alphaMask =
        makeImagePixels(2, 2, {{0, 0, 0, 0}, {0, 0, 0, 64}, {0, 0, 0, 128}, {0, 0, 0, 255}});

    const TextureImage fromAlpha = applyAlphaMask(image, alphaMask);
    ASSERT_TRUE(fromAlpha.valid());
    EXPECT_EQ(pixelAt(fromAlpha, 0, 0).a, 0);
    EXPECT_EQ(pixelAt(fromAlpha, 1, 0).a, 64);
    EXPECT_EQ(pixelAt(fromAlpha, 0, 1).a, 128);
    EXPECT_EQ(pixelAt(fromAlpha, 1, 1).a, 255);
    for (int y = 0; y < image.height; ++y) {
        for (int x = 0; x < image.width; ++x) {
            EXPECT_EQ(pixelAt(fromAlpha, x, y).r, pixelAt(image, x, y).r);
            EXPECT_EQ(pixelAt(fromAlpha, x, y).g, pixelAt(image, x, y).g);
            EXPECT_EQ(pixelAt(fromAlpha, x, y).b, pixelAt(image, x, y).b);
        }
    }

    // Fully opaque mask: luminance is used instead of alpha.
    const TextureImage lumaMask = makeImagePixels(2, 1, {{255, 0, 0, 255}, {0, 0, 0, 255}});
    const TextureImage lumaImage = makeImagePixels(2, 1, {{1, 2, 3, 255}, {4, 5, 6, 255}});
    const TextureImage fromLuma = applyAlphaMask(lumaImage, lumaMask);
    ASSERT_TRUE(fromLuma.valid());
    EXPECT_NEAR(pixelAt(fromLuma, 0, 0).a, 76, 1);
    EXPECT_EQ(pixelAt(fromLuma, 1, 0).a, 0);
    EXPECT_EQ(pixelAt(fromLuma, 0, 0).r, 1);

    // The mask is resized to the image size.
    const TextureImage smallMask = makeImagePixels(1, 1, {{255, 255, 255, 255}});
    const TextureImage resized = applyAlphaMask(image, smallMask);
    ASSERT_TRUE(resized.valid());
    EXPECT_EQ(pixelAt(resized, 0, 0).a, 255);
    EXPECT_EQ(pixelAt(resized, 1, 1).a, 255);

    EXPECT_FALSE(applyAlphaMask(TextureImage{}, alphaMask).valid());
    EXPECT_FALSE(applyAlphaMask(image, TextureImage{}).valid());
}

TEST(TextureEditingTest, AlphaMaskImageIsOpaqueGrayscale) {
    const TextureImage image = makeImagePixels(2, 1, {{1, 2, 3, 0}, {4, 5, 6, 200}});
    const TextureImage mask = alphaMaskImage(image);
    ASSERT_TRUE(mask.valid());
    const Pixel dark = pixelAt(mask, 0, 0);
    EXPECT_EQ(dark.r, 0);
    EXPECT_EQ(dark.g, 0);
    EXPECT_EQ(dark.b, 0);
    EXPECT_EQ(dark.a, 255);
    const Pixel light = pixelAt(mask, 1, 0);
    EXPECT_EQ(light.r, 200);
    EXPECT_EQ(light.g, 200);
    EXPECT_EQ(light.b, 200);
    EXPECT_EQ(light.a, 255);
    EXPECT_FALSE(alphaMaskImage(TextureImage{}).valid());
}

TEST(TextureEditingTest, AlphaStatsOpaqueAndPartial) {
    const TextureImage opaque =
        makeImagePixels(2, 2, {{1, 2, 3, 255}, {4, 5, 6, 255}, {7, 8, 9, 255}, {10, 11, 12, 255}});
    const AlphaStats opaqueStats = alphaStats(opaque);
    EXPECT_EQ(opaqueStats.min, 255);
    EXPECT_EQ(opaqueStats.max, 255);
    EXPECT_DOUBLE_EQ(opaqueStats.average, 255.0);
    EXPECT_EQ(opaqueStats.transparentPixels, 0u);
    EXPECT_EQ(opaqueStats.opaquePixels, 4u);
    EXPECT_EQ(opaqueStats.partialPixels, 0u);
    EXPECT_EQ(opaqueStats.totalPixels, 4u);
    EXPECT_FALSE(opaqueStats.hasTransparency());
    EXPECT_TRUE(opaqueStats.fullyOpaque());

    const TextureImage partial =
        makeImagePixels(2, 2, {{0, 0, 0, 0}, {0, 0, 0, 128}, {0, 0, 0, 255}, {0, 0, 0, 255}});
    const AlphaStats partialStats = alphaStats(partial);
    EXPECT_EQ(partialStats.min, 0);
    EXPECT_EQ(partialStats.max, 255);
    EXPECT_DOUBLE_EQ(partialStats.average, (0.0 + 128.0 + 255.0 + 255.0) / 4.0);
    EXPECT_EQ(partialStats.transparentPixels, 1u);
    EXPECT_EQ(partialStats.opaquePixels, 2u);
    EXPECT_EQ(partialStats.partialPixels, 1u);
    EXPECT_EQ(partialStats.totalPixels, 4u);
    EXPECT_TRUE(partialStats.hasTransparency());
    EXPECT_FALSE(partialStats.fullyOpaque());

    const AlphaStats invalid = alphaStats(TextureImage{});
    EXPECT_EQ(invalid.min, 255);
    EXPECT_EQ(invalid.max, 0);
    EXPECT_DOUBLE_EQ(invalid.average, 0.0);
    EXPECT_EQ(invalid.totalPixels, 0u);
    EXPECT_FALSE(invalid.hasTransparency());
    EXPECT_FALSE(invalid.fullyOpaque());
}

// ---------------------------------------------------------------------------
// Final material preview
// ---------------------------------------------------------------------------

TEST(TextureEditingTest, FinalMaterialPreviewMixesTeamColorAndGlow) {
    const TextureImage tex1 = makeImagePixels(1, 1, {{255, 0, 0, 128}});
    const Vec3 teamColor(0.0f, 0.0f, 1.0f);

    const TextureImage preview = makeFinalMaterialPreview(tex1, nullptr, teamColor);
    ASSERT_TRUE(preview.valid());
    Pixel p = pixelAt(preview, 0, 0);
    EXPECT_NEAR(p.r, 127, 2); // 255 * (1 - 128/255)
    EXPECT_EQ(p.g, 0);
    EXPECT_NEAR(p.b, 128, 2); // 255 * (128/255)
    EXPECT_EQ(p.a, 255);

    const TextureImage tex2 = makeImagePixels(1, 1, {{51, 0, 0, 255}});
    const TextureImage withGlow = makeFinalMaterialPreview(tex1, &tex2, teamColor);
    ASSERT_TRUE(withGlow.valid());
    p = pixelAt(withGlow, 0, 0);
    EXPECT_NEAR(p.r, 178, 2); // 127 + 51
    EXPECT_NEAR(p.g, 51, 2);
    EXPECT_NEAR(p.b, 179, 2); // 128 + 51
    EXPECT_EQ(p.a, 255);

    // texture2 alpha is a 1-bit cutout: >= 128 keeps the pixel, below discards it.
    const TextureImage cutout = makeImagePixels(2, 1, {{0, 0, 0, 127}, {0, 0, 0, 128}});
    const TextureImage wideTex1 = makeImagePixels(2, 1, {{255, 255, 255, 0}, {255, 255, 255, 0}});
    const TextureImage cutoutPreview = makeFinalMaterialPreview(wideTex1, &cutout, teamColor);
    ASSERT_TRUE(cutoutPreview.valid());
    EXPECT_EQ(pixelAt(cutoutPreview, 0, 0).a, 0);
    EXPECT_EQ(pixelAt(cutoutPreview, 1, 0).a, 255);

    EXPECT_FALSE(makeFinalMaterialPreview(TextureImage{}, nullptr, teamColor).valid());
}

// ---------------------------------------------------------------------------
// Encoding, asset creation and replacement
// ---------------------------------------------------------------------------

TEST(TextureEditingTest, TextureNameExtension) {
    EXPECT_EQ(textureNameExtension("unittextures/body.PNG"), "png");
    EXPECT_EQ(textureNameExtension("unittextures/body.tga"), "tga");
    EXPECT_EQ(textureNameExtension("body"), "");
    EXPECT_EQ(textureNameExtension("dir.v1/body"), "");
}

TEST(TextureEditingTest, EncodeTextureImageSupportsPngAndTga) {
    const TextureImage image = makeImagePixels(2, 1, {{1, 2, 3, 255}, {4, 5, 6, 128}});

    auto png = encodeTextureImage(image, "PNG");
    ASSERT_TRUE(png.ok());
    auto decodedPng = decodeTexture(*png, "test.png");
    ASSERT_TRUE(decodedPng.ok());
    expectImagesEqual(*decodedPng, image);

    auto tga = encodeTextureImage(image, "Tga");
    ASSERT_TRUE(tga.ok());
    auto decodedTga = decodeTexture(*tga, "test.tga");
    ASSERT_TRUE(decodedTga.ok());
    expectImagesEqual(*decodedTga, image);

    auto unsupported = encodeTextureImage(image, "jpg");
    EXPECT_FALSE(unsupported.ok());
    EXPECT_TRUE(hasError(unsupported.diagnostics));
}

TEST(TextureEditingTest, CreateTextureAssetPngAndTgaRoundTrip) {
    const TextureImage image =
        makeImagePixels(2, 2, {{10, 20, 30, 40}, {50, 60, 70, 80}, {90, 100, 110, 120}, {130, 140, 150, 160}});

    auto png = createTextureAsset("unittextures/body.png", image, "png", "source/original.png");
    ASSERT_TRUE(png.ok()) << joinDiagnostics(png.diagnostics);
    EXPECT_EQ(png->name, "unittextures/body.png");
    EXPECT_EQ(png->originalPath, "source/original.png");
    EXPECT_EQ(png->format, "png");
    EXPECT_EQ(png->width, 2u);
    EXPECT_EQ(png->height, 2u);
    ASSERT_FALSE(png->data.empty());
    auto decodedPng = decodeTextureAsset(*png);
    ASSERT_TRUE(decodedPng.ok()) << joinDiagnostics(decodedPng.diagnostics);
    expectImagesEqual(*decodedPng, image);

    auto tga = createTextureAsset("unittextures/body.tga", image, "tga");
    ASSERT_TRUE(tga.ok()) << joinDiagnostics(tga.diagnostics);
    EXPECT_EQ(tga->name, "unittextures/body.tga");
    EXPECT_EQ(tga->format, "tga");
    EXPECT_TRUE(tga->originalPath.empty());
    auto decodedTga = decodeTextureAsset(*tga);
    ASSERT_TRUE(decodedTga.ok()) << joinDiagnostics(decodedTga.diagnostics);
    expectImagesEqual(*decodedTga, image);

    // The name extension is replaced when it does not match the encoded format.
    auto renamed = createTextureAsset("unittextures/body.tga", image, "png");
    ASSERT_TRUE(renamed.ok());
    EXPECT_EQ(renamed->name, "unittextures/body.png");
    EXPECT_EQ(renamed->format, "png");

    auto noExtension = createTextureAsset("unittextures/body", image, "tga");
    ASSERT_TRUE(noExtension.ok());
    EXPECT_EQ(noExtension->name, "unittextures/body.tga");

    // Dots in directory components are not extensions.
    auto dottedDir = createTextureAsset("v1.2/body.jpg", image, "png");
    ASSERT_TRUE(dottedDir.ok());
    EXPECT_EQ(dottedDir->name, "v1.2/body.png");

    auto unsupported = createTextureAsset("unittextures/body.jpg", image, "jpg");
    EXPECT_FALSE(unsupported.ok());
    EXPECT_TRUE(hasError(unsupported.diagnostics));
}

TEST(TextureEditingTest, ReplaceTextureAssetImageKeepsOrConvertsFormat) {
    const TextureImage original = makeImagePixels(1, 1, {{1, 2, 3, 255}});
    const TextureImage replacement = makeImagePixels(2, 1, {{10, 20, 30, 40}, {50, 60, 70, 80}});

    auto pngAsset = createTextureAsset("unittextures/body.png", original, "png");
    ASSERT_TRUE(pngAsset.ok());
    auto replacedPng = replaceTextureAssetImage(*pngAsset, replacement);
    ASSERT_TRUE(replacedPng.ok()) << joinDiagnostics(replacedPng.diagnostics);
    EXPECT_EQ(replacedPng->name, "unittextures/body.png");
    EXPECT_EQ(replacedPng->format, "png");
    EXPECT_EQ(replacedPng->width, 2u);
    auto decodedPng = decodeTextureAsset(*replacedPng);
    ASSERT_TRUE(decodedPng.ok());
    expectImagesEqual(*decodedPng, replacement);

    auto tgaAsset = createTextureAsset("unittextures/body.tga", original, "tga");
    ASSERT_TRUE(tgaAsset.ok());
    auto replacedTga = replaceTextureAssetImage(*tgaAsset, replacement);
    ASSERT_TRUE(replacedTga.ok()) << joinDiagnostics(replacedTga.diagnostics);
    EXPECT_EQ(replacedTga->name, "unittextures/body.tga");
    EXPECT_EQ(replacedTga->format, "tga");
    auto decodedTga = decodeTextureAsset(*replacedTga);
    ASSERT_TRUE(decodedTga.ok());
    expectImagesEqual(*decodedTga, replacement);

    // Non-PNG/TGA assets become PNG and their extension is rewritten.
    TextureAsset jpgAsset;
    jpgAsset.name = "unittextures/photo.jpg";
    jpgAsset.format = "jpg";
    jpgAsset.data = {1, 2, 3};
    auto replacedJpg = replaceTextureAssetImage(jpgAsset, replacement);
    ASSERT_TRUE(replacedJpg.ok()) << joinDiagnostics(replacedJpg.diagnostics);
    EXPECT_EQ(replacedJpg->name, "unittextures/photo.png");
    EXPECT_EQ(replacedJpg->format, "png");
    auto decodedJpg = decodeTextureAsset(*replacedJpg);
    ASSERT_TRUE(decodedJpg.ok());
    expectImagesEqual(*decodedJpg, replacement);

    TextureAsset bmpNoExtension;
    bmpNoExtension.name = "unittextures/photo";
    bmpNoExtension.format = "bmp";
    auto replacedBmp = replaceTextureAssetImage(bmpNoExtension, replacement);
    ASSERT_TRUE(replacedBmp.ok());
    EXPECT_EQ(replacedBmp->name, "unittextures/photo.png");

    EXPECT_FALSE(replaceTextureAssetImage(jpgAsset, TextureImage{}).ok());
}

// ---------------------------------------------------------------------------
// Texture2 presets
// ---------------------------------------------------------------------------

TEST(TextureEditingTest, Texture2Presets) {
    const Texture2PresetSettings neutral = texture2PresetSettings(Texture2Preset::Neutral);
    EXPECT_EQ(neutral.r, 0);
    EXPECT_EQ(neutral.g, 0);
    EXPECT_EQ(neutral.b, 0);
    EXPECT_EQ(neutral.a, 255);
    EXPECT_FALSE(neutral.useMainTextureSize);
    EXPECT_EQ(neutral.width, 16);
    EXPECT_EQ(neutral.height, 16);

    const Texture2PresetSettings matte = texture2PresetSettings(Texture2Preset::Matte);
    EXPECT_TRUE(matte.useMainTextureSize);
    EXPECT_EQ(matte.r, 0);
    EXPECT_EQ(matte.g, 0);
    EXPECT_EQ(matte.b, 0);
    EXPECT_EQ(matte.a, 255);

    const Texture2PresetSettings reflective = texture2PresetSettings(Texture2Preset::Reflective);
    EXPECT_TRUE(reflective.useMainTextureSize);
    EXPECT_EQ(reflective.r, 0);
    EXPECT_EQ(reflective.g, 160);
    EXPECT_EQ(reflective.b, 0);
    EXPECT_EQ(reflective.a, 255);

    const Texture2PresetSettings glow = texture2PresetSettings(Texture2Preset::Glow);
    EXPECT_TRUE(glow.useMainTextureSize);
    EXPECT_EQ(glow.r, 160);
    EXPECT_EQ(glow.g, 0);
    EXPECT_EQ(glow.b, 0);
    EXPECT_EQ(glow.a, 255);

    const Texture2PresetSettings custom = texture2PresetSettings(Texture2Preset::Custom);
    EXPECT_FALSE(custom.useMainTextureSize);
    EXPECT_EQ(custom.r, 0);
    EXPECT_EQ(custom.g, 0);
    EXPECT_EQ(custom.b, 0);
    EXPECT_EQ(custom.a, 255);
    EXPECT_EQ(custom.width, 16);
    EXPECT_EQ(custom.height, 16);
}

TEST(TextureEditingTest, FinalMaterialPreviewSamplesTexture2ByUv) {
    // texture1 is 4x1 and texture2 is 2x1: texel x of texture2 covers two
    // texture1 pixels, exactly like GL sampling with the same UVs.
    const TextureImage tex1 = makeImagePixels(4, 1, {{0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}});
    const TextureImage tex2 = makeImagePixels(2, 1, {{255, 0, 0, 255}, {0, 0, 0, 255}});
    const TextureImage preview = makeFinalMaterialPreview(tex1, &tex2, Vec3(0.0f, 0.0f, 0.0f));
    ASSERT_TRUE(preview.valid());
    EXPECT_EQ(pixelAt(preview, 0, 0).r, 255);
    EXPECT_EQ(pixelAt(preview, 1, 0).r, 255);
    EXPECT_EQ(pixelAt(preview, 2, 0).r, 0);
    EXPECT_EQ(pixelAt(preview, 3, 0).r, 0);
}

} // namespace
} // namespace rme
