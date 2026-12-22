#include <gtest/gtest.h>

#include "TestUtils.h"

#include "core/Geometry.h"
#include "core/Validation.h"
#include "formats/s3o/S3OFormat.h"
#include "importers/Importers.h"
#include "materials/Texture.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <limits>
#include <string>
#include <vector>

namespace rme {
namespace {

using namespace rme::test;

std::string base64Encode(const std::vector<uint8_t>& data) {
    static const char* kTable =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((data.size() + 2) / 3 * 4);
    size_t i = 0;
    while (i + 2 < data.size()) {
        const uint32_t n = (static_cast<uint32_t>(data[i]) << 16) |
                           (static_cast<uint32_t>(data[i + 1]) << 8) |
                           static_cast<uint32_t>(data[i + 2]);
        out.push_back(kTable[(n >> 18) & 63]);
        out.push_back(kTable[(n >> 12) & 63]);
        out.push_back(kTable[(n >> 6) & 63]);
        out.push_back(kTable[n & 63]);
        i += 3;
    }
    const size_t remaining = data.size() - i;
    if (remaining == 1) {
        const uint32_t n = static_cast<uint32_t>(data[i]) << 16;
        out.push_back(kTable[(n >> 18) & 63]);
        out.push_back(kTable[(n >> 12) & 63]);
        out.push_back('=');
        out.push_back('=');
    } else if (remaining == 2) {
        const uint32_t n = (static_cast<uint32_t>(data[i]) << 16) |
                           (static_cast<uint32_t>(data[i + 1]) << 8);
        out.push_back(kTable[(n >> 18) & 63]);
        out.push_back(kTable[(n >> 12) & 63]);
        out.push_back(kTable[(n >> 6) & 63]);
        out.push_back('=');
    }
    return out;
}

TextureImage solidTexture(int w, int h, uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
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

void appendF32(std::vector<uint8_t>& out, float v) {
    const size_t off = out.size();
    out.resize(off + 4);
    writeF32LE(out, off, v);
}

void appendU16(std::vector<uint8_t>& out, uint16_t v) {
    out.push_back(static_cast<uint8_t>(v & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
}

void appendU32(std::vector<uint8_t>& out, uint32_t v) {
    const size_t off = out.size();
    out.resize(off + 4);
    writeU32LE(out, off, v);
}

std::vector<uint8_t> makePngBytes(const TextureImage& image) {
    auto png = encodePng(image);
    EXPECT_TRUE(png.ok());
    return png.ok() ? *png : std::vector<uint8_t>{};
}

std::vector<uint8_t> makeGltfBuffer() {
    std::vector<uint8_t> bin;
    // Positions (0,0,0), (1,0,0), (0,1,0)
    for (float v : {0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f}) appendF32(bin, v);
    // Normals +Z
    for (float v : {0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f}) appendF32(bin, v);
    // UVs
    for (float v : {0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f}) appendF32(bin, v);
    // Indices uint16
    appendU16(bin, 0);
    appendU16(bin, 1);
    appendU16(bin, 2);
    return bin; // 102 bytes
}

std::string makeGltfText(const std::vector<uint8_t>& bin, const std::vector<uint8_t>& png) {
    std::string s = R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],)";
    s += R"("nodes":[{"name":"TriNode","mesh":0}],)";
    s += R"("meshes":[{"name":"TriMesh","primitives":[{"attributes":{"POSITION":0,"NORMAL":1,"TEXCOORD_0":2},"indices":3,"material":0}]}],)";
    s += R"("accessors":[)";
    s += R"({"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[1,1,0]},)";
    s += R"({"bufferView":1,"componentType":5126,"count":3,"type":"VEC3"},)";
    s += R"({"bufferView":2,"componentType":5126,"count":3,"type":"VEC2"},)";
    s += R"({"bufferView":3,"componentType":5123,"count":3,"type":"SCALAR"}],)";
    s += R"("bufferViews":[)";
    s += R"({"buffer":0,"byteOffset":0,"byteLength":36},)";
    s += R"({"buffer":0,"byteOffset":36,"byteLength":36},)";
    s += R"({"buffer":0,"byteOffset":72,"byteLength":24},)";
    s += R"({"buffer":0,"byteOffset":96,"byteLength":6}],)";
    s += R"("buffers":[{"byteLength":)" + std::to_string(bin.size()) +
         R"(,"uri":"data:application/octet-stream;base64,)" + base64Encode(bin) + R"("}],)";
    s += R"("materials":[{"name":"mat_gltf","pbrMetallicRoughness":{"baseColorFactor":[0.8,0.2,0.2,1.0],"baseColorTexture":{"index":0}}}],)";
    s += R"("images":[{"uri":"data:image/png;base64,)" + base64Encode(png) + R"(","name":"emb"}],)";
    s += R"("samplers":[{}],"textures":[{"source":0,"sampler":0}]})";
    return s;
}

std::vector<uint8_t> makeGlbBytes(const std::vector<uint8_t>& bin, const std::vector<uint8_t>& png) {
    // BIN chunk: glTF binary buffer (padded to 4 bytes) followed by PNG image.
    std::vector<uint8_t> binChunk = bin;
    while (binChunk.size() % 4 != 0) binChunk.push_back(0);
    const uint32_t imageOffset = static_cast<uint32_t>(binChunk.size());
    binChunk.insert(binChunk.end(), png.begin(), png.end());
    while (binChunk.size() % 4 != 0) binChunk.push_back(0);

    std::string json = R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],)";
    json += R"("nodes":[{"name":"TriNode","mesh":0}],)";
    json += R"("meshes":[{"name":"TriMesh","primitives":[{"attributes":{"POSITION":0,"NORMAL":1,"TEXCOORD_0":2},"indices":3,"material":0}]}],)";
    json += R"("accessors":[)";
    json += R"({"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[1,1,0]},)";
    json += R"({"bufferView":1,"componentType":5126,"count":3,"type":"VEC3"},)";
    json += R"({"bufferView":2,"componentType":5126,"count":3,"type":"VEC2"},)";
    json += R"({"bufferView":3,"componentType":5123,"count":3,"type":"SCALAR"}],)";
    json += R"("bufferViews":[)";
    json += R"({"buffer":0,"byteOffset":0,"byteLength":36},)";
    json += R"({"buffer":0,"byteOffset":36,"byteLength":36},)";
    json += R"({"buffer":0,"byteOffset":72,"byteLength":24},)";
    json += R"({"buffer":0,"byteOffset":96,"byteLength":6},)";
    json += R"({"buffer":0,"byteOffset":)" + std::to_string(imageOffset) +
            R"(,"byteLength":)" + std::to_string(png.size()) + R"(}],)";
    json += R"("buffers":[{"byteLength":)" + std::to_string(binChunk.size()) + R"(}],)";
    json += R"("materials":[{"name":"mat_gltf","pbrMetallicRoughness":{"baseColorFactor":[0.8,0.2,0.2,1.0],"baseColorTexture":{"index":0}}}],)";
    json += R"("images":[{"bufferView":4,"mimeType":"image/png","name":"emb"}],)";
    json += R"("samplers":[{}],"textures":[{"source":0,"sampler":0}]})";

    std::vector<uint8_t> jsonChunk(json.begin(), json.end());
    while (jsonChunk.size() % 4 != 0) jsonChunk.push_back(static_cast<uint8_t>(' '));

    std::vector<uint8_t> glb;
    appendU32(glb, 0x46546C67u); // "glTF"
    appendU32(glb, 2);
    appendU32(glb, static_cast<uint32_t>(12 + 8 + jsonChunk.size() + 8 + binChunk.size()));
    appendU32(glb, static_cast<uint32_t>(jsonChunk.size()));
    appendU32(glb, 0x4E4F534Au); // "JSON"
    glb.insert(glb.end(), jsonChunk.begin(), jsonChunk.end());
    appendU32(glb, static_cast<uint32_t>(binChunk.size()));
    appendU32(glb, 0x004E4942u); // "BIN\0"
    glb.insert(glb.end(), binChunk.begin(), binChunk.end());
    return glb;
}

std::string makeDaeText() {
    return R"(<?xml version="1.0" encoding="utf-8"?>
<COLLADA xmlns="http://www.collada.org/2005/11/COLLADASchema" version="1.4.1">
 <asset><up_axis>Y_UP</up_axis></asset>
 <library_geometries>
  <geometry id="tri-mesh" name="Tri">
   <mesh>
    <source id="tri-positions">
      <float_array id="tri-positions-array" count="9">0 0 0 2 0 0 0 3 0</float_array>
      <technique_common><accessor source="#tri-positions-array" count="3" stride="3"><param name="X" type="float"/><param name="Y" type="float"/><param name="Z" type="float"/></accessor></technique_common>
    </source>
    <vertices id="tri-vertices"><input semantic="POSITION" source="#tri-positions"/></vertices>
    <triangles count="1"><input semantic="VERTEX" source="#tri-vertices" offset="0"/><p>0 1 2</p></triangles>
   </mesh>
  </geometry>
 </library_geometries>
 <library_visual_scenes>
  <visual_scene id="Scene" name="Scene">
   <node id="TriNode" name="TriNode"><instance_geometry url="#tri-mesh"/></node>
  </visual_scene>
 </library_visual_scenes>
 <scene><instance_visual_scene url="#Scene"/></scene>
</COLLADA>)";
}

