#include <gtest/gtest.h>

#include "TestUtils.h"

#include "core/Model.h"
#include "exporters/PackageExporter.h"
#include "formats/s3o/S3OFormat.h"
#include "materials/Texture.h"
#include "materials/TextureEditing.h"
#include "project/ProjectIO.h"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace rme {
namespace {

using namespace rme::test;

TextureImage makeAtlasImage() {
    TextureImage image;
    image.width = 8;
    image.height = 8;
    image.rgba.resize(8 * 8 * 4);
    for (int y = 0; y < 8; ++y) {
        for (int x = 0; x < 8; ++x) {
            const size_t i = static_cast<size_t>((y * 8 + x) * 4);
            image.rgba[i + 0] = static_cast<uint8_t>(10 + x * 20);
            image.rgba[i + 1] = static_cast<uint8_t>(20 + y * 20);
            image.rgba[i + 2] = static_cast<uint8_t>(30 + (x + y) * 10);
            image.rgba[i + 3] = (x < 4) ? 255 : 0; // team mask on the left half
        }
    }
    return image;
}

void writeBinaryFile(const std::string& path, const std::vector<uint8_t>& bytes) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    ASSERT_TRUE(out.good()) << path;
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    ASSERT_TRUE(out.good()) << path;
}

TEST(TextureWorkflowTest, AcceptanceScenarioS3OSlotsTeamColorExportAndProjectRoundTrip) {
    // 1. Import an S3O without assigned textures.
    Model source = makeDefaultModelWithCube("t34_85");
    source.texture1.clear();
    source.texture2.clear();
    const Result<std::vector<uint8_t>> s3oBytes = s3o::exportModel(source);
    ASSERT_TRUE(s3oBytes.ok());
    const Result<s3o::S3OImportResult> imported = s3o::importModel(*s3oBytes, "t34_85");
    ASSERT_TRUE(imported.ok());
    Model model = imported->model;
    EXPECT_TRUE(model.texture1.empty());
    EXPECT_TRUE(model.texture2.empty());

    // 2. Import the main texture atlas.
    const TextureImage atlasPixels = makeAtlasImage();
    const Result<TextureAsset> atlasAsset =
        createTextureAsset("unittextures/t34_85_atlas.tga", atlasPixels, "tga");
    ASSERT_TRUE(atlasAsset.ok());
    model.textures.push_back(*atlasAsset);
    const size_t atlasIndex = model.textures.size() - 1;

    // 3. Assign it to Texture1.
    model.texture1 = model.textures[atlasIndex].name;
    ASSERT_NE(findTexture(model, model.texture1), nullptr);

    // 4. Manually change the slot value: arbitrary relative path, no blocking.
    model.texture1 = "vehicles/tanks/t34_85_custom.tga";

    // 5. Create a neutral Texture2 in one step (same helper the button uses).
    const TextureImage texture2Pixels = makeTexture2Image(16, 16, 0, 0, 0, 255);
    const Result<TextureAsset> texture2Asset =
        createTextureAsset("t34_85_tex2.tga", texture2Pixels, "tga");
    ASSERT_TRUE(texture2Asset.ok());
    model.textures.push_back(*texture2Asset);

    // 6. Automatic assignment of Texture2.
    model.texture2 = texture2Asset->name;
    ASSERT_NE(findTexture(model, model.texture2), nullptr);
    {
        const Result<TextureImage> decoded = decodeTextureAsset(model.textures.back());
        ASSERT_TRUE(decoded.ok());
        ASSERT_EQ(decoded->width, 16);
        ASSERT_EQ(decoded->height, 16);
        for (size_t i = 0; i < decoded->rgba.size(); i += 4) {
            EXPECT_EQ(decoded->rgba[i + 0], 0);
            EXPECT_EQ(decoded->rgba[i + 1], 0);
            EXPECT_EQ(decoded->rgba[i + 2], 0);
            EXPECT_EQ(decoded->rgba[i + 3], 255);
        }
    }

    // 7. Disable Team Color on the main texture: alpha -> 0, RGB preserved.
    {
        const TextureAsset& atlas = model.textures[atlasIndex];
        const Result<TextureImage> decoded = decodeTextureAsset(atlas);
        ASSERT_TRUE(decoded.ok());
        EXPECT_FALSE(alphaStats(*decoded).fullyOpaque()); // the atlas has a partial mask initially
        const TextureImage cleared = fillAlpha(*decoded, 0);
        ASSERT_EQ(cleared.width, atlasPixels.width);
        for (size_t i = 0; i < cleared.rgba.size(); i += 4) {
            EXPECT_EQ(cleared.rgba[i + 0], atlasPixels.rgba[i + 0]);
            EXPECT_EQ(cleared.rgba[i + 1], atlasPixels.rgba[i + 1]);
            EXPECT_EQ(cleared.rgba[i + 2], atlasPixels.rgba[i + 2]);
            EXPECT_EQ(cleared.rgba[i + 3], 0);
        }
        const Result<TextureAsset> replaced = replaceTextureAssetImage(atlas, cleared);
        ASSERT_TRUE(replaced.ok());
        model.textures[atlasIndex] = *replaced;
    }

    // 8-9. Export the S3O and both textures.
    TempDir temp("rme_texture_workflow_");
    const std::string s3oPath = temp.path().string() + "/t34_85.s3o";
    const Result<std::vector<uint8_t>> exportedS3O = s3o::exportModel(model);
    ASSERT_TRUE(exportedS3O.ok());
    writeBinaryFile(s3oPath, *exportedS3O);

    const std::string texture1Path = temp.path().string() + "/t34_85_atlas.tga";
    const std::string texture2Path = temp.path().string() + "/t34_85_tex2.tga";
    {
        const Result<TextureImage> decoded1 = decodeTextureAsset(model.textures[atlasIndex]);
        ASSERT_TRUE(decoded1.ok());
        const Result<std::vector<uint8_t>> encoded1 = encodeTextureImage(*decoded1, "tga");
        ASSERT_TRUE(encoded1.ok());
        writeBinaryFile(texture1Path, *encoded1);
        const Result<TextureImage> decoded2 = decodeTextureAsset(model.textures.back());
        ASSERT_TRUE(decoded2.ok());
        const Result<std::vector<uint8_t>> encoded2 = encodeTextureImage(*decoded2, "tga");
        ASSERT_TRUE(encoded2.ok());
        writeBinaryFile(texture2Path, *encoded2);
    }

    // 10. Re-import the S3O.
    const Result<s3o::S3OImportResult> reimported = s3o::importFile(s3oPath);
    ASSERT_TRUE(reimported.ok());

    // 11. Paths and RGBA channels survive.
    EXPECT_EQ(reimported->model.texture1, "vehicles/tanks/t34_85_custom.tga");
    EXPECT_EQ(reimported->model.texture2, "t34_85_tex2.tga");
    {
        std::ifstream in(texture1Path, std::ios::binary);
        ASSERT_TRUE(in.good());
        const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)),
                                        std::istreambuf_iterator<char>());
        const Result<TextureImage> decoded = decodeTexture(bytes, texture1Path);
        ASSERT_TRUE(decoded.ok());
        ASSERT_EQ(decoded->width, atlasPixels.width);
        ASSERT_EQ(decoded->height, atlasPixels.height);
        for (size_t i = 0; i < decoded->rgba.size(); i += 4) {
            EXPECT_EQ(decoded->rgba[i + 0], atlasPixels.rgba[i + 0]);
            EXPECT_EQ(decoded->rgba[i + 1], atlasPixels.rgba[i + 1]);
            EXPECT_EQ(decoded->rgba[i + 2], atlasPixels.rgba[i + 2]);
            EXPECT_EQ(decoded->rgba[i + 3], 0);
        }
    }

    // .rmodel round-trip keeps all textures, slot assignments and edited pixels.
    const Result<std::vector<uint8_t>> projectBytes = project::serializeProject(model);
    ASSERT_TRUE(projectBytes.ok());
    const Result<Model> reloaded = project::deserializeProject(*projectBytes);
    ASSERT_TRUE(reloaded.ok());
    EXPECT_EQ(reloaded->texture1, model.texture1);
    EXPECT_EQ(reloaded->texture2, model.texture2);
    ASSERT_EQ(reloaded->textures.size(), model.textures.size());
    for (size_t i = 0; i < model.textures.size(); ++i) {
        EXPECT_EQ(reloaded->textures[i].name, model.textures[i].name);
        EXPECT_EQ(reloaded->textures[i].originalPath, model.textures[i].originalPath);
        EXPECT_EQ(reloaded->textures[i].data, model.textures[i].data);
    }
}

