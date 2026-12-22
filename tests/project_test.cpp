#include <gtest/gtest.h>

#include "TestUtils.h"

#include "core/Geometry.h"
#include "core/Transform.h"
#include "core/Validation.h"
#include "materials/Texture.h"
#include "project/ProjectIO.h"
#include "project/ZipArchive.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <vector>

namespace rme {
namespace {

using namespace rme::test;

TextureImage solidImage(int w, int h, uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
    TextureImage img;
    img.width = w;
    img.height = h;
    img.rgba.resize(static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
    for (size_t i = 0; i < static_cast<size_t>(w) * static_cast<size_t>(h); ++i) {
        img.rgba[i * 4 + 0] = r;
        img.rgba[i * 4 + 1] = g;
        img.rgba[i * 4 + 2] = b;
        img.rgba[i * 4 + 3] = a;
    }
    return img;
}

TextureAsset makeAsset(const std::string& name, const std::string& originalPath, uint8_t r,
                       uint8_t g, uint8_t b) {
    auto res = makeTextureAsset(name, solidImage(4, 4, r, g, b), originalPath);
    EXPECT_TRUE(res.ok()) << joinDiagnostics(res.diagnostics);
    return res.ok() ? *res : TextureAsset{};
}

void expectCollisionNear(const CollisionVolume& expected, const CollisionVolume& actual) {
    EXPECT_EQ(static_cast<int>(actual.type), static_cast<int>(expected.type));
    EXPECT_EQ(static_cast<int>(actual.axis), static_cast<int>(expected.axis));
    EXPECT_VEC3_NEAR(actual.scales, expected.scales, 1e-5f);
    EXPECT_VEC3_NEAR(actual.offsets, expected.offsets, 1e-5f);
}

void expectExportSettingsEqual(const ExportSettings& e, const ExportSettings& a) {
    EXPECT_EQ(a.fullPackage, e.fullPackage);
    EXPECT_EQ(a.outputDirectory, e.outputDirectory);
    EXPECT_EQ(a.unitName, e.unitName);
    EXPECT_EQ(a.side, e.side);
    EXPECT_EQ(a.objectName, e.objectName);
    EXPECT_EQ(a.scriptName, e.scriptName);
    EXPECT_EQ(a.modelRelativePath, e.modelRelativePath);
    EXPECT_EQ(a.textureDir, e.textureDir);
    EXPECT_EQ(a.unitDefRelativePath, e.unitDefRelativePath);
    EXPECT_EQ(a.scriptRelativePath, e.scriptRelativePath);
    EXPECT_EQ(a.collisionLuaRelativePath, e.collisionLuaRelativePath);
    EXPECT_EQ(a.exportCollisionLua, e.exportCollisionLua);
    EXPECT_EQ(a.exportAnimationLua, e.exportAnimationLua);
    EXPECT_EQ(a.exportTextures, e.exportTextures);
    EXPECT_EQ(a.useExistingScripts, e.useExistingScripts);
}

void expectModelsEqual(const Model& expected, const Model& actual) {
    EXPECT_EQ(actual.name, expected.name);
    EXPECT_EQ(actual.sourceFormat, expected.sourceFormat);
    EXPECT_EQ(actual.nextPieceId, expected.nextPieceId);

    ASSERT_EQ(actual.pieces.size(), expected.pieces.size());
    for (size_t i = 0; i < expected.pieces.size(); ++i) {
        const Piece& e = expected.pieces[i];
        const Piece& a = actual.pieces[i];
        SCOPED_TRACE("piece " + std::to_string(i) + " (" + e.name + ")");
        EXPECT_EQ(a.id, e.id);
        EXPECT_EQ(a.name, e.name);
        EXPECT_EQ(a.parent, e.parent);
        EXPECT_EQ(a.children, e.children);
        EXPECT_EQ(a.material, e.material);
        EXPECT_EQ(a.visible, e.visible);
        EXPECT_EQ(a.locked, e.locked);
        EXPECT_EQ(a.marker, e.marker);
        EXPECT_VEC3_NEAR(a.transform.position, e.transform.position, 1e-5f);
        EXPECT_TRUE(nearQuat(a.transform.rotation, e.transform.rotation, 1e-5f));
        EXPECT_VEC3_NEAR(a.transform.scale, e.transform.scale, 1e-5f);
        expectCollisionNear(e.collision, a.collision);
        ASSERT_EQ(a.mesh.vertices.size(), e.mesh.vertices.size());
        for (size_t v = 0; v < e.mesh.vertices.size(); ++v) {
            EXPECT_VEC3_NEAR(a.mesh.vertices[v].position, e.mesh.vertices[v].position, 1e-5f);
            EXPECT_VEC3_NEAR(a.mesh.vertices[v].normal, e.mesh.vertices[v].normal, 1e-5f);
            EXPECT_TRUE(nearVec2(a.mesh.vertices[v].uv, e.mesh.vertices[v].uv, 1e-5f));
        }
        EXPECT_EQ(a.mesh.indices, e.mesh.indices);
    }

    ASSERT_EQ(actual.materials.size(), expected.materials.size());
    for (size_t i = 0; i < expected.materials.size(); ++i) {
        const Material& e = expected.materials[i];
        const Material& a = actual.materials[i];
        EXPECT_EQ(a.name, e.name);
        EXPECT_EQ(a.colorTexture, e.colorTexture);
        EXPECT_EQ(a.otherTexture, e.otherTexture);
        EXPECT_VEC3_NEAR(a.diffuse, e.diffuse, 1e-5f);
        EXPECT_VEC3_NEAR(a.specular, e.specular, 1e-5f);
        EXPECT_NEAR(a.shininess, e.shininess, 1e-4f);
        EXPECT_NEAR(a.opacity, e.opacity, 1e-5f);
    }

    ASSERT_EQ(actual.textures.size(), expected.textures.size());
    for (size_t i = 0; i < expected.textures.size(); ++i) {
        const TextureAsset& e = expected.textures[i];
        const TextureAsset& a = actual.textures[i];
        EXPECT_EQ(a.name, e.name);
        EXPECT_EQ(a.originalPath, e.originalPath);
        EXPECT_EQ(a.format, e.format);
        EXPECT_EQ(a.width, e.width);
        EXPECT_EQ(a.height, e.height);
        EXPECT_EQ(a.data, e.data);
    }
    EXPECT_EQ(actual.texture1, expected.texture1);
    EXPECT_EQ(actual.texture2, expected.texture2);

    EXPECT_NEAR(actual.s3o.radius, expected.s3o.radius, 1e-5f);
    EXPECT_NEAR(actual.s3o.height, expected.s3o.height, 1e-5f);
    EXPECT_VEC3_NEAR(actual.s3o.mid, expected.s3o.mid, 1e-5f);
    EXPECT_EQ(actual.s3o.autoFit, expected.s3o.autoFit);
    EXPECT_EQ(actual.s3o.manualBounds, expected.s3o.manualBounds);
    EXPECT_EQ(actual.s3o.boundsOverride.valid, expected.s3o.boundsOverride.valid);
    if (expected.s3o.boundsOverride.valid) {
        EXPECT_VEC3_NEAR(actual.s3o.boundsOverride.min, expected.s3o.boundsOverride.min, 1e-5f);
        EXPECT_VEC3_NEAR(actual.s3o.boundsOverride.max, expected.s3o.boundsOverride.max, 1e-5f);
    }

    expectCollisionNear(expected.unitCollision, actual.unitCollision);
    expectCollisionNear(expected.selectionCollision, actual.selectionCollision);
    EXPECT_EQ(actual.usePieceCollisionVolumes, expected.usePieceCollisionVolumes);
    EXPECT_EQ(actual.usePieceSelectionVolumes, expected.usePieceSelectionVolumes);

    ASSERT_EQ(actual.animations.size(), expected.animations.size());
    for (size_t i = 0; i < expected.animations.size(); ++i) {
        const Animation& e = expected.animations[i];
        const Animation& a = actual.animations[i];
        EXPECT_EQ(a.name, e.name);
        EXPECT_NEAR(a.duration, e.duration, 1e-6);
        EXPECT_EQ(a.loop, e.loop);
        ASSERT_EQ(a.tracks.size(), e.tracks.size());
        for (size_t t = 0; t < e.tracks.size(); ++t) {
            EXPECT_EQ(a.tracks[t].piece, e.tracks[t].piece);
            EXPECT_EQ(static_cast<int>(a.tracks[t].channel),
                      static_cast<int>(e.tracks[t].channel));
            ASSERT_EQ(a.tracks[t].keyframes.size(), e.tracks[t].keyframes.size());
            for (size_t k = 0; k < e.tracks[t].keyframes.size(); ++k) {
                EXPECT_NEAR(a.tracks[t].keyframes[k].time, e.tracks[t].keyframes[k].time, 1e-6);
                EXPECT_VEC3_NEAR(a.tracks[t].keyframes[k].value, e.tracks[t].keyframes[k].value,
                                 1e-5f);
            }
        }
    }
    expectExportSettingsEqual(expected.exportSettings, actual.exportSettings);
}

Model buildRichModel() {
    Model model = Model::makeDefault("rich_unit");
    model.sourceFormat = "obj";
    model.materials[0].name = "body_mat";
    model.materials[0].colorTexture = "unittextures/body.png";
    model.materials[0].otherTexture = "unittextures/body_glow.png";
    model.materials[0].diffuse = Vec3(0.8f, 0.6f, 0.4f);
    model.materials[0].specular = Vec3(0.2f, 0.3f, 0.4f);
    model.materials[0].shininess = 42.5f;
    model.materials[0].opacity = 0.75f;
    Material detail;
    detail.name = "detail_mat";
    detail.colorTexture = "unittextures/detail.png";
    detail.diffuse = Vec3(0.1f, 0.2f, 0.3f);
    detail.specular = Vec3(0.9f, 0.8f, 0.7f);
    detail.shininess = 8.0f;
    detail.opacity = 1.0f;
    model.materials.push_back(detail);

    model.textures.push_back(makeAsset("unittextures/body.png", "source/body.png", 200, 30, 40));
    model.textures.push_back(
        makeAsset("unittextures/body_glow.png", "source/body_glow.png", 10, 240, 20));
    model.textures.push_back(
        makeAsset("unittextures/detail.png", "source/detail.png", 20, 30, 220));
    model.texture1 = "unittextures/body.png";
    model.texture2 = "unittextures/body_glow.png";

    model.s3o.radius = 3.25f;
    model.s3o.height = 2.5f;
    model.s3o.mid = Vec3(0.1f, -0.2f, 0.3f);
    model.s3o.autoFit = false;
    model.s3o.manualBounds = true;
    model.s3o.boundsOverride.expand(Vec3(-4.0f, -3.0f, -2.0f));
    model.s3o.boundsOverride.expand(Vec3(4.0f, 3.0f, 2.0f));

    model.unitCollision.type = CollisionType::Cylinder;
    model.unitCollision.axis = Axis::X;
    model.unitCollision.scales = Vec3(5, 6, 7);
    model.unitCollision.offsets = Vec3(1, 2, 3);
    model.selectionCollision.type = CollisionType::Ellipsoid;
    model.selectionCollision.axis = Axis::Z;
    model.selectionCollision.scales = Vec3(8, 9, 10);
    model.selectionCollision.offsets = Vec3(-1, -2, -3);
    model.usePieceCollisionVolumes = true;
    model.usePieceSelectionVolumes = false;

    model.root().name = "root";
    model.root().material = 0;
    model.root().mesh = makeCubeMesh(1.0f);
    model.root().transform.position = Vec3(0.5f, 0, 0);
    model.root().collision.type = CollisionType::Cylinder;
    model.root().collision.axis = Axis::Z;
    model.root().collision.scales = Vec3(2, 3, 4);
    model.root().collision.offsets = Vec3(0.1f, 0.2f, 0.3f);

    Transform bodyT;
    bodyT.position = Vec3(1, 2, 3);
    bodyT.rotation = fromEulerDegrees(Vec3(15, 30, -45));
    bodyT.scale = Vec3(2, 0.5f, 1.5f);
    PieceId body = addTestPiece(model, kRootPieceId, "body", makeQuadMesh(2, 1), bodyT, 0);
    Piece* bodyPiece = model.findPiece(body);
    bodyPiece->visible = false;
    bodyPiece->locked = true;
    bodyPiece->collision.type = CollisionType::Box;
    bodyPiece->collision.scales = Vec3(4, 2, 6);
    bodyPiece->collision.offsets = Vec3(0, 1, -1);

    Transform barrelT;
    barrelT.position = Vec3(-0.5f, 1, 0.25f);
    barrelT.rotation = fromEulerDegrees(Vec3(0, 70, 20));
    barrelT.scale = Vec3(1, 2, 3);
    addTestPiece(model, body, "barrel", makeTriangleMesh(), barrelT, 1);

    Transform muzzleT;
    muzzleT.position = Vec3(0.5f, 1.5f, 0);
    addTestPiece(model, kRootPieceId, "muzzle", {}, muzzleT, -1, true);

    Animation spin;
    spin.name = "spin";
    spin.duration = 3.5;
    spin.loop = true;
    setKeyframe(spin, body, AnimationChannel::Rotation, 0.0, Vec3(0, 0, 0));
    setKeyframe(spin, body, AnimationChannel::Rotation, 2.0, Vec3(0, 180, 0));
    setKeyframe(spin, body, AnimationChannel::Rotation, 3.5, Vec3(0, 360, 0));
    setKeyframe(spin, kRootPieceId, AnimationChannel::Position, 0.0, Vec3(0));
    setKeyframe(spin, kRootPieceId, AnimationChannel::Position, 1.75, Vec3(0, 0.25f, 0));
    model.animations.push_back(spin);
    Animation open;
    open.name = "open";
    open.duration = 1.0;
    open.loop = false;
    setKeyframe(open, body, AnimationChannel::Visibility, 0.0, Vec3(1, 0, 0));
    setKeyframe(open, body, AnimationChannel::Visibility, 0.5, Vec3(0, 0, 0));
    setKeyframe(open, body, AnimationChannel::Visibility, 1.0, Vec3(1, 0, 0));
    model.animations.push_back(open);

    ExportSettings& es = model.exportSettings;
    es.fullPackage = true;
    es.outputDirectory = "out";
    es.unitName = "rich_unit";
    es.side = "CORE";
    es.objectName = "rich.s3o";
    es.scriptName = "rich_script";
    es.modelRelativePath = "objects3d/rich.s3o";
    es.textureDir = "customtex";
    es.unitDefRelativePath = "units/rich.lua";
    es.scriptRelativePath = "scripts/rich.lua";
    es.collisionLuaRelativePath = "scripts/generated/rich_collision.lua";
    es.exportCollisionLua = false;
    es.exportAnimationLua = true;
    es.exportTextures = false;
    es.useExistingScripts = true;
    return model;
}

void replaceAll(std::string& text, const std::string& from, const std::string& to) {
    if (from.empty()) return;
    size_t pos = 0;
    while ((pos = text.find(from, pos)) != std::string::npos) {
        text.replace(pos, from.size(), to);
        pos += to.size();
    }
}

std::vector<uint8_t> zipWithModifiedManifest(const std::vector<uint8_t>& original,
                                             const std::string& from, const std::string& to,
                                             bool* foundOut = nullptr) {
    auto entries = project::readZip(original);
    EXPECT_TRUE(entries.ok()) << joinDiagnostics(entries.diagnostics);
    if (!entries.ok()) return {};
    std::vector<project::ZipEntry> modified = *entries;
    bool found = false;
    for (auto& entry : modified) {
        if (entry.name != "manifest.json") continue;
        std::string text(entry.data.begin(), entry.data.end());
        if (text.find(from) != std::string::npos) found = true;
        replaceAll(text, from, to);
        entry.data.assign(text.begin(), text.end());
    }
    if (foundOut) *foundOut = found;
    auto zip = project::buildZip(modified);
    EXPECT_TRUE(zip.ok()) << joinDiagnostics(zip.diagnostics);
    return zip.ok() ? *zip : std::vector<uint8_t>{};
}

// ---------------------------------------------------------------------------
// Serialization
// ---------------------------------------------------------------------------

TEST(ProjectIOTest, RichModelRoundtripAndDeterministicSerialization) {
    Model model = buildRichModel();
    const auto issues = validateModel(model);
    ASSERT_FALSE(hasValidationErrors(issues)) << formatValidationIssues(issues);

    auto bytes1 = project::serializeProject(model);
    ASSERT_TRUE(bytes1.ok()) << joinDiagnostics(bytes1.diagnostics);
    auto bytes2 = project::serializeProject(model);
    ASSERT_TRUE(bytes2.ok()) << joinDiagnostics(bytes2.diagnostics);
    EXPECT_EQ(*bytes1, *bytes2); // deterministic archive bytes

    ASSERT_GE(bytes1->size(), 4u);
    EXPECT_EQ((*bytes1)[0], 'P');
    EXPECT_EQ((*bytes1)[1], 'K');

    auto entries = project::readZip(*bytes1);
    ASSERT_TRUE(entries.ok()) << joinDiagnostics(entries.diagnostics);
    bool sawManifest = false;
    size_t nonManifestEntries = 0;
    for (const auto& entry : *entries) {
        if (entry.name == "manifest.json") {
            sawManifest = true;
            const std::string manifest(entry.data.begin(), entry.data.end());
            EXPECT_NE(manifest.find("\"format\":\"rmodel\""), std::string::npos);
            EXPECT_NE(manifest.find("\"formatVersion\":1"), std::string::npos);
            EXPECT_NE(manifest.find("\"sourceFormat\":\"obj\""), std::string::npos);
        } else {
            ++nonManifestEntries;
            EXPECT_EQ(entry.name.find(".."), std::string::npos);
        }
    }
    EXPECT_TRUE(sawManifest);
    EXPECT_EQ(nonManifestEntries, model.textures.size());

    auto loaded = project::deserializeProject(*bytes1);
    ASSERT_TRUE(loaded.ok()) << joinDiagnostics(loaded.diagnostics);
    expectModelsEqual(model, *loaded);

    auto loadedPtr = project::deserializeProject(bytes1->data(), bytes1->size());
    ASSERT_TRUE(loadedPtr.ok()) << joinDiagnostics(loadedPtr.diagnostics);
    expectModelsEqual(model, *loadedPtr);

    // Re-serializing the deserialized model is deterministic and identical.
    auto bytes3 = project::serializeProject(*loaded);
    ASSERT_TRUE(bytes3.ok()) << joinDiagnostics(bytes3.diagnostics);
    EXPECT_EQ(*bytes1, *bytes3);

    // Texture bytes survive exactly.
    ASSERT_EQ(loaded->textures.size(), model.textures.size());
    for (size_t i = 0; i < model.textures.size(); ++i) {
        EXPECT_EQ(loaded->textures[i].data, model.textures[i].data);
    }
}

TEST(ProjectIOTest, SaveLoadFileAndAtomicErrors) {
    TempDir dir("proj_file_");
    Model model = buildRichModel();
    const std::string path = dir.file("rich.rmodel");
    auto saved = project::saveProjectFile(model, path);
    ASSERT_TRUE(saved.ok()) << joinDiagnostics(saved.diagnostics);
    ASSERT_TRUE(fileExists(path));

    auto loaded = project::loadProjectFile(path);
    ASSERT_TRUE(loaded.ok()) << joinDiagnostics(loaded.diagnostics);
    expectModelsEqual(model, *loaded);

    // Saving to another path produces byte-identical file (deterministic).
    const std::string path2 = dir.file("rich2.rmodel");
    auto saved2 = project::saveProjectFile(model, path2);
    ASSERT_TRUE(saved2.ok()) << joinDiagnostics(saved2.diagnostics);
    EXPECT_EQ(readBytes(path), readBytes(path2));

    // Missing file / corrupt file.
    auto missing = project::loadProjectFile(dir.file("missing.rmodel"));
    EXPECT_FALSE(missing.ok());
    EXPECT_TRUE(hasError(missing.diagnostics));
    const std::string corruptPath = dir.file("corrupt.rmodel");
    ASSERT_TRUE(writeText(corruptPath, "not a zip"));
    auto corrupt = project::loadProjectFile(corruptPath);
    EXPECT_FALSE(corrupt.ok());
    EXPECT_TRUE(hasError(corrupt.diagnostics));

    // Save rejects empty path.
    auto emptyPath = project::saveProjectFile(model, "");
    EXPECT_FALSE(emptyPath.ok());
    EXPECT_TRUE(hasError(emptyPath.diagnostics));

    // Invalid model (NaN) is rejected before writing.
    Model bad = model;
    bad.root().mesh.vertices[0].position.x = std::numeric_limits<float>::quiet_NaN();
    const std::string badPath = dir.file("bad.rmodel");
    auto badSave = project::saveProjectFile(bad, badPath);
    EXPECT_FALSE(badSave.ok());
    EXPECT_TRUE(hasError(badSave.diagnostics));
    EXPECT_FALSE(fileExists(badPath));
    auto badSerialize = project::serializeProject(bad);
    EXPECT_FALSE(badSerialize.ok());
    EXPECT_TRUE(hasError(badSerialize.diagnostics));
}

TEST(ProjectIOTest, RejectsCorruptedZipManifestAssetsAndVersions) {
    Model model = buildRichModel();
    auto validBytes = project::serializeProject(model);
    ASSERT_TRUE(validBytes.ok());
    const std::vector<uint8_t>& bytes = *validBytes;

    auto expectFails = [](const std::vector<uint8_t>& data, const std::string& what) {
        SCOPED_TRACE(what);
        auto r = project::deserializeProject(data);
        EXPECT_FALSE(r.ok());
        EXPECT_TRUE(hasError(r.diagnostics));
    };

    // Corrupted archive payloads.
    expectFails({}, "empty data");
    expectFails(std::vector<uint8_t>(bytes.begin(), bytes.begin() + bytes.size() / 2),
                "truncated zip");
    {
        auto corrupted = bytes;
        for (size_t i = 0; i < corrupted.size(); ++i) corrupted[i] ^= static_cast<uint8_t>(0x5A + i);
        expectFails(corrupted, "garbage bytes");
    }

    // Rebuild archive with stored entries and flip a texture payload byte (CRC mismatch).
    {
        auto entries = project::readZip(bytes);
        ASSERT_TRUE(entries.ok());
        std::vector<project::ZipEntry> stored = *entries;
        for (auto& e : stored) e.compress = false;
        auto storedZip = project::buildZip(stored);
        ASSERT_TRUE(storedZip.ok()) << joinDiagnostics(storedZip.diagnostics);
        auto corrupted = *storedZip;
        std::vector<uint8_t> needle;
        for (const auto& e : stored) {
            if (e.name != "manifest.json" && !e.data.empty()) {
                needle = e.data;
                break;
            }
        }
        ASSERT_FALSE(needle.empty());
        auto it = std::search(corrupted.begin(), corrupted.end(), needle.begin(), needle.end());
        ASSERT_NE(it, corrupted.end());
        const size_t offset = static_cast<size_t>(it - corrupted.begin());
        corrupted[offset] ^= 0x01;
        expectFails(corrupted, "corrupted texture payload CRC");
    }

    // Missing manifest entry.
    {
        auto entries = project::readZip(bytes);
        ASSERT_TRUE(entries.ok());
        std::vector<project::ZipEntry> modified;
        for (const auto& e : *entries) {
            if (e.name != "manifest.json") modified.push_back(e);
        }
        auto zip = project::buildZip(modified);
        ASSERT_TRUE(zip.ok());
        expectFails(*zip, "missing manifest.json");
    }

    // Malformed manifest JSON.
    {
        auto entries = project::readZip(bytes);
        ASSERT_TRUE(entries.ok());
        std::vector<project::ZipEntry> modified = *entries;
        for (auto& e : modified) {
            if (e.name == "manifest.json") e.data = {'{', '"', 'b', 'a', 'd'};
        }
        auto zip = project::buildZip(modified);
        ASSERT_TRUE(zip.ok());
        expectFails(*zip, "malformed manifest JSON");
    }

    // Wrong format identifier.
    {
        bool found = false;
        auto zip = zipWithModifiedManifest(bytes, "\"format\":\"rmodel\"", "\"format\":\"other\"", &found);
        ASSERT_TRUE(found);
        expectFails(zip, "wrong format field");
    }
    // Unsupported future formatVersion and invalid version 0.
    {
        bool found = false;
        auto zip = zipWithModifiedManifest(bytes, "\"formatVersion\":1", "\"formatVersion\":99", &found);
        ASSERT_TRUE(found);
        expectFails(zip, "future formatVersion");
    }
    {
        bool found = false;
        auto zip = zipWithModifiedManifest(bytes, "\"formatVersion\":1", "\"formatVersion\":0", &found);
        ASSERT_TRUE(found);
        expectFails(zip, "invalid formatVersion 0");
    }

    // Missing embedded texture asset referenced by the manifest.
    {
        auto entries = project::readZip(bytes);
        ASSERT_TRUE(entries.ok());
        std::vector<project::ZipEntry> modified;
        bool dropped = false;
        for (auto it = entries->rbegin(); it != entries->rend(); ++it) {
            if (!dropped && it->name != "manifest.json") {
                dropped = true;
                continue;
            }
            modified.push_back(*it);
        }
        ASSERT_TRUE(dropped);
        auto zip = project::buildZip(modified);
        ASSERT_TRUE(zip.ok());
        expectFails(*zip, "missing embedded texture asset");
    }

    // NaN token in manifest (non-standard JSON) must be rejected.
    {
        bool found = false;
        auto zip = zipWithModifiedManifest(bytes, "\"sourceFormat\":\"obj\"",
                                           "\"sourceFormat\":NaN", &found);
        ASSERT_TRUE(found);
        expectFails(zip, "NaN literal in manifest");
    }

    // ZipArchive safety: duplicate names and path traversal are rejected.
    {
        project::ZipEntry a;
        a.name = "manifest.json";
        a.data = {'1'};
        auto dup = project::buildZip({a, a});
        EXPECT_FALSE(dup.ok());
        project::ZipEntry evil;
        evil.name = "../escape.txt";
        evil.data = {'x'};
        auto traversal = project::buildZip({evil});
        EXPECT_FALSE(traversal.ok());
    }
}

// ---------------------------------------------------------------------------
// Recovery store
// ---------------------------------------------------------------------------

std::string findFileWithExtension(const std::string& dir, const std::string& ext) {
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        if (entry.path().extension() == ext) return entry.path().string();
    }
    return {};
}

TEST(ProjectIOTest, RecoveryStoreWriteInfoLoadClearAndMetaFallback) {
    TempDir tmp("recovery_");
    const std::string recoveryDir = tmp.file("autosave");
    project::RecoveryStore store(recoveryDir);
    EXPECT_EQ(store.directory(), recoveryDir);
    EXPECT_FALSE(store.recoveryInfo().has_value());
    EXPECT_FALSE(store.loadRecovery().ok());

    Model model = buildRichModel();
    auto write = store.writeAutosave(model, "/home/user/projects/rich.rmodel");
    ASSERT_TRUE(write.ok()) << joinDiagnostics(write.diagnostics);

    auto info = store.recoveryInfo();
    ASSERT_TRUE(info.has_value());
    EXPECT_EQ(info->originalProjectPath, "/home/user/projects/rich.rmodel");
    EXPECT_EQ(info->modelName, "rich_unit");
    EXPECT_FALSE(info->timestamp.empty());
    EXPECT_TRUE(fileExists(info->autosavePath));
    EXPECT_NE(info->autosavePath.find(recoveryDir), std::string::npos);

    auto loaded = store.loadRecovery();
    ASSERT_TRUE(loaded.ok()) << joinDiagnostics(loaded.diagnostics);
    expectModelsEqual(model, *loaded);

    // Corrupted sidecar metadata falls back to metadata embedded in the archive.
    const std::string metaPath = findFileWithExtension(recoveryDir, ".json");
    ASSERT_FALSE(metaPath.empty()) << "expected sidecar metadata file";
    ASSERT_TRUE(writeText(metaPath, "{ definitely broken json"));
    auto fallbackInfo = store.recoveryInfo();
    ASSERT_TRUE(fallbackInfo.has_value());
    EXPECT_EQ(fallbackInfo->originalProjectPath, "/home/user/projects/rich.rmodel");
    EXPECT_EQ(fallbackInfo->modelName, "rich_unit");
    EXPECT_FALSE(fallbackInfo->timestamp.empty());
    auto loadedAfterMetaCorruption = store.loadRecovery();
    ASSERT_TRUE(loadedAfterMetaCorruption.ok());
    expectModelsEqual(model, *loadedAfterMetaCorruption);

    // Removing the sidecar entirely still works through embedded manifest metadata.
    std::error_code ec;
    std::filesystem::remove(metaPath, ec);
    ASSERT_FALSE(ec);
    auto noMetaInfo = store.recoveryInfo();
    ASSERT_TRUE(noMetaInfo.has_value());
    EXPECT_EQ(noMetaInfo->originalProjectPath, "/home/user/projects/rich.rmodel");
    EXPECT_EQ(noMetaInfo->modelName, "rich_unit");

    // Clearing removes recovery data.
    EXPECT_TRUE(store.clearRecovery());
    EXPECT_FALSE(store.recoveryInfo().has_value());
    EXPECT_FALSE(store.loadRecovery().ok());
    EXPECT_TRUE(store.clearRecovery()); // clearing absent data is idempotent

    // Corrupted autosave archive cannot be reported as recoverable.
    ASSERT_TRUE(store.writeAutosave(model, "/tmp/x.rmodel").ok());
    const std::string autosavePath = findFileWithExtension(recoveryDir, ".rmodel");
    ASSERT_FALSE(autosavePath.empty());
    ASSERT_TRUE(writeText(autosavePath, "corrupted autosave bytes"));
    EXPECT_FALSE(store.recoveryInfo().has_value());
    EXPECT_FALSE(store.loadRecovery().ok());
    EXPECT_TRUE(store.clearRecovery());

    // Invalid model is rejected by writeAutosave.
    Model bad = model;
    bad.root().transform.scale = Vec3(0, 1, 1);
    auto badWrite = store.writeAutosave(bad, "/tmp/bad.rmodel");
    EXPECT_FALSE(badWrite.ok());
    EXPECT_TRUE(hasError(badWrite.diagnostics));
    EXPECT_FALSE(store.recoveryInfo().has_value());
}

// ---------------------------------------------------------------------------
// Recent projects
// ---------------------------------------------------------------------------

TEST(ProjectIOTest, RecentProjectsAddDedupLimitRemoveClearAndPersistence) {
    TempDir tmp("recent_");
    const std::string file = tmp.file("recent_projects.json");
    project::RecentProjects recent(file);
    EXPECT_TRUE(recent.entries().empty());

    EXPECT_TRUE(recent.add("/a.rmodel"));
    EXPECT_EQ(recent.entries(), (std::vector<std::string>{"/a.rmodel"}));
    EXPECT_TRUE(recent.add("/b.rmodel"));
    EXPECT_EQ(recent.entries(), (std::vector<std::string>{"/b.rmodel", "/a.rmodel"}));
    // Adding an existing entry moves it to the front (dedup).
    EXPECT_TRUE(recent.add("/a.rmodel"));
    EXPECT_EQ(recent.entries(), (std::vector<std::string>{"/a.rmodel", "/b.rmodel"}));
    EXPECT_TRUE(fileExists(file));

    // Limit enforcement.
    EXPECT_TRUE(recent.add("/c.rmodel", 2));
    EXPECT_EQ(recent.entries(), (std::vector<std::string>{"/c.rmodel", "/a.rmodel"}));
    EXPECT_TRUE(recent.add("/d.rmodel", 2));
    EXPECT_EQ(recent.entries(), (std::vector<std::string>{"/d.rmodel", "/c.rmodel"}));
    EXPECT_FALSE(recent.add(""));

    // Persistence across instances.
    {
        project::RecentProjects reloaded(file);
        EXPECT_EQ(reloaded.entries(), (std::vector<std::string>{"/d.rmodel", "/c.rmodel"}));
        EXPECT_TRUE(reloaded.add("/e.rmodel"));
        EXPECT_EQ(reloaded.entries(), (std::vector<std::string>{"/e.rmodel", "/d.rmodel",
                                                                "/c.rmodel"}));
    }
    {
        project::RecentProjects reloaded(file);
        EXPECT_EQ(reloaded.entries(), (std::vector<std::string>{"/e.rmodel", "/d.rmodel",
                                                                "/c.rmodel"}));
        EXPECT_TRUE(reloaded.remove("/d.rmodel"));
        EXPECT_EQ(reloaded.entries(), (std::vector<std::string>{"/e.rmodel", "/c.rmodel"}));
        EXPECT_FALSE(reloaded.remove("/not_there.rmodel"));
    }
    {
        project::RecentProjects reloaded(file);
        EXPECT_EQ(reloaded.entries(), (std::vector<std::string>{"/e.rmodel", "/c.rmodel"}));
        EXPECT_TRUE(reloaded.clear());
        EXPECT_TRUE(reloaded.entries().empty());
    }
    {
        project::RecentProjects reloaded(file);
        EXPECT_TRUE(reloaded.entries().empty());
    }

    // Default (empty backing path) instance works in memory.
    project::RecentProjects memory;
    EXPECT_TRUE(memory.entries().empty());
    EXPECT_TRUE(memory.add("/mem.rmodel"));
    EXPECT_EQ(memory.entries(), (std::vector<std::string>{"/mem.rmodel"}));
    EXPECT_TRUE(memory.clear());
}

TEST(ProjectIOTest, RecentProjectsHandlesMissingAndMalformedFiles) {
    TempDir tmp("recent_bad_");
    const std::string missingPath = tmp.file("absent/recent.json");
    {
        project::RecentProjects recent(missingPath);
        EXPECT_TRUE(recent.entries().empty());
        recent.reload();
        EXPECT_TRUE(recent.entries().empty());
        // Adding creates the file (including parent directory) and persists.
        EXPECT_TRUE(recent.add("/new.rmodel"));
        EXPECT_EQ(recent.entries(), (std::vector<std::string>{"/new.rmodel"}));
    }
    {
        project::RecentProjects recent(missingPath);
        EXPECT_EQ(recent.entries(), (std::vector<std::string>{"/new.rmodel"}));
    }

    // Malformed JSON does not throw and yields empty entries.
    const std::string badPath = tmp.file("bad.json");
    ASSERT_TRUE(writeText(badPath, "{ this is not valid json"));
    {
        project::RecentProjects recent(badPath);
        EXPECT_TRUE(recent.entries().empty());
        recent.reload();
        EXPECT_TRUE(recent.entries().empty());
        // Recover by adding an entry and saving valid JSON.
        EXPECT_TRUE(recent.add("/recovered.rmodel"));
        EXPECT_EQ(recent.entries(), (std::vector<std::string>{"/recovered.rmodel"}));
    }
    {
        project::RecentProjects recent(badPath);
        EXPECT_EQ(recent.entries(), (std::vector<std::string>{"/recovered.rmodel"}));
    }

    // Non-array / mixed-type JSON is tolerated; only string entries are loaded.
    const std::string mixedPath = tmp.file("mixed.json");
    ASSERT_TRUE(writeText(mixedPath,
                          "{\"recentProjects\":[123,\"/keep.rmodel\",null,"
                          "\"/second.rmodel\",true]}"));
    {
        project::RecentProjects recent(mixedPath);
        EXPECT_EQ(recent.entries(),
                  (std::vector<std::string>{"/keep.rmodel", "/second.rmodel"}));
    }
    const std::string wrongTypePath = tmp.file("wrong.json");
    ASSERT_TRUE(writeText(wrongTypePath, "{\"recentProjects\":\"not an array\"}"));
    {
        project::RecentProjects recent(wrongTypePath);
        EXPECT_TRUE(recent.entries().empty());
    }
    const std::string arrayPath = tmp.file("array.json");
    ASSERT_TRUE(writeText(arrayPath, "[1,2,3]"));
    {
        project::RecentProjects recent(arrayPath);
        EXPECT_TRUE(recent.entries().empty());
    }
}

} // namespace
} // namespace rme