struct ObjFixture {
    std::string objPath;
    std::string texturePath;
    std::vector<uint8_t> pngBytes;
};

ObjFixture writeObjWithMaterial(const TempDir& dir, const std::string& name,
                                const std::string& texRef, bool writeTexture) {
    ObjFixture fixture;
    fixture.pngBytes = makePngBytes(solidTexture(2, 2, 220, 40, 60));
    fixture.texturePath = dir.file("tex.png");
    if (writeTexture) writeBytes(fixture.texturePath, fixture.pngBytes);
    const std::string mtlPath = dir.file(name + ".mtl");
    writeText(mtlPath,
              "newmtl mat_a\nKa 0.1 0.1 0.1\nKd 0.8 0.8 0.8\n"
              "map_Kd " +
                  texRef + "\n");
    fixture.objPath = dir.file(name + ".obj");
    writeText(fixture.objPath,
              "mtllib " + name + ".mtl\n"
              "o root_obj\n"
              "v 0 0 0\n"
              "v 1 0 0\n"
              "v 0 1 0\n"
              "vt 0 0\n"
              "vt 1 0\n"
              "vt 0 1\n"
              "vn 0 0 1\n"
              "g tri_a\n"
              "usemtl mat_a\n"
              "f 1/1/1 2/2/1 3/3/1\n"
              "o second\n"
              "v 2 0 0\n"
              "v 3 0 0\n"
              "v 2 1 0\n"
              "f 4/1/1 5/2/1 6/3/1\n");
    return fixture;
}

std::string writeTwoObjectObj(const TempDir& dir, const std::string& name) {
    const std::string path = dir.file(name + ".obj");
    writeText(path,
              "o first\n"
              "v 0 0 0\n"
              "v 1 0 0\n"
              "v 0 1 0\n"
              "f 1 2 3\n"
              "o second\n"
              "v 2 0 0\n"
              "v 3 0 0\n"
              "v 2 1 0\n"
              "f 4 5 6\n");
    return path;
}

std::string writeTriangleObj(const TempDir& dir, const std::string& name,
                             const Vec3& a, const Vec3& b, const Vec3& c) {
    const std::string path = dir.file(name + ".obj");
    auto fmt = [](float v) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%.9g", v);
        return std::string(buf);
    };
    std::string text = "o tri\n";
    for (const Vec3& p : {a, b, c}) {
        text += "v " + fmt(p.x) + " " + fmt(p.y) + " " + fmt(p.z) + "\n";
    }
    text += "f 1 2 3\n";
    writeText(path, text);
    return path;
}

void expectBoundsNear(const BoundingBox& actual, const Vec3& min, const Vec3& max,
                      float eps = 1e-3f) {
    ASSERT_TRUE(actual.valid);
    EXPECT_VEC3_NEAR(actual.min, min, eps);
    EXPECT_VEC3_NEAR(actual.max, max, eps);
}

std::vector<Vec3> allWorldPositions(const Model& model) {
    std::vector<Vec3> out;
    for (const auto& p : preorderPieces(model)) {
        const Piece* piece = model.findPiece(p);
        const Mat4 m = worldMatrix(model, p);
        for (const Vertex& v : piece->mesh.vertices) {
            out.push_back(Vec3(m * Vec4(v.position, 1.0f)));
        }
    }
    return out;
}

void expectSameHierarchyStructure(const Model& expected, const std::vector<PieceId>& expectedOrder,
                                  const Model& actual, const std::vector<PieceId>& actualOrder) {
    ASSERT_EQ(actualOrder.size(), expectedOrder.size());
    for (size_t i = 0; i < expectedOrder.size(); ++i) {
        const Piece* e = expected.findPiece(expectedOrder[i]);
        const Piece* a = actual.findPiece(actualOrder[i]);
        ASSERT_NE(e, nullptr);
        ASSERT_NE(a, nullptr);
        EXPECT_EQ(e->name, a->name) << "piece " << i;
        EXPECT_EQ(e->children.size(), a->children.size()) << "piece " << i;
        EXPECT_EQ(e->parent == kInvalidPiece, a->parent == kInvalidPiece) << "piece " << i;
        if (e->parent != kInvalidPiece && a->parent != kInvalidPiece) {
            const Piece* ep = expected.findPiece(e->parent);
            const Piece* ap = actual.findPiece(a->parent);
            ASSERT_NE(ep, nullptr);
            ASSERT_NE(ap, nullptr);
            EXPECT_EQ(ep->name, ap->name) << "piece " << i;
        }
    }
}

// ---------------------------------------------------------------------------
// API helpers
// ---------------------------------------------------------------------------

TEST(ImportersTest, SupportedExtensionsAndUnitFactors) {
    const std::vector<std::string> exts = supportedImportExtensions();
    for (const char* expected : {".obj", ".fbx", ".stl", ".s3o", ".gltf", ".glb", ".dae"}) {
        EXPECT_NE(std::find(exts.begin(), exts.end(), expected), exts.end()) << expected;
    }
    EXPECT_TRUE(isImportExtensionSupported("model.obj"));
    EXPECT_TRUE(isImportExtensionSupported("MODEL.FBX"));
    EXPECT_TRUE(isImportExtensionSupported(".s3o"));
    EXPECT_TRUE(isImportExtensionSupported("stl"));
    EXPECT_TRUE(isImportExtensionSupported("dir/path/scene.glb"));
    EXPECT_FALSE(isImportExtensionSupported(""));
    EXPECT_FALSE(isImportExtensionSupported("model.blend"));
    EXPECT_FALSE(isImportExtensionSupported("model.txt"));

    EXPECT_FLOAT_EQ(unitScaleFactor(ImportOptions::LengthUnit::ModelUnits), 1.0f);
    EXPECT_FLOAT_EQ(unitScaleFactor(ImportOptions::LengthUnit::Meters), 1.0f);
    EXPECT_FLOAT_EQ(unitScaleFactor(ImportOptions::LengthUnit::Centimeters), 0.01f);
    EXPECT_FLOAT_EQ(unitScaleFactor(ImportOptions::LengthUnit::Millimeters), 0.001f);
    EXPECT_FLOAT_EQ(unitScaleFactor(ImportOptions::LengthUnit::Inches), 0.0254f);
    EXPECT_FLOAT_EQ(unitScaleFactor(ImportOptions::LengthUnit::Feet), 0.3048f);
}

TEST(ImportersTest, FinalizeImportedMaterialsSanitizesNamesAndTextures) {
    Model model = Model::makeDefault("m");
    model.materials.clear();
    // Empty list -> default material added.
    std::vector<Diagnostic> diags;
    finalizeImportedMaterials(model, diags);
    ASSERT_EQ(model.materials.size(), 1u);
    EXPECT_FALSE(model.materials[0].name.empty());
    EXPECT_EQ(model.pieces[0].material, 0);

    model = Model::makeDefault("m2");
    model.materials.clear();
    Material a;
    a.name.clear();
    a.colorTexture = "unittextures/a.png";
    Material b;
    b.name = "mat_b";
    b.otherTexture = "unittextures/glow.png";
    model.materials.push_back(a);
    model.materials.push_back(b);
    model.root().material = 7; // out-of-range
    diags.clear();
    finalizeImportedMaterials(model, diags);
    ASSERT_EQ(model.materials.size(), 2u);
    EXPECT_FALSE(model.materials[0].name.empty());
    EXPECT_EQ(model.materials[0].name, "default");
    EXPECT_EQ(model.root().material, 0);
    EXPECT_EQ(model.texture1, "unittextures/a.png");
    EXPECT_EQ(model.texture2, "unittextures/glow.png");
    EXPECT_TRUE(model.s3o.autoFit);
    EXPECT_TRUE(hasWarning(diags)); // multiple materials / textures warning
}

// ---------------------------------------------------------------------------
// OBJ
// ---------------------------------------------------------------------------