TEST(TextureWorkflowTest, ManualSlotReferenceIsPreservedByStandaloneS3OExport) {
    TempDir temp("rme_texture_export_");
    Model model = makeDefaultModelWithCube("manual_unit");
    const Result<TextureAsset> asset = createTextureAsset("unittextures/atlas.png", makeAtlasImage(), "png");
    ASSERT_TRUE(asset.ok());
    model.textures.push_back(*asset);
    model.materials[0].colorTexture.clear();
    model.materials[0].otherTexture.clear();
    model.texture1 = "vehicles/tanks/custom_name.tga";
    model.texture2.clear();
    model.exportSettings.exportTextures = true;
    model.exportSettings.textureFormat = TextureExportFormat::Tga;
    model.exportSettings.textureConvertOnExport = true;

    const std::string s3oPath = temp.file("objects3d/manual_unit.s3o");
    const Result<PackageExportResult> exported = exportS3OToFile(model, s3oPath);
    ASSERT_TRUE(exported.ok());
    const Result<s3o::S3OFile> parsed = s3o::readFile(s3oPath);
    ASSERT_TRUE(parsed.ok());
    // The manually entered slot string is written verbatim to the S3O header.
    EXPECT_EQ(parsed->texture1, "vehicles/tanks/custom_name.tga");
    // The texture bytes came from the project asset and were written at the
    // same relative path that the header references.
    EXPECT_TRUE(std::filesystem::exists(temp.file("vehicles/tanks/custom_name.tga")));
}

TEST(TextureWorkflowTest, TeamColorMaskOperationsPreserveRgb) {    const TextureImage source = makeAtlasImage();
    const AlphaStats before = alphaStats(source);
    EXPECT_TRUE(before.hasTransparency());
    EXPECT_FALSE(before.fullyOpaque());

    const TextureImage inverted = invertAlpha(source);
    ASSERT_TRUE(inverted.valid());
    for (size_t i = 0; i < source.rgba.size(); i += 4) {
        EXPECT_EQ(inverted.rgba[i + 0], source.rgba[i + 0]);
        EXPECT_EQ(inverted.rgba[i + 1], source.rgba[i + 1]);
        EXPECT_EQ(inverted.rgba[i + 2], source.rgba[i + 2]);
        EXPECT_EQ(inverted.rgba[i + 3], 255 - source.rgba[i + 3]);
    }

    const TextureImage full = fillAlpha(source, 255);
    EXPECT_TRUE(alphaStats(full).fullyOpaque());
    for (size_t i = 0; i < source.rgba.size(); i += 4) {
        EXPECT_EQ(full.rgba[i + 0], source.rgba[i + 0]);
        EXPECT_EQ(full.rgba[i + 3], 255);
    }
}

} // namespace
} // namespace rme