TEST(ImportersTest, ImportsObjWithMaterialTextureAndHierarchy) {
    TempDir dir("imp_obj_");
    const ObjFixture fixture = writeObjWithMaterial(dir, "tri", "tex.png", true);
    auto imported = importModelFile(fixture.objPath);
    ASSERT_TRUE(imported.ok()) << joinDiagnostics(imported.diagnostics);
    const Model& model = *imported;
    EXPECT_EQ(model.name, "tri");
    EXPECT_EQ(model.sourceFormat, "obj");
    EXPECT_EQ(computeStats(model).triangles, 2u);
    const auto issues = validateModel(model);
    EXPECT_FALSE(hasValidationErrors(issues)) << formatValidationIssues(issues);

    // Geometry / normals / UVs.
    const BoundingBox bounds = modelBounds(model, true);
    expectBoundsNear(bounds, Vec3(-1.5f, -0.5f, 0.0f), Vec3(1.5f, 0.5f, 0.0f), 1e-3f);
    bool sawNonZeroUv = false;
    bool sawUnitNormal = false;
    for (const Piece& p : model.pieces) {
        for (size_t i = 0; i < p.mesh.vertices.size(); ++i) {
            const Vertex& v = p.mesh.vertices[i];
            EXPECT_TRUE(isFinite(v.position));
            EXPECT_NEAR(glm::length(v.normal), 1.0f, 1e-3f);
            if (glm::length(v.normal) > 0.99f) sawUnitNormal = true;
            if (std::fabs(v.uv.x) > 1e-4f || std::fabs(v.uv.y) > 1e-4f) sawNonZeroUv = true;
        }
        EXPECT_EQ(p.mesh.indices.size() % 3, 0u);
        for (uint32_t idx : p.mesh.indices) EXPECT_LT(idx, p.mesh.vertices.size());
    }
    EXPECT_TRUE(sawNonZeroUv);
    EXPECT_TRUE(sawUnitNormal);

    // Hierarchy: root plus two object children from "o first"/"o second".
    EXPECT_GE(model.pieces.size(), 3u);
    EXPECT_FALSE(preorderPieces(model).empty());
    EXPECT_EQ(preorderPieces(model).size(), model.pieces.size());
    EXPECT_TRUE(model.root().isRoot());
    EXPECT_FALSE(model.root().children.empty());
    bool sawChild = false;
    for (const Piece& p : model.pieces) {
        if (p.id != kRootPieceId) {
            sawChild = true;
            EXPECT_NE(model.findPiece(p.parent), nullptr);
            EXPECT_FALSE(p.name.empty());
        }
    }
    EXPECT_TRUE(sawChild);

    // Material and resolved/embedded texture.
    ASSERT_FALSE(model.materials.empty());
    const Material& mat = model.materials[0];
    EXPECT_FALSE(mat.colorTexture.empty());
    ASSERT_EQ(model.textures.size(), 1u);
    const TextureAsset* tex = findTexture(model, mat.colorTexture);
    ASSERT_NE(tex, nullptr) << "colorTexture=" << mat.colorTexture;
    EXPECT_EQ(tex->data, fixture.pngBytes);
    EXPECT_EQ(tex->width, 2u);
    EXPECT_EQ(tex->height, 2u);
    EXPECT_NE(findTexture(model, model.texture1), nullptr);

    // loadTextures=false skips embedding.
    ImportOptions noTex;
    noTex.loadTextures = false;
    auto noTexRes = importModelFile(fixture.objPath, noTex);
    ASSERT_TRUE(noTexRes.ok()) << joinDiagnostics(noTexRes.diagnostics);
    EXPECT_TRUE(noTexRes->textures.empty());
    EXPECT_EQ(computeStats(*noTexRes).triangles, 2u);
}

TEST(ImportersTest, ObjMissingTextureWarnsButSucceeds) {
    TempDir dir("imp_obj_missing_");
    const ObjFixture fixture = writeObjWithMaterial(dir, "missing", "missing_texture.png", false);
    ASSERT_FALSE(fileExists(dir.file("missing_texture.png")));
    auto imported = importModelFile(fixture.objPath);
    ASSERT_TRUE(imported.ok()) << joinDiagnostics(imported.diagnostics);
    EXPECT_EQ(computeStats(*imported).triangles, 2u);
    EXPECT_TRUE(imported->textures.empty());
    EXPECT_TRUE(hasWarning(imported.diagnostics)) << joinDiagnostics(imported.diagnostics);
    EXPECT_TRUE(hasDiagContainingAny(imported.diagnostics, Severity::Warning,
                                     {"texture", "Texture", "missing", "Missing", "find",
                                      "resolve", "load"}))
        << joinDiagnostics(imported.diagnostics);
    const auto issues = validateModel(*imported);
    EXPECT_FALSE(hasValidationErrors(issues)) << formatValidationIssues(issues);
}

TEST(ImportersTest, ObjFromMemoryAndInvalidInputs) {
    const std::string simpleObj = "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n";
    auto fromMem = importModelBytes(std::vector<uint8_t>(simpleObj.begin(), simpleObj.end()), "obj",
                                    ImportOptions{}, "mem_model");
    ASSERT_TRUE(fromMem.ok()) << joinDiagnostics(fromMem.diagnostics);
    EXPECT_EQ(fromMem->name, "mem_model");
    EXPECT_EQ(fromMem->sourceFormat, "obj");
    EXPECT_EQ(computeStats(*fromMem).triangles, 1u);
    EXPECT_FALSE(hasValidationErrors(validateModel(*fromMem)));

    // Empty data / unsupported hint / corrupt input fail with error diagnostics.
    auto empty = importModelBytes({}, "obj");
    EXPECT_FALSE(empty.ok());
    EXPECT_TRUE(hasError(empty.diagnostics));
    const std::vector<uint8_t> junk = {'n', 'o', 't', ' ', 'a', ' ', 'm', 'o', 'd', 'e', 'l'};
    auto badHint = importModelBytes(junk, "blend");
    EXPECT_FALSE(badHint.ok());
    EXPECT_TRUE(hasError(badHint.diagnostics));
    auto badGltf = importModelBytes(junk, "gltf");
    EXPECT_FALSE(badGltf.ok());
    EXPECT_TRUE(hasError(badGltf.diagnostics));
    auto badGlb = importModelBytes(junk, "glb");
    EXPECT_FALSE(badGlb.ok());
    EXPECT_TRUE(hasError(badGlb.diagnostics));
    auto badS3O = importModelBytes(junk, "s3o");
    EXPECT_FALSE(badS3O.ok());
    EXPECT_TRUE(hasError(badS3O.diagnostics));

    TempDir dir("imp_fail_");
    EXPECT_FALSE(importModelFile(dir.file("does_not_exist.obj")).ok());
    const std::string txtPath = dir.file("thing.txt");
    writeText(txtPath, "hello");
    auto unsupported = importModelFile(txtPath);
    EXPECT_FALSE(unsupported.ok());
    EXPECT_TRUE(hasError(unsupported.diagnostics));
    const std::string badGlbPath = dir.file("bad.glb");
    writeText(badGlbPath, "this is not a glb file");
    auto badGlbRes = importModelFile(badGlbPath);
    EXPECT_FALSE(badGlbRes.ok());
    EXPECT_TRUE(hasError(badGlbRes.diagnostics));
}

// ---------------------------------------------------------------------------
// FBX / STL fixtures
// ---------------------------------------------------------------------------

TEST(ImportersTest, ImportsFbxFixtureHierarchyAndGeometry) {
    const std::string path = testDataPath("box.fbx");
    ASSERT_TRUE(fileExists(path)) << "missing fixture " << path;
    auto imported = importModelFile(path);
    ASSERT_TRUE(imported.ok()) << joinDiagnostics(imported.diagnostics);
    const Model& model = *imported;
    EXPECT_EQ(model.name, "box");
    EXPECT_EQ(model.sourceFormat, "fbx");
    const ModelStats stats = computeStats(model);
    EXPECT_EQ(stats.triangles, 12u);
    EXPECT_GE(stats.vertices, 24u);
    EXPECT_GE(model.pieces.size(), 4u);
    EXPECT_FALSE(hasValidationErrors(validateModel(model)))
        << formatValidationIssues(validateModel(model));

    const auto order = preorderPieces(model);
    EXPECT_EQ(order.size(), model.pieces.size());
    EXPECT_EQ(order.front(), kRootPieceId);
    // Names non-empty, hierarchy well-formed, nested depth >= 2 with transforms.
    bool sawNestedMesh = false;
    bool sawDeepMesh = false;
    bool sawNonZeroOffset = false;
    for (PieceId id : order) {
        const Piece* p = model.findPiece(id);
        ASSERT_NE(p, nullptr);
        EXPECT_FALSE(p->name.empty());
        EXPECT_NE(p->id, kInvalidPiece);
        if (p->id != kRootPieceId) {
            EXPECT_NE(model.findPiece(p->parent), nullptr);
        }
        if (p->mesh.triangleCount() > 0) {
            sawNestedMesh = true;
            // Mesh piece in box.fbx sits under intermediate geometric nodes.
            int depth = 0;
            PieceId cur = p->id;
            for (int guard = 0; guard < 100 && cur != kInvalidPiece; ++guard) {
                const Piece* cp = model.findPiece(cur);
                if (cp == nullptr) break;
                ++depth;
                if (cur == kRootPieceId) break;
                cur = cp->parent;
            }
            if (depth >= 3) sawDeepMesh = true;
        }
        if (!nearVec3(p->transform.position, Vec3(0), 1e-7f)) sawNonZeroOffset = true;
    }
    EXPECT_TRUE(sawNestedMesh);
    EXPECT_TRUE(sawDeepMesh);
    EXPECT_TRUE(sawNonZeroOffset);
    const BoundingBox bounds = modelBounds(model, true);
    ASSERT_TRUE(bounds.valid);
    const Vec3 size = bounds.size();
    EXPECT_GT(size.x, 0.01f);
    EXPECT_GT(size.y, 0.01f);
    EXPECT_GT(size.z, 0.01f);
    EXPECT_LT(size.x, 1000.0f);

    // Importing FBX binary from memory also works.
    const std::vector<uint8_t> bytes = readBytes(path);
    ASSERT_FALSE(bytes.empty());
    auto fromMem = importModelBytes(bytes, "fbx", ImportOptions{}, "box_mem");
    ASSERT_TRUE(fromMem.ok()) << joinDiagnostics(fromMem.diagnostics);
    EXPECT_EQ(computeStats(*fromMem).triangles, 12u);
    EXPECT_EQ(fromMem->name, "box_mem");
    EXPECT_FALSE(hasValidationErrors(validateModel(*fromMem)));
    expectBoundsNear(modelBounds(*fromMem, true), bounds.min, bounds.max, 1e-2f);
}

TEST(ImportersTest, ImportsStlAsciiAndBinaryWithEqualGeometry) {
    struct StlCase {
        std::string path;
        std::string name;
    };
    const StlCase cases[] = {
        {testDataPath("Spider_ascii.stl"), "Spider_ascii"},
        {testDataPath("Spider_binary.stl"), "Spider_binary"},
    };
    Model models[2];
    for (int i = 0; i < 2; ++i) {
        ASSERT_TRUE(fileExists(cases[i].path)) << "missing fixture " << cases[i].path;
        auto imported = importModelFile(cases[i].path);
        ASSERT_TRUE(imported.ok()) << joinDiagnostics(imported.diagnostics);
        models[i] = *imported;
        EXPECT_EQ(models[i].sourceFormat, "stl");
        EXPECT_EQ(models[i].name, cases[i].name);
        EXPECT_EQ(models[i].pieces.size(), 1u); // STL merges everything into root
        EXPECT_EQ(computeStats(models[i]).triangles, 1368u);
        EXPECT_FALSE(hasValidationErrors(validateModel(models[i])))
            << formatValidationIssues(validateModel(models[i]));
        // Warnings about STL material/UV handling.
        EXPECT_TRUE(hasWarning(imported.diagnostics)) << joinDiagnostics(imported.diagnostics);
        EXPECT_TRUE(hasDiagContainingAny(imported.diagnostics, Severity::Warning,
                                         {"STL", "texture coordinates", "UV", "material"}))
            << joinDiagnostics(imported.diagnostics);
        // No texture coordinates in STL -> all UVs are (0, 0).
        for (const Vertex& v : models[i].root().mesh.vertices) {
            EXPECT_TRUE(nearVec2(v.uv, Vec2(0, 0), 1e-6f));
            EXPECT_NEAR(glm::length(v.normal), 1.0f, 1e-2f);
        }
    }
    EXPECT_EQ(computeStats(models[0]).vertices, computeStats(models[1]).vertices);
    EXPECT_EQ(computeStats(models[0]).triangles, computeStats(models[1]).triangles);
    expectBoundsNear(modelBounds(models[0], true), modelBounds(models[1], true).min,
                     modelBounds(models[1], true).max, 1e-3f);
    // Compare centroid and vertex sums as a geometry equality proxy.
    Vec3 sum0(0.0f), sum1(0.0f);
    for (const Vec3& p : allWorldPositions(models[0])) sum0 += p;
    for (const Vec3& p : allWorldPositions(models[1])) sum1 += p;
    EXPECT_VEC3_NEAR(sum0, sum1, 1e-2f);

    // Own tiny ASCII/binary STL with known geometry.
    TempDir dir("imp_stl_");
    const std::string asciiPath = dir.file("tiny_ascii.stl");
    writeText(asciiPath,
              "solid tiny\n"
              "facet normal 0 0 1\n"
              " outer loop\n"
              "  vertex 0 0 0\n"
              "  vertex 1 0 0\n"
              "  vertex 0 2 3\n"
              " endloop\n"
              "endfacet\n"
              "endsolid tiny\n");
    const std::string binaryPath = dir.file("tiny_binary.stl");
    std::vector<uint8_t> bin(80, 0);
    appendU32(bin, 1); // triangle count
    for (float v : {0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 2.0f, 3.0f}) {
        appendF32(bin, v);
    }
    bin.push_back(0);
    bin.push_back(0); // attribute byte count
    writeBytes(binaryPath, bin);

    auto ascii = importModelFile(asciiPath);
    auto binary = importModelFile(binaryPath);
    ASSERT_TRUE(ascii.ok()) << joinDiagnostics(ascii.diagnostics);
    ASSERT_TRUE(binary.ok()) << joinDiagnostics(binary.diagnostics);
    for (const Model* m : {&*ascii, &*binary}) {
        EXPECT_EQ(computeStats(*m).triangles, 1u);
        expectBoundsNear(modelBounds(*m, true), Vec3(-0.5f, -1.0f, -1.5f),
                         Vec3(0.5f, 1.0f, 1.5f), 1e-3f);
        EXPECT_FALSE(hasValidationErrors(validateModel(*m)));
    }
    expectBoundsNear(modelBounds(*ascii, true), modelBounds(*binary, true).min,
                     modelBounds(*binary, true).max, 1e-4f);
}

// ---------------------------------------------------------------------------
// glTF / GLB / DAE / S3O dispatch
// ---------------------------------------------------------------------------

TEST(ImportersTest, ImportsGltfGlbAndDae) {
    TempDir dir("imp_scene_");
    const std::vector<uint8_t> bin = makeGltfBuffer();
    const std::vector<uint8_t> png = makePngBytes(solidTexture(2, 2, 20, 200, 40));
    ASSERT_EQ(bin.size(), 102u);
    ASSERT_FALSE(png.empty());

    const std::string gltfPath = dir.file("scene.gltf");
    const std::string gltfText = makeGltfText(bin, png);
    ASSERT_TRUE(writeText(gltfPath, gltfText));
    const std::string glbPath = dir.file("scene.glb");
    const std::vector<uint8_t> glbBytes = makeGlbBytes(bin, png);
    ASSERT_TRUE(writeBytes(glbPath, glbBytes));

    for (int variant = 0; variant < 2; ++variant) {
        const bool isGlb = variant == 1;
        const std::string& path = isGlb ? glbPath : gltfPath;
        const std::string formatLabel = isGlb ? "glb" : "gltf";
        SCOPED_TRACE(formatLabel);
        auto imported = importModelFile(path);
        ASSERT_TRUE(imported.ok()) << joinDiagnostics(imported.diagnostics);
        const Model& model = *imported;
        EXPECT_EQ(model.sourceFormat, formatLabel);
        EXPECT_EQ(computeStats(model).triangles, 1u);
        expectBoundsNear(modelBounds(model, true), Vec3(-0.5f, -0.5f, 0.0f),
                         Vec3(0.5f, 0.5f, 0.0f), 1e-3f);
        EXPECT_FALSE(hasValidationErrors(validateModel(model)))
            << formatValidationIssues(validateModel(model));
        ASSERT_FALSE(model.materials.empty());
        EXPECT_FALSE(model.materials[0].name.empty());
        // Embedded texture loaded from data URI / BIN bufferView.
        ASSERT_EQ(model.textures.size(), 1u);
        EXPECT_EQ(model.textures[0].width, 2u);
        EXPECT_EQ(model.textures[0].height, 2u);
        EXPECT_NE(findTexture(model, model.materials[0].colorTexture), nullptr);
        auto decoded = decodeTexture(model.textures[0].data, model.textures[0].name);
        ASSERT_TRUE(decoded.ok());

        // Memory import via format hint.
        const std::vector<uint8_t> bytes =
            isGlb ? glbBytes : std::vector<uint8_t>(gltfText.begin(), gltfText.end());
        auto fromMem = importModelBytes(bytes, formatLabel, ImportOptions{}, "scene_mem");
        ASSERT_TRUE(fromMem.ok()) << joinDiagnostics(fromMem.diagnostics);
        EXPECT_EQ(fromMem->sourceFormat, formatLabel);
        EXPECT_EQ(computeStats(*fromMem).triangles, 1u);
        EXPECT_FALSE(hasValidationErrors(validateModel(*fromMem)));
    }

    // DAE (Collada) import.
    const std::string daePath = dir.file("scene.dae");
    ASSERT_TRUE(writeText(daePath, makeDaeText()));
    auto dae = importModelFile(daePath);
    ASSERT_TRUE(dae.ok()) << joinDiagnostics(dae.diagnostics);
    EXPECT_EQ(dae->sourceFormat, "dae");
    EXPECT_EQ(computeStats(*dae).triangles, 1u);
    expectBoundsNear(modelBounds(*dae, true), Vec3(-1.0f, -1.5f, 0.0f),
                     Vec3(1.0f, 1.5f, 0.0f), 1e-3f);
    EXPECT_FALSE(hasValidationErrors(validateModel(*dae)))
        << formatValidationIssues(validateModel(*dae));
    const std::string daeText = makeDaeText();
    auto daeMem =
        importModelBytes(std::vector<uint8_t>(daeText.begin(), daeText.end()), "dae");
    ASSERT_TRUE(daeMem.ok()) << joinDiagnostics(daeMem.diagnostics);
    EXPECT_EQ(computeStats(*daeMem).triangles, 1u);
    // From-memory DAE/OBJ warns about unresolvable external references.
    EXPECT_TRUE(hasWarning(daeMem.diagnostics)) << joinDiagnostics(daeMem.diagnostics);
}

TEST(ImportersTest, DispatchesS3OFilesAndAppliesOptions) {
    TempDir dir("imp_s3o_");
    Model source = makeDefaultModelWithCube("s3o_source");
    source.texture1 = "textures/body.png";
    source.materials[0].colorTexture = source.texture1;
    const std::string s3oPath = dir.file("crate.s3o");
    auto exported = s3o::exportFile(source, s3oPath);
    ASSERT_TRUE(exported.ok()) << joinDiagnostics(exported.diagnostics);

    auto imported = importModelFile(s3oPath);
    ASSERT_TRUE(imported.ok()) << joinDiagnostics(imported.diagnostics);
    EXPECT_EQ(imported->name, "crate");
    EXPECT_EQ(imported->sourceFormat, "s3o");
    EXPECT_EQ(computeStats(*imported).triangles, 12u);
    expectBoundsNear(modelBounds(*imported, true), Vec3(-0.5f), Vec3(0.5f), 1e-3f);
    EXPECT_FALSE(hasValidationErrors(validateModel(*imported)))
        << formatValidationIssues(validateModel(*imported));
    // Missing texture file referenced by the S3O should warn, not fail.
    EXPECT_TRUE(hasWarning(imported.diagnostics)) << joinDiagnostics(imported.diagnostics);

    // Resolve an existing texture next to the S3O file.
    const std::string texPath = dir.file("textures/body.png");
    const std::vector<uint8_t> png = makePngBytes(solidTexture(2, 2, 90, 120, 200));
    ASSERT_TRUE(writeBytes(texPath, png));
    auto withTex = importModelFile(s3oPath);
    ASSERT_TRUE(withTex.ok()) << joinDiagnostics(withTex.diagnostics);
    ASSERT_EQ(withTex->textures.size(), 1u);
    EXPECT_EQ(withTex->textures[0].data, png);
    EXPECT_NE(findTexture(*withTex, withTex->texture1), nullptr);

    // Import options apply to S3O root conversion.
    ImportOptions scaleOpts;
    scaleOpts.scale = 2.0f;
    auto scaled = importModelFile(s3oPath, scaleOpts);
    ASSERT_TRUE(scaled.ok()) << joinDiagnostics(scaled.diagnostics);
    expectBoundsNear(modelBounds(*scaled, true), Vec3(-1.0f), Vec3(1.0f), 1e-3f);

    // Memory dispatch.
    const std::vector<uint8_t> bytes = readBytes(s3oPath);
    auto fromMem = importModelBytes(bytes, "s3o", ImportOptions{}, "crate_mem");
    ASSERT_TRUE(fromMem.ok()) << joinDiagnostics(fromMem.diagnostics);
    EXPECT_EQ(fromMem->name, "crate_mem");
    EXPECT_EQ(fromMem->sourceFormat, "s3o");
    EXPECT_EQ(computeStats(*fromMem).triangles, 12u);
    EXPECT_TRUE(hasWarning(fromMem.diagnostics)); // texture not resolvable from memory
}

// ---------------------------------------------------------------------------
// ImportOptions
// ---------------------------------------------------------------------------

TEST(ImportersTest, ScaleUnitAndAxisConversionsMapKnownPoints) {
    TempDir dir("imp_opts_");
    const std::string objPath =
        writeTriangleObj(dir, "tri", Vec3(1, 2, 3), Vec3(2, 2, 3), Vec3(1, 3, 3));
    const Vec3 baseMin(1, 2, 3);
    const Vec3 baseMax(2, 3, 3);

    const auto keepOriginal = [](ImportOptions options) {
        options.centering = ImportCentering::KeepOriginalCoordinates;
        return options;
    };
    auto run = [&](const ImportOptions& options) {
        auto res = importModelFile(objPath, options);
        EXPECT_TRUE(res.ok()) << joinDiagnostics(res.diagnostics);
        if (!res.ok()) return Model{};
        EXPECT_FALSE(hasValidationErrors(validateModel(*res)))
            << formatValidationIssues(validateModel(*res));
        return *res;
    };

    Model base = run(keepOriginal(ImportOptions{}));
    expectBoundsNear(modelBounds(base, true), baseMin, baseMax, 1e-4f);

    ImportOptions scaledOpts = keepOriginal(ImportOptions{});
    scaledOpts.scale = 2.5f;
    expectBoundsNear(modelBounds(run(scaledOpts), true), baseMin * 2.5f, baseMax * 2.5f, 1e-3f);

    ImportOptions cm = keepOriginal(ImportOptions{});
    cm.unit = ImportOptions::LengthUnit::Centimeters;
    expectBoundsNear(modelBounds(run(cm), true), baseMin * 0.01f, baseMax * 0.01f, 1e-4f);
    ImportOptions mm = keepOriginal(ImportOptions{});
    mm.unit = ImportOptions::LengthUnit::Millimeters;
    expectBoundsNear(modelBounds(run(mm), true), baseMin * 0.001f, baseMax * 0.001f, 1e-4f);
    ImportOptions inches = keepOriginal(ImportOptions{});
    inches.unit = ImportOptions::LengthUnit::Inches;
    expectBoundsNear(modelBounds(run(inches), true), baseMin * 0.0254f, baseMax * 0.0254f, 1e-4f);

    // Z-up to Y-up: (x, y, z) -> (x, z, -y).
    ImportOptions zToY = keepOriginal(ImportOptions{});
    zToY.axisConversion = ImportOptions::AxisConversion::ZUpToYUp;
    expectBoundsNear(modelBounds(run(zToY), true), Vec3(1, 3, -3), Vec3(2, 3, -2), 1e-3f);
    // Y-up to Z-up: (x, y, z) -> (x, -z, y).
    ImportOptions yToZ = keepOriginal(ImportOptions{});
    yToZ.axisConversion = ImportOptions::AxisConversion::YUpToZUp;
    expectBoundsNear(modelBounds(run(yToZ), true), Vec3(1, -3, 2), Vec3(2, -3, 3), 1e-3f);

    ImportOptions invX = keepOriginal(ImportOptions{});
    invX.invertX = true;
    expectBoundsNear(modelBounds(run(invX), true), Vec3(-2, 2, 3), Vec3(-1, 3, 3), 1e-3f);
    ImportOptions invY = keepOriginal(ImportOptions{});
    invY.invertY = true;
    expectBoundsNear(modelBounds(run(invY), true), Vec3(1, -3, 3), Vec3(2, -2, 3), 1e-3f);
    ImportOptions invZ = keepOriginal(ImportOptions{});
    invZ.invertZ = true;
    expectBoundsNear(modelBounds(run(invZ), true), Vec3(1, 2, -3), Vec3(2, 3, -3), 1e-3f);

    // Combined scale * axis conversion: (x,z,-y) * 2.
    ImportOptions combined = keepOriginal(ImportOptions{});
    combined.scale = 2.0f;
    combined.axisConversion = ImportOptions::AxisConversion::ZUpToYUp;
    expectBoundsNear(modelBounds(run(combined), true), Vec3(2, 6, -6), Vec3(4, 6, -4), 1e-3f);

    // Invalid scale values fail cleanly.
    ImportOptions zeroScale = keepOriginal(ImportOptions{});
    zeroScale.scale = 0.0f;
    auto zeroRes = importModelFile(objPath, zeroScale);
    EXPECT_FALSE(zeroRes.ok());
    EXPECT_TRUE(hasError(zeroRes.diagnostics));
    ImportOptions nanScale = keepOriginal(ImportOptions{});
    nanScale.scale = std::numeric_limits<float>::quiet_NaN();
    auto nanRes = importModelFile(objPath, nanScale);
    EXPECT_FALSE(nanRes.ok());
    EXPECT_TRUE(hasError(nanRes.diagnostics));
}

TEST(ImportersTest, InvertAxisProducesValidExportWinding) {
    TempDir dir("imp_invert_");
    const std::string objPath =
        writeTriangleObj(dir, "tri", Vec3(1, 2, 3), Vec3(2, 2, 3), Vec3(1, 3, 3));
    ImportOptions options;
    options.centering = ImportCentering::KeepOriginalCoordinates;
    options.invertX = true;
    std::vector<Diagnostic> diags;
    auto imported = importModelFile(objPath, options);
    ASSERT_TRUE(imported.ok()) << joinDiagnostics(imported.diagnostics);
    EXPECT_TRUE(hasWarning(imported.diagnostics)) << joinDiagnostics(imported.diagnostics);

    auto exported = s3o::exportModel(*imported, &diags);
    ASSERT_TRUE(exported.ok()) << joinDiagnostics(diags);
    auto parsed = s3o::parse(*exported);
    ASSERT_TRUE(parsed.ok()) << joinDiagnostics(parsed.diagnostics);

    int checkedTriangles = 0;
    std::vector<const s3o::S3OPiece*> stack{&parsed->root};
    while (!stack.empty()) {
        const s3o::S3OPiece* piece = stack.back();
        stack.pop_back();
        for (size_t t = 0; t + 2 < piece->indices.size(); t += 3) {
            const int32_t ia = piece->indices[t];
            const int32_t ib = piece->indices[t + 1];
            const int32_t ic = piece->indices[t + 2];
            ASSERT_GE(ia, 0);
            ASSERT_GE(ib, 0);
            ASSERT_GE(ic, 0);
            ASSERT_LT(static_cast<size_t>(ia), piece->vertices.size());
            ASSERT_LT(static_cast<size_t>(ib), piece->vertices.size());
            ASSERT_LT(static_cast<size_t>(ic), piece->vertices.size());
            const Vec3& a = piece->vertices[static_cast<size_t>(ia)].position;
            const Vec3& b = piece->vertices[static_cast<size_t>(ib)].position;
            const Vec3& c = piece->vertices[static_cast<size_t>(ic)].position;
            const Vec3 geom = glm::cross(b - a, c - a);
            ASSERT_GT(glm::length(geom), 1e-8f);
            const Vec3 avgNormal =
                piece->vertices[static_cast<size_t>(ia)].normal +
                piece->vertices[static_cast<size_t>(ib)].normal +
                piece->vertices[static_cast<size_t>(ic)].normal;
            EXPECT_GT(glm::dot(glm::normalize(geom), glm::normalize(avgNormal)), 0.9f);
            ++checkedTriangles;
        }
        for (auto it = piece->children.rbegin(); it != piece->children.rend(); ++it) {
            stack.push_back(&*it);
        }
    }
    EXPECT_GT(checkedTriangles, 0);

    // Mirrored geometry has negative X bounds as requested.
    expectBoundsNear(modelBounds(*imported, true), Vec3(-2, 2, 3), Vec3(-1, 3, 3), 1e-3f);
}

TEST(ImportersTest, TriangulateFalseRejectsQuads) {
    TempDir dir("imp_quads_");
    const std::string objPath = dir.file("quad.obj");
    writeText(objPath,
              "o quad\n"
              "v 0 0 0\n"
              "v 1 0 0\n"
              "v 1 1 0\n"
              "v 0 1 0\n"
              "vt 0 0\n"
              "vt 1 0\n"
              "vt 1 1\n"
              "vt 0 1\n"
              "f 1/1 2/2 3/3 4/4\n");

    auto triangulated = importModelFile(objPath);
    ASSERT_TRUE(triangulated.ok()) << joinDiagnostics(triangulated.diagnostics);
    EXPECT_EQ(computeStats(*triangulated).triangles, 2u);
    EXPECT_FALSE(hasValidationErrors(validateModel(*triangulated)));

    ImportOptions noTri;
    noTri.triangulate = false;
    auto rejected = importModelFile(objPath, noTri);
    EXPECT_FALSE(rejected.ok());
    EXPECT_TRUE(hasError(rejected.diagnostics));
    EXPECT_TRUE(hasDiagContainingAny(rejected.diagnostics, Severity::Error,
                                     {"triangulat", "Triangulat", "quad", "polygon", "face"}))
        << joinDiagnostics(rejected.diagnostics);

    const std::string text = readText(objPath);
    auto memRejected =
        importModelBytes(std::vector<uint8_t>(text.begin(), text.end()), "obj", noTri);
    EXPECT_FALSE(memRejected.ok());
    EXPECT_TRUE(hasError(memRejected.diagnostics));
}

TEST(ImportersTest, RecomputeNormalsWeldAndMergePieces) {
    TempDir dir("imp_post_");

    // Recompute normals: triangle in XZ plane with deliberately wrong normals.
    const std::string normalsObj = dir.file("wrong_normals.obj");
    writeText(normalsObj,
              "o nrm\n"
              "v 0 0 0\n"
              "v 1 0 0\n"
              "v 0 0 1\n"
              "vt 0 0\n"
              "vt 1 0\n"
              "vt 0 1\n"
              "vn 0 0 1\n"
              "f 1/1/1 2/2/1 3/3/1\n");
    auto withWrongNormals = importModelFile(normalsObj);
    ASSERT_TRUE(withWrongNormals.ok()) << joinDiagnostics(withWrongNormals.diagnostics);
    {
        bool foundWrong = false;
        for (const Piece& p : withWrongNormals->pieces) {
            for (const Vertex& v : p.mesh.vertices) {
                if (std::fabs(v.normal.z) > 0.99f) foundWrong = true;
            }
        }
        EXPECT_TRUE(foundWrong);
    }
    ImportOptions recompute;
    recompute.recomputeNormals = true;
    auto withRecomputed = importModelFile(normalsObj, recompute);
    ASSERT_TRUE(withRecomputed.ok()) << joinDiagnostics(withRecomputed.diagnostics);
    int vertexCount = 0;
    for (const Piece& p : withRecomputed->pieces) {
        for (const Vertex& v : p.mesh.vertices) {
            EXPECT_GT(std::fabs(v.normal.y), 0.99f) << "normal=(" << v.normal.x << ","
                                                      << v.normal.y << "," << v.normal.z << ")";
            EXPECT_NEAR(glm::length(v.normal), 1.0f, 1e-4f);
            ++vertexCount;
        }
    }
    EXPECT_GT(vertexCount, 0);

    // Weld vertices: two triangles with duplicate positions/normals/UVs.
    const std::string dupObj = dir.file("dup.obj");
    writeText(dupObj,
              "o dup\n"
              "v 0 0 0\n"
              "v 1 0 0\n"
              "v 0 1 0\n"
              "v 0 0 0\n"
              "v 1 0 0\n"
              "v 1 1 0\n"
              "vt 0 0\n"
              "vt 1 0\n"
              "vt 0 1\n"
              "vt 1 1\n"
              "vn 0 0 1\n"
              "f 1/1/1 2/2/1 3/3/1\n"
              "f 4/1/1 5/2/1 6/4/1\n");
    auto unwelded = importModelFile(dupObj);
    ASSERT_TRUE(unwelded.ok()) << joinDiagnostics(unwelded.diagnostics);
    EXPECT_EQ(computeStats(*unwelded).triangles, 2u);
    EXPECT_EQ(computeStats(*unwelded).vertices, 6u);
    ImportOptions weld;
    weld.weldVertices = true;
    auto welded = importModelFile(dupObj, weld);
    ASSERT_TRUE(welded.ok()) << joinDiagnostics(welded.diagnostics);
    EXPECT_EQ(computeStats(*welded).triangles, 2u);
    EXPECT_EQ(computeStats(*welded).vertices, 4u);
    EXPECT_FALSE(hasValidationErrors(validateModel(*welded)));
    for (const Piece& p : welded->pieces) {
        for (uint32_t idx : p.mesh.indices) EXPECT_LT(idx, p.mesh.vertices.size());
    }
    EXPECT_TRUE(hasDiagContaining(welded.diagnostics, Severity::Info, "weld") ||
                hasDiagContaining(welded.diagnostics, Severity::Info, "Welding") ||
                hasDiagContaining(welded.diagnostics, Severity::Info, "merged"))
        << joinDiagnostics(welded.diagnostics);

    // mergePieces flattens multi-object hierarchy; default preserves it.
    const std::string twoObj = writeTwoObjectObj(dir, "two");
    auto preserved = importModelFile(twoObj);
    ASSERT_TRUE(preserved.ok()) << joinDiagnostics(preserved.diagnostics);
    EXPECT_GE(preserved->pieces.size(), 3u);
    EXPECT_EQ(computeStats(*preserved).triangles, 2u);
    ImportOptions merge;
    merge.mergePieces = true;
    auto merged = importModelFile(twoObj, merge);
    ASSERT_TRUE(merged.ok()) << joinDiagnostics(merged.diagnostics);
    EXPECT_EQ(merged->pieces.size(), 1u);
    EXPECT_EQ(computeStats(*merged).triangles, 2u);
    EXPECT_FALSE(hasValidationErrors(validateModel(*merged)));
    expectBoundsNear(modelBounds(*merged, true), Vec3(-1.5f, -0.5f, 0.0f),
                     Vec3(1.5f, 0.5f, 0.0f), 1e-3f);
    EXPECT_TRUE(hasWarning(merged.diagnostics));
    EXPECT_TRUE(hasDiagContainingAny(merged.diagnostics, Severity::Warning,
                                     {"flatten", "Flatten", "Hierarchy", "merged"}))
        << joinDiagnostics(merged.diagnostics);
}

// ---------------------------------------------------------------------------
// Import centering
// ---------------------------------------------------------------------------

TEST(ImportersTest, EffectiveImportCenteringDefaultsAndOverrides) {
    ImportOptions defaults;
    EXPECT_EQ(effectiveImportCentering(defaults, "s3o"), ImportCentering::KeepOriginalCoordinates);
    EXPECT_EQ(effectiveImportCentering(defaults, "S3O"), ImportCentering::KeepOriginalCoordinates);
    for (const char* format : {"obj", "fbx", "stl", "gltf", "glb", "dae", ".obj", "unknown"}) {
        EXPECT_EQ(effectiveImportCentering(defaults, format), ImportCentering::CenterToOrigin)
            << format;
    }

    ImportOptions explicitCenter;
    explicitCenter.centering = ImportCentering::CenterToOrigin;
    EXPECT_EQ(effectiveImportCentering(explicitCenter, "s3o"), ImportCentering::CenterToOrigin);

    ImportOptions explicitGround;
    explicitGround.centering = ImportCentering::BottomCenterToOrigin;
    EXPECT_EQ(effectiveImportCentering(explicitGround, "s3o"),
              ImportCentering::BottomCenterToOrigin);

    ImportOptions explicitKeep;
    explicitKeep.centering = ImportCentering::KeepOriginalCoordinates;
    EXPECT_EQ(effectiveImportCentering(explicitKeep, "obj"),
              ImportCentering::KeepOriginalCoordinates);
    EXPECT_EQ(effectiveImportCentering(explicitKeep, "fbx"),
              ImportCentering::KeepOriginalCoordinates);
}

TEST(ImportersTest, ThirdPartyFormatsCenterByDefaultAndSupportAllModes) {
    TempDir dir("imp_center_");

    const Vec3 offsetMin(10.0f, 20.0f, 30.0f);
    const Vec3 offsetMax(12.0f, 23.0f, 34.0f);
    const Vec3 offsetCenter = (offsetMin + offsetMax) * 0.5f;
    const Vec3 centeredMin = offsetMin - offsetCenter;
    const Vec3 centeredMax = offsetMax - offsetCenter;
    ImportOptions keep;
    keep.centering = ImportCentering::KeepOriginalCoordinates;

    // OBJ: default centers bounds at origin; explicit keep preserves coordinates.
    const std::string objPath = writeTriangleObj(dir, "offset",
                                                Vec3(10, 20, 30), Vec3(12, 20, 34),
                                                Vec3(10, 23, 32));
    auto objDefault = importModelFile(objPath);
    ASSERT_TRUE(objDefault.ok()) << joinDiagnostics(objDefault.diagnostics);
    expectBoundsNear(modelBounds(*objDefault, true), centeredMin, centeredMax, 1e-3f);

    auto objKeep = importModelFile(objPath, keep);
    ASSERT_TRUE(objKeep.ok()) << joinDiagnostics(objKeep.diagnostics);
    expectBoundsNear(modelBounds(*objKeep, true), offsetMin, offsetMax, 1e-3f);

    const std::string objText = readText(objPath);
    auto objMemory = importModelBytes(std::vector<uint8_t>(objText.begin(), objText.end()), "obj");
    ASSERT_TRUE(objMemory.ok()) << joinDiagnostics(objMemory.diagnostics);
    expectBoundsNear(modelBounds(*objMemory, true), centeredMin, centeredMax, 1e-3f);

    ImportOptions ground;
    ground.centering = ImportCentering::BottomCenterToOrigin;
    auto objGround = importModelFile(objPath, ground);
    ASSERT_TRUE(objGround.ok()) << joinDiagnostics(objGround.diagnostics);
    expectBoundsNear(modelBounds(*objGround, true), Vec3(-1.0f, 0.0f, -2.0f),
                     Vec3(1.0f, 3.0f, 2.0f), 1e-3f);

    // STL: default centers, explicit keep preserves original coordinates.
    const std::string stlPath = dir.file("offset.stl");
    ASSERT_TRUE(writeText(stlPath,
                          "solid offset\n"
                          "facet normal 0 0 1\n"
                          " outer loop\n"
                          "  vertex 10 20 30\n"
                          "  vertex 12 20 34\n"
                          "  vertex 10 23 32\n"
                          " endloop\n"
                          "endfacet\n"
                          "endsolid offset\n"));
    auto stlDefault = importModelFile(stlPath);
    ASSERT_TRUE(stlDefault.ok()) << joinDiagnostics(stlDefault.diagnostics);
    expectBoundsNear(modelBounds(*stlDefault, true), centeredMin, centeredMax, 1e-3f);
    auto stlKeep = importModelFile(stlPath, keep);
    ASSERT_TRUE(stlKeep.ok()) << joinDiagnostics(stlKeep.diagnostics);
    expectBoundsNear(modelBounds(*stlKeep, true), offsetMin, offsetMax, 1e-3f);

    // DAE: default centers the known triangle bounds.
    const std::string daePath = dir.file("offset.dae");
    ASSERT_TRUE(writeText(daePath, makeDaeText()));
    auto daeDefault = importModelFile(daePath);
    ASSERT_TRUE(daeDefault.ok()) << joinDiagnostics(daeDefault.diagnostics);
    expectBoundsNear(modelBounds(*daeDefault, true), Vec3(-1.0f, -1.5f, 0.0f),
                     Vec3(1.0f, 1.5f, 0.0f), 1e-3f);

    // glTF / GLB: default centers the known triangle bounds.
    const std::vector<uint8_t> bin = makeGltfBuffer();
    const std::vector<uint8_t> png = makePngBytes(solidTexture(2, 2, 10, 20, 30));
    const std::string gltfPath = dir.file("offset.gltf");
    const std::string glbPath = dir.file("offset.glb");
    ASSERT_TRUE(writeText(gltfPath, makeGltfText(bin, png)));
    ASSERT_TRUE(writeBytes(glbPath, makeGlbBytes(bin, png)));
    for (const std::string& path : {gltfPath, glbPath}) {
        auto imported = importModelFile(path);
        ASSERT_TRUE(imported.ok()) << path << ": " << joinDiagnostics(imported.diagnostics);
        expectBoundsNear(modelBounds(*imported, true), Vec3(-0.5f, -0.5f, 0.0f),
                         Vec3(0.5f, 0.5f, 0.0f), 1e-3f);
    }

    // FBX: default centers while preserving bounds size, hierarchy and pivots.
    const std::string fbxPath = testDataPath("box.fbx");
    ASSERT_TRUE(fileExists(fbxPath)) << "missing fixture " << fbxPath;
    auto fbxKeep = importModelFile(fbxPath, keep);
    ASSERT_TRUE(fbxKeep.ok()) << joinDiagnostics(fbxKeep.diagnostics);
    auto fbxDefault = importModelFile(fbxPath);
    ASSERT_TRUE(fbxDefault.ok()) << joinDiagnostics(fbxDefault.diagnostics);
    const BoundingBox fbxKeepBounds = modelBounds(*fbxKeep, true);
    const BoundingBox fbxDefaultBounds = modelBounds(*fbxDefault, true);
    ASSERT_TRUE(fbxKeepBounds.valid);
    ASSERT_TRUE(fbxDefaultBounds.valid);
    EXPECT_VEC3_NEAR(fbxDefaultBounds.center(), Vec3(0.0f), 1e-3f);
    EXPECT_VEC3_NEAR(fbxDefaultBounds.size(), fbxKeepBounds.size(), 1e-3f);
    const Vec3 fbxDelta = -fbxKeepBounds.center();
    EXPECT_VEC3_NEAR(fbxDefaultBounds.min, fbxKeepBounds.min + fbxDelta, 1e-3f);
    EXPECT_VEC3_NEAR(fbxDefaultBounds.max, fbxKeepBounds.max + fbxDelta, 1e-3f);

    const std::vector<PieceId> fbxKeepOrder = preorderPieces(*fbxKeep);
    const std::vector<PieceId> fbxDefaultOrder = preorderPieces(*fbxDefault);
    ASSERT_EQ(fbxDefaultOrder.size(), fbxKeepOrder.size());
    expectSameHierarchyStructure(*fbxKeep, fbxKeepOrder, *fbxDefault, fbxDefaultOrder);
    for (size_t i = 0; i < fbxKeepOrder.size(); ++i) {
        const Vec3 keepPivot = worldPivot(*fbxKeep, fbxKeepOrder[i]);
        const Vec3 defaultPivot = worldPivot(*fbxDefault, fbxDefaultOrder[i]);
        EXPECT_VEC3_NEAR(defaultPivot - keepPivot, fbxDelta, 1e-3f) << "piece " << i;
    }

    ImportOptions fbxGround;
    fbxGround.centering = ImportCentering::BottomCenterToOrigin;
    auto fbxOnGround = importModelFile(fbxPath, fbxGround);
    ASSERT_TRUE(fbxOnGround.ok()) << joinDiagnostics(fbxOnGround.diagnostics);
    const BoundingBox fbxGroundBounds = modelBounds(*fbxOnGround, true);
    ASSERT_TRUE(fbxGroundBounds.valid);
    EXPECT_NEAR(fbxGroundBounds.min.y, 0.0f, 1e-3f);
    EXPECT_NEAR(fbxGroundBounds.center().x, 0.0f, 1e-3f);
    EXPECT_NEAR(fbxGroundBounds.center().z, 0.0f, 1e-3f);
    EXPECT_VEC3_NEAR(fbxGroundBounds.size(), fbxKeepBounds.size(), 1e-3f);
}

TEST(ImportersTest, S3ODefaultPreservesCoordinatesHeaderAndPivots) {
    TempDir dir("imp_s3o_center_");
    Model source = Model::makeDefault("shifted_unit");
    source.texture1 = "textures/body.png";
    source.materials[0].colorTexture = source.texture1;
    source.root().name = "root";
    source.root().mesh = makeTriangleMesh();
    source.root().transform.position = Vec3(5.0f, 2.0f, -3.0f);

    Transform childTransform;
    childTransform.position = Vec3(1.0f, 4.0f, -2.0f);
    const PieceId childId = addTestPiece(source, kRootPieceId, "child", makeTriangleMesh(),
                                          childTransform, 0);
    Transform grandchildTransform;
    grandchildTransform.position = Vec3(-2.0f, 1.0f, 0.5f);
    addTestPiece(source, childId, "grandchild", makeQuadMesh(1.25f, 0.75f),
                 grandchildTransform, 0);

    const BoundingBox sourceBounds = modelBounds(source, true);
    ASSERT_TRUE(sourceBounds.valid);
    const std::string s3oPath = dir.file("shifted.s3o");
    auto exported = s3o::exportFile(source, s3oPath);
    ASSERT_TRUE(exported.ok()) << joinDiagnostics(exported.diagnostics);
    auto parsed = s3o::readFile(s3oPath);
    ASSERT_TRUE(parsed.ok()) << joinDiagnostics(parsed.diagnostics);

    // Default S3O import keeps coordinates, header metadata and hierarchy/pivots.
    auto imported = importModelFile(s3oPath);
    ASSERT_TRUE(imported.ok()) << joinDiagnostics(imported.diagnostics);
    expectBoundsNear(modelBounds(*imported, true), sourceBounds.min, sourceBounds.max, 1e-3f);
    EXPECT_FALSE(imported->s3o.autoFit);
    EXPECT_NEAR(imported->s3o.radius, parsed->radius, 1e-5f);
    EXPECT_NEAR(imported->s3o.height, parsed->height, 1e-5f);
    EXPECT_VEC3_NEAR(imported->s3o.mid, parsed->mid, 1e-5f);
    EXPECT_EQ(imported->texture1, source.texture1);
    EXPECT_EQ(imported->sourceFormat, "s3o");

    const std::vector<PieceId> keepOrder = preorderPieces(*imported);
    ASSERT_EQ(keepOrder.size(), 3u);
    const Piece* rootPiece = imported->findPiece(keepOrder[0]);
    const Piece* childPiece = imported->findPiece(keepOrder[1]);
    const Piece* grandchildPiece = imported->findPiece(keepOrder[2]);
    ASSERT_NE(rootPiece, nullptr);
    ASSERT_NE(childPiece, nullptr);
    ASSERT_NE(grandchildPiece, nullptr);
    EXPECT_EQ(rootPiece->name, "root");
    EXPECT_EQ(childPiece->name, "child");
    EXPECT_EQ(grandchildPiece->name, "grandchild");
    EXPECT_EQ(childPiece->parent, rootPiece->id);
    EXPECT_EQ(grandchildPiece->parent, childPiece->id);
    EXPECT_VEC3_NEAR(rootPiece->transform.position, Vec3(5.0f, 2.0f, -3.0f), 1e-4f);
    EXPECT_VEC3_NEAR(childPiece->transform.position, Vec3(1.0f, 4.0f, -2.0f), 1e-4f);
    EXPECT_VEC3_NEAR(grandchildPiece->transform.position, Vec3(-2.0f, 1.0f, 0.5f), 1e-4f);

    // Explicit centering preserves hierarchy and individual pivots while shifting
    // every world pivot by the same delta.
    ImportOptions centerOptions;
    centerOptions.centering = ImportCentering::CenterToOrigin;
    auto centered = importModelFile(s3oPath, centerOptions);
    ASSERT_TRUE(centered.ok()) << joinDiagnostics(centered.diagnostics);
    const BoundingBox keepBounds = modelBounds(*imported, true);
    const BoundingBox centeredBounds = modelBounds(*centered, true);
    ASSERT_TRUE(keepBounds.valid);
    ASSERT_TRUE(centeredBounds.valid);
    EXPECT_VEC3_NEAR(centeredBounds.center(), Vec3(0.0f), 1e-3f);
    EXPECT_VEC3_NEAR(centeredBounds.size(), keepBounds.size(), 1e-3f);

    const Vec3 delta = -keepBounds.center();
    const std::vector<PieceId> centeredOrder = preorderPieces(*centered);
    ASSERT_EQ(centeredOrder.size(), keepOrder.size());
    expectSameHierarchyStructure(*imported, keepOrder, *centered, centeredOrder);
    for (size_t i = 0; i < keepOrder.size(); ++i) {
        const Piece* kept = imported->findPiece(keepOrder[i]);
        const Piece* moved = centered->findPiece(centeredOrder[i]);
        ASSERT_NE(kept, nullptr);
        ASSERT_NE(moved, nullptr);
        const Vec3 keepPivot = worldPivot(*imported, keepOrder[i]);
        const Vec3 movedPivot = worldPivot(*centered, centeredOrder[i]);
        EXPECT_VEC3_NEAR(movedPivot - keepPivot, delta, 1e-3f) << "piece " << i;
        EXPECT_TRUE(nearQuat(kept->transform.rotation, moved->transform.rotation, 1e-5f));
        EXPECT_VEC3_NEAR(kept->transform.scale, moved->transform.scale, 1e-5f);
        if (i > 0) {
            EXPECT_VEC3_NEAR(moved->transform.position, kept->transform.position, 1e-4f)
                << "piece " << i;
            EXPECT_VEC3_NEAR(moved->restOriginLocal, kept->restOriginLocal, 1e-4f)
                << "piece " << i;
        }
    }
    ASSERT_EQ(centeredOrder.size(), 3u);
    const Piece* movedChild = centered->findPiece(centeredOrder[1]);
    const Piece* movedGrandchild = centered->findPiece(centeredOrder[2]);
    ASSERT_NE(movedChild, nullptr);
    ASSERT_NE(movedGrandchild, nullptr);
    EXPECT_VEC3_NEAR(movedChild->transform.position, Vec3(1.0f, 4.0f, -2.0f), 1e-4f);
    EXPECT_VEC3_NEAR(movedGrandchild->transform.position, Vec3(-2.0f, 1.0f, 0.5f), 1e-4f);
}

} // namespace
} // namespace rme
