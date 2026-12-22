#include <gtest/gtest.h>

#include "TestUtils.h"

#include "core/Geometry.h"
#include "core/Transform.h"
#include "core/Validation.h"
#include "formats/s3o/S3OFormat.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

namespace rme {
namespace {

using namespace rme::test;

Vertex testVertex(const Vec3& p, const Vec3& n, const Vec2& uv) {
    return makeVertex(p, n, uv);
}

void expectPiecesNear(const s3o::S3OPiece& actual, const s3o::S3OPiece& expected, float eps = 1e-5f) {
    ASSERT_EQ(actual.name, expected.name);
    EXPECT_VEC3_NEAR(actual.offset, expected.offset, eps);
    EXPECT_EQ(static_cast<int>(actual.primitiveType), static_cast<int>(expected.primitiveType));
    ASSERT_EQ(actual.vertices.size(), expected.vertices.size());
    for (size_t i = 0; i < expected.vertices.size(); ++i) {
        EXPECT_VEC3_NEAR(actual.vertices[i].position, expected.vertices[i].position, eps);
        EXPECT_VEC3_NEAR(actual.vertices[i].normal, expected.vertices[i].normal, eps);
        EXPECT_TRUE(nearVec2(actual.vertices[i].uv, expected.vertices[i].uv, eps)) << "vertex " << i;
    }
    EXPECT_EQ(actual.indices, expected.indices);
    ASSERT_EQ(actual.children.size(), expected.children.size());
    for (size_t i = 0; i < expected.children.size(); ++i) {
        expectPiecesNear(actual.children[i], expected.children[i], eps);
    }
}

void expectFilesNear(const s3o::S3OFile& actual, const s3o::S3OFile& expected, float eps = 1e-5f) {
    EXPECT_EQ(actual.version, expected.version);
    EXPECT_NEAR(actual.radius, expected.radius, eps);
    EXPECT_NEAR(actual.height, expected.height, eps);
    EXPECT_VEC3_NEAR(actual.mid, expected.mid, eps);
    EXPECT_EQ(actual.texture1, expected.texture1);
    EXPECT_EQ(actual.texture2, expected.texture2);
    expectPiecesNear(actual.root, expected.root, eps);
}

s3o::S3OFile makeRichFile() {
    s3o::S3OFile file;
    file.version = 0;
    file.radius = 2.75f;
    file.height = 1.5f;
    file.mid = Vec3(0.25f, -0.5f, 1.0f);
    file.texture1 = "unittextures/body.png";
    file.texture2 = "unittextures/glow.png";

    file.root.name = "root";
    file.root.offset = Vec3(0.5f, 0.25f, -0.75f);
    file.root.primitiveType = s3o::PrimitiveType::Triangles;
    file.root.vertices = {
        testVertex({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f}),
        testVertex({1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {1.0f, 0.0f}),
        testVertex({0.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 1.0f}),
    };
    file.root.indices = {0, 1, 2};

    s3o::S3OPiece strip;
    strip.name = "strip_child";
    strip.offset = Vec3(1.0f, -2.0f, 0.5f);
    strip.primitiveType = s3o::PrimitiveType::TriangleStrips;
    strip.vertices = {
        testVertex({0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, {0.0f, 0.0f}),
        testVertex({1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, {0.5f, 0.0f}),
        testVertex({1.0f, 0.0f, 1.0f}, {0.0f, 1.0f, 0.0f}, {0.5f, 1.0f}),
        testVertex({0.0f, 0.0f, 1.0f}, {0.0f, 1.0f, 0.0f}, {0.0f, 1.0f}),
    };
    strip.indices = {0, 1, 2, 3, -1, 0, 2, 3};

    s3o::S3OPiece grandchild;
    grandchild.name = "grandchild";
    grandchild.offset = Vec3(-0.5f, 0.5f, 0.25f);
    grandchild.primitiveType = s3o::PrimitiveType::Quads;
    grandchild.vertices = {
        testVertex({0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, {0.0f, 0.0f}),
        testVertex({1.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, {1.0f, 0.0f}),
        testVertex({1.0f, 1.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, {1.0f, 1.0f}),
        testVertex({0.0f, 1.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, {0.0f, 1.0f}),
    };
    grandchild.indices = {0, 1, 2, 3};
    strip.children.push_back(grandchild);

    s3o::S3OPiece empty;
    empty.name = "empty_quad";
    empty.offset = Vec3(0.0f, 1.0f, 0.0f);
    empty.primitiveType = s3o::PrimitiveType::Quads;

    file.root.children.push_back(strip);
    file.root.children.push_back(empty);
    return file;
}

std::vector<uint8_t> writeOk(const s3o::S3OFile& file) {
    auto written = s3o::write(file);
    EXPECT_TRUE(written.ok()) << joinDiagnostics(written.diagnostics);
    if (!written.ok()) return {};
    return *written;
}

s3o::S3OFile makeSingleTriangleFile() {
    s3o::S3OFile file;
    file.radius = 1.0f;
    file.height = 1.0f;
    file.mid = Vec3(0.0f);
    file.texture1 = "tex1.png";
    file.texture2 = "tex2.png";
    file.root.name = "root";
    file.root.offset = Vec3(0.0f);
    file.root.primitiveType = s3o::PrimitiveType::Triangles;
    file.root.vertices = {
        testVertex({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f}),
        testVertex({1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {1.0f, 0.0f}),
        testVertex({0.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 1.0f}),
    };
    file.root.indices = {0, 1, 2};
    return file;
}

std::vector<uint8_t> makeStripBytes() {
    s3o::S3OFile file;
    file.root.name = "strip";
    file.root.primitiveType = s3o::PrimitiveType::TriangleStrips;
    for (int i = 0; i < 4; ++i) {
        file.root.vertices.push_back(
            testVertex({static_cast<float>(i), 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f},
                       {static_cast<float>(i) * 0.25f, 0.0f}));
    }
    file.root.indices = {0, 1, 2, 3, -1, 0, 2, 3};
    return writeOk(file);
}

std::vector<uint8_t> makeQuadBytes() {
    s3o::S3OFile file;
    file.root.name = "quad";
    file.root.primitiveType = s3o::PrimitiveType::Quads;
    file.root.vertices = {
        testVertex({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f}),
        testVertex({1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {1.0f, 0.0f}),
        testVertex({1.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {1.0f, 1.0f}),
        testVertex({0.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 1.0f}),
    };
    file.root.indices = {0, 1, 2, 3};
    return writeOk(file);
}

void expectRejected(const std::vector<uint8_t>& bytes, const std::string& what) {
    const auto parsed = s3o::parse(bytes);
    EXPECT_FALSE(parsed.ok()) << "expected rejection: " << what;
    EXPECT_TRUE(hasError(parsed.diagnostics)) << "expected error diagnostic: " << what;
    if (!parsed.ok()) {
        EXPECT_FALSE(parsed.diagnostics.empty()) << what;
    }
}

void expectWriteRejected(const s3o::S3OFile& file, const std::string& what) {
    const auto written = s3o::write(file);
    EXPECT_FALSE(written.ok()) << "expected write rejection: " << what;
    EXPECT_TRUE(hasError(written.diagnostics)) << what;
}

// ---------------------------------------------------------------------------
// Binary format roundtrip
// ---------------------------------------------------------------------------

TEST(S3OFormatTest, RoundtripAllPrimitivesAndHierarchy) {
    const s3o::S3OFile file = makeRichFile();
    auto written = s3o::write(file);
    ASSERT_TRUE(written.ok()) << joinDiagnostics(written.diagnostics);
    const std::vector<uint8_t>& bytes = *written;

    ASSERT_GE(bytes.size(), s3o::kHeaderSize);
    EXPECT_EQ(std::memcmp(bytes.data(), "Spring unit\0", 12), 0);
    EXPECT_EQ(readI32LE(bytes, 12), 0);
    EXPECT_NEAR(readF32LE(bytes, 16), file.radius, 1e-6f);
    EXPECT_NEAR(readF32LE(bytes, 20), file.height, 1e-6f);
    EXPECT_NEAR(readF32LE(bytes, 24), file.mid.x, 1e-6f);
    EXPECT_NEAR(readF32LE(bytes, 28), file.mid.y, 1e-6f);
    EXPECT_NEAR(readF32LE(bytes, 32), file.mid.z, 1e-6f);
    EXPECT_EQ(readI32LE(bytes, 40), 0);
    // Pre-order structs: root, strip child, grandchild, empty_quad.
    EXPECT_EQ(readI32LE(bytes, 36), static_cast<int32_t>(s3o::kHeaderSize));
    EXPECT_EQ(readI32LE(bytes, static_cast<size_t>(s3o::kHeaderSize) + 4), 2); // root has 2 children

    auto parsed = s3o::parse(bytes);
    ASSERT_TRUE(parsed.ok()) << joinDiagnostics(parsed.diagnostics);
    expectFilesNear(*parsed, file);

    // Parsing from raw pointer matches parsing from vector.
    auto parsedPtr = s3o::parse(bytes.data(), bytes.size());
    ASSERT_TRUE(parsedPtr.ok());
    expectFilesNear(*parsedPtr, file);

    // Writing parsed output is deterministic and byte-identical.
    auto rewritten = s3o::write(*parsed);
    ASSERT_TRUE(rewritten.ok());
    EXPECT_EQ(*rewritten, bytes);
}

TEST(S3OFormatTest, ZeroCountSectionsIgnoreStaleOffsets) {
    s3o::S3OFile emptyFile;
    emptyFile.root.name = "empty";
    emptyFile.root.primitiveType = s3o::PrimitiveType::Triangles;
    std::vector<uint8_t> bytes = writeOk(emptyFile);
    ASSERT_GE(bytes.size(), s3o::kHeaderSize + s3o::kPieceSize);

    const size_t rootOff = static_cast<size_t>(readI32LE(bytes, 36));
    ASSERT_EQ(rootOff, s3o::kHeaderSize);
    // Writer stores 0 offsets for zero-count sections.
    EXPECT_EQ(readI32LE(bytes, rootOff + 4), 0);
    EXPECT_EQ(readI32LE(bytes, rootOff + 8), 0);
    EXPECT_EQ(readI32LE(bytes, rootOff + 12), 0);
    EXPECT_EQ(readI32LE(bytes, rootOff + 16), 0);
    EXPECT_EQ(readI32LE(bytes, rootOff + 28), 0);
    EXPECT_EQ(readI32LE(bytes, rootOff + 32), 0);

    // Parser must never dereference offsets of zero-count sections.
    writeI32LE(bytes, rootOff + 8, -12345);                  // children offset
    writeI32LE(bytes, rootOff + 16, 0x7fffffff);             // vertices offset
    writeI32LE(bytes, rootOff + 32, -99);                    // indices offset
    auto parsed = s3o::parse(bytes);
    ASSERT_TRUE(parsed.ok()) << joinDiagnostics(parsed.diagnostics);
    EXPECT_EQ(parsed->root.name, "empty");
    EXPECT_TRUE(parsed->root.vertices.empty());
    EXPECT_TRUE(parsed->root.indices.empty());
    EXPECT_TRUE(parsed->root.children.empty());

    // Vertex data itself remains intact for normal files.
    const auto normalBytes = writeOk(makeSingleTriangleFile());
    auto normal = s3o::parse(normalBytes);
    ASSERT_TRUE(normal.ok());
    EXPECT_EQ(normal->root.vertices.size(), 3u);
}

TEST(S3OFormatTest, HeaderValidationErrors) {
    const std::vector<uint8_t> base = writeOk(makeSingleTriangleFile());
    ASSERT_GE(base.size(), s3o::kHeaderSize);

    // Truncated header / empty data.
    expectRejected({}, "empty input");
    expectRejected(std::vector<uint8_t>(base.begin(), base.begin() + 8), "8-byte input");
    expectRejected(std::vector<uint8_t>(base.begin(), base.begin() + 51), "51-byte header");
    expectRejected(std::vector<uint8_t>(base.begin(), base.begin() + 60), "truncated piece struct");

    // Oversized input is rejected from its declared size without allocation.
    {
        uint8_t dummy = 0;
        auto tooLarge = s3o::parse(&dummy, 600ull * 1024ull * 1024ull);
        EXPECT_FALSE(tooLarge.ok());
        EXPECT_TRUE(hasError(tooLarge.diagnostics));
        auto nullData = s3o::parse(nullptr, 10);
        EXPECT_FALSE(nullData.ok());
        EXPECT_TRUE(hasError(nullData.diagnostics));
    }

    // Bad magic.
    {
        auto b = base;
        b[0] = 'X';
        expectRejected(b, "bad magic first byte");
    }
    {
        auto b = base;
        b[10] = ' ';
        expectRejected(b, "bad magic terminator");
    }

    // Unsupported versions.
    for (int32_t v : {1, -1, 42}) {
        auto b = base;
        writeI32LE(b, 12, v);
        expectRejected(b, "version " + std::to_string(v));
    }

    // Non-zero header collision data.
    {
        auto b = base;
        writeI32LE(b, 40, 1);
        expectRejected(b, "header collisionData");
    }

    // Root offset errors.
    const int32_t badRoots[] = {-1, 0, 20, static_cast<int32_t>(base.size() + 4), 0x7fffffff};
    for (int32_t off : badRoots) {
        auto b = base;
        writeI32LE(b, 36, off);
        expectRejected(b, "root offset " + std::to_string(off));
    }

    // Texture string offsets: negative, out of range, unterminated.
    {
        auto b = base;
        writeI32LE(b, 44, -5);
        expectRejected(b, "negative texture1 offset");
    }
    {
        auto b = base;
        writeI32LE(b, 48, -1);
        expectRejected(b, "negative texture2 offset");
    }
    {
        auto b = base;
        writeI32LE(b, 44, static_cast<int32_t>(b.size() + 3));
        expectRejected(b, "out-of-range texture1 offset");
    }
    {
        auto b = base;
        const size_t texOff = static_cast<size_t>(readI32LE(b, 44));
        std::fill(b.begin() + static_cast<std::ptrdiff_t>(texOff), b.end(), static_cast<uint8_t>('A'));
        expectRejected(b, "unterminated texture1 name");
    }
    {
        auto b = base;
        const size_t texOff = static_cast<size_t>(readI32LE(b, 48));
        std::fill(b.begin() + static_cast<std::ptrdiff_t>(texOff), b.end(), static_cast<uint8_t>('B'));
        expectRejected(b, "unterminated texture2 name");
    }
}

TEST(S3OFormatTest, PieceStructureValidationErrors) {
    const std::vector<uint8_t> base = writeOk(makeSingleTriangleFile());
    const size_t p = static_cast<size_t>(readI32LE(base, 36));

    // Negative counts.
    for (int field : {4, 12, 28}) {
        auto b = base;
        writeI32LE(b, p + static_cast<size_t>(field), -1);
        expectRejected(b, "negative count at piece+" + std::to_string(field));
        writeI32LE(b, p + static_cast<size_t>(field), -1000);
        expectRejected(b, "very negative count at piece+" + std::to_string(field));
    }

    // Negative offsets with positive counts.
    {
        auto b = base;
        writeI32LE(b, p + 4, 1);
        writeI32LE(b, p + 8, -1);
        expectRejected(b, "negative child table offset");
    }
    {
        auto b = base;
        writeI32LE(b, p + 16, -1);
        expectRejected(b, "negative vertices offset");
    }
    {
        auto b = base;
        writeI32LE(b, p + 32, -1);
        expectRejected(b, "negative indices offset");
    }

    // Out-of-range offsets with positive counts.
    {
        auto b = base;
        writeI32LE(b, p + 4, 1);
        writeI32LE(b, p + 8, static_cast<int32_t>(b.size() + 100));
        expectRejected(b, "out-of-range child table offset");
    }
    {
        auto b = base;
        writeI32LE(b, p + 16, static_cast<int32_t>(b.size() + 100));
        expectRejected(b, "out-of-range vertices offset");
    }
    {
        auto b = base;
        writeI32LE(b, p + 32, static_cast<int32_t>(b.size() + 100));
        expectRejected(b, "out-of-range indices offset");
    }

    // Invalid primitive types.
    for (int32_t prim : {3, -1, 1000}) {
        auto b = base;
        writeI32LE(b, p + 24, prim);
        expectRejected(b, "primitive type " + std::to_string(prim));
    }

    // Non-zero piece collision data.
    {
        auto b = base;
        writeI32LE(b, p + 40 - 4, 1); // piece + 36 is collisionData
        expectRejected(b, "piece collisionData");
    }

    // Empty / NUL piece name offset issues.
    {
        auto b = base;
        writeI32LE(b, p + 0, -1);
        expectRejected(b, "negative name offset");
    }
    {
        auto b = base;
        writeI32LE(b, p + 0, static_cast<int32_t>(b.size() + 5));
        expectRejected(b, "out-of-range name offset");
    }
    {
        auto b = base;
        const size_t nameOff = static_cast<size_t>(readI32LE(b, p + 0));
        std::fill(b.begin() + static_cast<std::ptrdiff_t>(nameOff), b.end(), static_cast<uint8_t>('Z'));
        expectRejected(b, "unterminated piece name");
    }

    // Truncated vertex and index arrays.
    {
        auto b = base;
        const size_t vOff = static_cast<size_t>(readI32LE(b, p + 16));
        const int32_t vCount = readI32LE(b, p + 12);
        b.resize(vOff + static_cast<size_t>(vCount) * s3o::kVertexSize - 1);
        expectRejected(b, "truncated vertices");
    }
    {
        auto b = base;
        const size_t iOff = static_cast<size_t>(readI32LE(b, p + 32));
        const int32_t iCount = readI32LE(b, p + 28);
        b.resize(iOff + static_cast<size_t>(iCount) * s3o::kIndexSize - 1);
        expectRejected(b, "truncated indices");
    }

    // Huge counts must fail cleanly without allocating gigabytes.
    {
        auto b = base;
        writeI32LE(b, p + 12, std::numeric_limits<int32_t>::max());
        expectRejected(b, "huge vertex count");
    }
    {
        auto b = base;
        writeI32LE(b, p + 28, std::numeric_limits<int32_t>::max());
        expectRejected(b, "huge index count");
    }
    {
        auto b = base;
        writeI32LE(b, p + 4, std::numeric_limits<int32_t>::max());
        writeI32LE(b, p + 8, 0);
        expectRejected(b, "huge child count");
    }
    {
        auto b = base;
        writeI32LE(b, p + 12, 1000000000);
        writeI32LE(b, p + 16, 0);
        expectRejected(b, "billion vertices at offset 0");
    }

    // Vertex type is tolerated with a warning (not an error).
    {
        auto b = base;
        writeI32LE(b, p + 20, 7);
        auto parsed = s3o::parse(b);
        ASSERT_TRUE(parsed.ok()) << joinDiagnostics(parsed.diagnostics);
        EXPECT_TRUE(hasWarning(parsed.diagnostics));
    }
}

TEST(S3OFormatTest, IndexRangeAndPrimitiveRules) {
    // Triangle list rules.
    {
        const std::vector<uint8_t> base = writeOk(makeSingleTriangleFile());
        const size_t p = static_cast<size_t>(readI32LE(base, 36));
        const size_t iOff = static_cast<size_t>(readI32LE(base, p + 32));

        auto b = base;
        writeI32LE(b, iOff, 3); // == numVertices
        expectRejected(b, "out-of-range triangle index");

        b = base;
        writeI32LE(b, iOff, -2);
        expectRejected(b, "negative triangle index");

        b = base;
        writeI32LE(b, iOff, -1);
        expectRejected(b, "-1 marker in triangle list");

        b = base;
        writeI32LE(b, p + 28, 2);
        expectRejected(b, "triangle index count not divisible by 3");

        b = base;
        writeI32LE(b, p + 24, static_cast<int32_t>(s3o::PrimitiveType::Quads));
        expectRejected(b, "quad index count not divisible by 4");

        b = base;
        writeI32LE(b, p + 24, static_cast<int32_t>(s3o::PrimitiveType::TriangleStrips));
        auto parsed = s3o::parse(b);
        EXPECT_TRUE(parsed.ok()) << joinDiagnostics(parsed.diagnostics);
    }

    // Strip rules.
    {
        const std::vector<uint8_t> base = makeStripBytes();
        const size_t p = static_cast<size_t>(readI32LE(base, 36));
        const size_t iOff = static_cast<size_t>(readI32LE(base, p + 32));

        auto b = base;
        writeI32LE(b, iOff, 4);
        expectRejected(b, "out-of-range strip index");

        b = base;
        writeI32LE(b, iOff, -2);
        expectRejected(b, "negative non-marker strip index");

        b = base;
        writeI32LE(b, p + 24, static_cast<int32_t>(s3o::PrimitiveType::Triangles));
        expectRejected(b, "-1 marker in triangle list (mutated strip)");

        b = base;
        writeI32LE(b, p + 24, static_cast<int32_t>(s3o::PrimitiveType::Quads));
        expectRejected(b, "-1 marker in quad list (8 indices)");
    }

    // Quad rules.
    {
        const std::vector<uint8_t> base = makeQuadBytes();
        const size_t p = static_cast<size_t>(readI32LE(base, 36));
        const size_t iOff = static_cast<size_t>(readI32LE(base, p + 32));

        auto b = base;
        writeI32LE(b, iOff + 8, 4);
        expectRejected(b, "out-of-range quad index");

        b = base;
        writeI32LE(b, iOff, -1);
        expectRejected(b, "-1 in quad list");

        b = base;
        writeI32LE(b, p + 28, 3);
        expectRejected(b, "quad index count not divisible by 4");
    }
}

TEST(S3OFormatTest, PieceHierarchyCyclesAndSharedPiecesRejected) {
    // Root with two children.
    s3o::S3OFile twoChildren;
    twoChildren.root.name = "root";
    twoChildren.root.primitiveType = s3o::PrimitiveType::Triangles;
    s3o::S3OPiece a;
    a.name = "child_a";
    s3o::S3OPiece b;
    b.name = "child_b";
    twoChildren.root.children.push_back(a);
    twoChildren.root.children.push_back(b);
    const std::vector<uint8_t> base = writeOk(twoChildren);

    const size_t rootOff = static_cast<size_t>(readI32LE(base, 36));
    const size_t childTable = static_cast<size_t>(readI32LE(base, rootOff + 8));
    const size_t childCount = static_cast<size_t>(readI32LE(base, rootOff + 4));
    ASSERT_EQ(childCount, 2u);
    const int32_t c0 = readI32LE(base, childTable);
    const int32_t c1 = readI32LE(base, childTable + 4);
    ASSERT_NE(c0, c1);

    // Root listed as its own child -> cycle.
    {
        auto bytes = base;
        writeI32LE(bytes, childTable, static_cast<int32_t>(rootOff));
        expectRejected(bytes, "root self cycle through child table");
    }

    // Second child shares the first child's struct offset.
    {
        auto bytes = base;
        writeI32LE(bytes, childTable + 4, c0);
        expectRejected(bytes, "shared child piece offset");
    }

    // A child pointing to itself (appended child table at EOF).
    {
        auto bytes = base;
        const size_t c0off = static_cast<size_t>(c0);
        const size_t appended = bytes.size();
        bytes.resize(bytes.size() + 4, 0);
        writeI32LE(bytes, appended, c0);
        writeI32LE(bytes, c0off + 4, 1); // numChildren
        writeI32LE(bytes, c0off + 8, static_cast<int32_t>(appended));
        expectRejected(bytes, "child self cycle");
    }

    // Child pointing back to root (cycle).
    {
        auto bytes = base;
        const size_t c0off = static_cast<size_t>(c0);
        const size_t appended = bytes.size();
        bytes.resize(bytes.size() + 4, 0);
        writeI32LE(bytes, appended, static_cast<int32_t>(rootOff));
        writeI32LE(bytes, c0off + 4, 1);
        writeI32LE(bytes, c0off + 8, static_cast<int32_t>(appended));
        expectRejected(bytes, "child -> root cycle");
    }

    // Child offset table truncated.
    {
        auto bytes = base;
        writeI32LE(bytes, childTable + 4, static_cast<int32_t>(bytes.size() + 16));
        expectRejected(bytes, "child offset beyond EOF");
    }
}

TEST(S3OFormatTest, WriteRejectsInvalidData) {
    // Version mismatch.
    {
        auto f = makeSingleTriangleFile();
        f.version = 1;
        expectWriteRejected(f, "version != 0");
    }
    // Empty / NUL names.
    {
        auto f = makeSingleTriangleFile();
        f.root.name.clear();
        expectWriteRejected(f, "empty root name");
    }
    {
        auto f = makeSingleTriangleFile();
        f.root.name = std::string("bad\0name", 8);
        expectWriteRejected(f, "NUL in piece name");
    }
    {
        auto f = makeSingleTriangleFile();
        f.texture1 = std::string("bad\0tex", 7);
        expectWriteRejected(f, "NUL in texture name");
    }
    // Invalid indices for each primitive type.
    {
        auto f = makeSingleTriangleFile();
        f.root.indices = {0, 1};
        expectWriteRejected(f, "triangle count %3");
    }
    {
        auto f = makeSingleTriangleFile();
        f.root.indices = {0, 1, 7};
        expectWriteRejected(f, "out-of-range triangle index");
    }
    {
        auto f = makeSingleTriangleFile();
        f.root.indices = {0, -1, 2};
        expectWriteRejected(f, "negative triangle index");
    }
    {
        auto f = makeSingleTriangleFile();
        f.root.primitiveType = s3o::PrimitiveType::TriangleStrips;
        f.root.indices = {0, 1, 2, -2};
        expectWriteRejected(f, "out-of-range strip index");
    }
    {
        auto f = makeSingleTriangleFile();
        f.root.primitiveType = s3o::PrimitiveType::Quads;
        f.root.indices = {0, 1, 2};
        expectWriteRejected(f, "quad count %4");
    }
    {
        auto f = makeSingleTriangleFile();
        f.root.primitiveType = s3o::PrimitiveType::Quads;
        f.root.indices = {0, 1, -1, 2};
        expectWriteRejected(f, "-1 marker in quad list");
    }
    {
        auto f = makeSingleTriangleFile();
        f.root.primitiveType = static_cast<s3o::PrimitiveType>(9);
        expectWriteRejected(f, "invalid primitive type");
    }
    // Strip markers are legal to write.
    {
        auto f = makeSingleTriangleFile();
        f.root.primitiveType = s3o::PrimitiveType::TriangleStrips;
        f.root.indices = {0, 1, 2, -1, 0, 2, 1};
        auto written = s3o::write(f);
        ASSERT_TRUE(written.ok());
        auto parsed = s3o::parse(*written);
        ASSERT_TRUE(parsed.ok());
        EXPECT_EQ(parsed->root.indices, f.root.indices);
    }
}

// ---------------------------------------------------------------------------
// S3O <-> Model conversion
// ---------------------------------------------------------------------------

TEST(S3OImportTest, TriangulizesStripsAndQuads) {
    const std::vector<uint8_t> stripBytes = makeStripBytes();
    auto stripModel = s3o::importModel(stripBytes, "strip_unit");
    ASSERT_TRUE(stripModel.ok()) << joinDiagnostics(stripModel.diagnostics);
    const Model& sm = stripModel->model;
    ASSERT_EQ(sm.pieces.size(), 1u);
    const Piece& sp = sm.pieces.front();
    EXPECT_EQ(sp.name, "strip");
    EXPECT_EQ(sp.mesh.vertices.size(), 4u);
    // Sliding windows over valid runs: (0,1,2), (1,2,3), then skip the -1
    // marker windows, then (0,2,3).
    const std::vector<uint32_t> expectedStrip = {0, 1, 2, 1, 2, 3, 0, 2, 3};
    EXPECT_EQ(sp.mesh.indices, expectedStrip);
    for (size_t i = 0; i < 4; ++i) {
        EXPECT_VEC3_NEAR(sp.mesh.vertices[i].position, Vec3(static_cast<float>(i), 0.0f, 0.0f), 1e-6f);
        EXPECT_NEAR(sp.mesh.vertices[i].uv.x, static_cast<float>(i) * 0.25f, 1e-6f);
    }

    const std::vector<uint8_t> quadBytes = makeQuadBytes();
    auto quadModel = s3o::importModel(quadBytes, "quad_unit");
    ASSERT_TRUE(quadModel.ok()) << joinDiagnostics(quadModel.diagnostics);
    ASSERT_EQ(quadModel->model.pieces.size(), 1u);
    const Piece& qp = quadModel->model.pieces.front();
    EXPECT_EQ(qp.name, "quad");
    const std::vector<uint32_t> expectedQuad = {0, 1, 2, 0, 2, 3};
    EXPECT_EQ(qp.mesh.indices, expectedQuad);
}

TEST(S3OImportTest, PreservesHierarchyOffsetsTexturesAndHeader) {
    const s3o::S3OFile file = makeRichFile();
    const std::vector<uint8_t> bytes = writeOk(file);
    auto imported = s3o::importModel(bytes, "rich_unit");
    ASSERT_TRUE(imported.ok()) << joinDiagnostics(imported.diagnostics);
    const Model& model = imported->model;

    EXPECT_EQ(model.name, "rich_unit");
    EXPECT_EQ(model.sourceFormat, "s3o");
    EXPECT_EQ(model.texture1, file.texture1);
    EXPECT_EQ(model.texture2, file.texture2);
    EXPECT_FALSE(model.s3o.autoFit);
    EXPECT_NEAR(model.s3o.radius, file.radius, 1e-5f);
    EXPECT_NEAR(model.s3o.height, file.height, 1e-5f);
    EXPECT_VEC3_NEAR(model.s3o.mid, file.mid, 1e-5f);
    ASSERT_EQ(model.materials.size(), 1u);
    EXPECT_EQ(model.materials[0].colorTexture, file.texture1);
    EXPECT_EQ(model.materials[0].otherTexture, file.texture2);

    // Pre-order: root, strip_child, grandchild, empty_quad.
    ASSERT_EQ(model.pieces.size(), 4u);
    const std::vector<PieceId> order = preorderPieces(model);
    ASSERT_EQ(order.size(), 4u);
    const Piece* root = model.findPiece(order[0]);
    const Piece* strip = model.findPiece(order[1]);
    const Piece* grand = model.findPiece(order[2]);
    const Piece* empty = model.findPiece(order[3]);
    ASSERT_NE(root, nullptr);
    ASSERT_NE(strip, nullptr);
    ASSERT_NE(grand, nullptr);
    ASSERT_NE(empty, nullptr);
    EXPECT_EQ(root->id, kRootPieceId);
    EXPECT_EQ(root->name, "root");
    EXPECT_EQ(strip->name, "strip_child");
    EXPECT_EQ(grand->name, "grandchild");
    EXPECT_EQ(empty->name, "empty_quad");
    EXPECT_EQ(strip->parent, root->id);
    EXPECT_EQ(grand->parent, strip->id);
    EXPECT_EQ(empty->parent, root->id);
    EXPECT_VEC3_NEAR(root->transform.position, file.root.offset, 1e-6f);
    EXPECT_VEC3_NEAR(strip->transform.position, file.root.children[0].offset, 1e-6f);
    EXPECT_VEC3_NEAR(grand->transform.position, file.root.children[0].children[0].offset, 1e-6f);
    EXPECT_VEC3_NEAR(empty->transform.position, file.root.children[1].offset, 1e-6f);
    EXPECT_EQ(root->mesh.indices, (std::vector<uint32_t>{0, 1, 2}));
    EXPECT_EQ(grand->mesh.indices, (std::vector<uint32_t>{0, 1, 2, 0, 2, 3}));
    EXPECT_TRUE(empty->mesh.vertices.empty());
    EXPECT_TRUE(empty->mesh.indices.empty());
}

// ---------------------------------------------------------------------------
// Model export
// ---------------------------------------------------------------------------

Model makeExportModel() {
    Model model = Model::makeDefault("test_unit");
    model.texture1 = "unittextures/body.png";
    model.texture2 = "unittextures/glow.png";
    model.materials[0].name = "default";
    model.materials[0].colorTexture = model.texture1;
    model.materials[0].otherTexture = model.texture2;

    const PieceId root = kRootPieceId;
    model.root().name = "root";
    model.root().mesh = makeTriangleMesh();
    model.root().transform.position = Vec3(1.0f, 0.5f, -2.0f);

    Mesh childMesh = makeTriangleMesh();
    childMesh.vertices[1].position = Vec3(2.0f, 0.0f, 0.0f);
    childMesh.vertices[2].position = Vec3(0.0f, 0.0f, 1.5f);
    Transform childT;
    childT.position = Vec3(2.0f, 1.0f, 0.0f);
    childT.rotation = fromEulerDegrees(Vec3(0.0f, 90.0f, 0.0f));
    childT.scale = Vec3(2.0f, 1.0f, 0.5f);
    const PieceId child = addTestPiece(model, root, "child", childMesh, childT, 0);

    Mesh grandMesh = makeQuadMesh(1.25f, 0.75f);
    Transform grandT;
    grandT.position = Vec3(0.0f, 1.0f, 0.0f);
    grandT.rotation = fromEulerDegrees(Vec3(30.0f, 0.0f, -15.0f));
    grandT.scale = Vec3(1.0f, 3.0f, 1.0f);
    addTestPiece(model, child, "grandchild", grandMesh, grandT, 0);

    Transform secondT;
    secondT.position = Vec3(-1.0f, 2.0f, 1.0f);
    secondT.rotation = fromEulerDegrees(Vec3(0.0f, 0.0f, 25.0f));
    secondT.scale = Vec3(1.5f, 0.5f, 2.0f);
    addTestPiece(model, root, "second", makeTriangleMesh(), secondT, 0);
    return model;
}

TEST(S3OExportTest, BakesTransformsPreservesPivotsAndRoundtrips) {
    Model model = makeExportModel();
    std::vector<Diagnostic> diags;
    auto exported = s3o::exportModel(model, &diags);
    ASSERT_TRUE(exported.ok()) << joinDiagnostics(diags);
    EXPECT_FALSE(hasError(diags));

    auto file = s3o::parse(*exported);
    ASSERT_TRUE(file.ok()) << joinDiagnostics(file.diagnostics);

    // Header metadata and textures.
    ASSERT_EQ(model.textures.size(), 0u);
    EXPECT_EQ(file->texture1, model.texture1);
    EXPECT_EQ(file->texture2, model.texture2);
    const S3OProperties autoFit = computeAutoS3O(model);
    EXPECT_NEAR(file->radius, autoFit.radius, 1e-4f);
    EXPECT_NEAR(file->height, autoFit.height, 1e-4f);
    EXPECT_VEC3_NEAR(file->mid, autoFit.mid, 1e-4f);

    // Hierarchy names/order preserved.
    ASSERT_EQ(file->root.name, "root");
    ASSERT_EQ(file->root.children.size(), 2u);
    EXPECT_EQ(file->root.children[0].name, "child");
    EXPECT_EQ(file->root.children[1].name, "second");
    ASSERT_EQ(file->root.children[0].children.size(), 1u);
    EXPECT_EQ(file->root.children[0].children[0].name, "grandchild");

    // Offsets reconstruct world pivots; root offset is its own world pivot.
    const Vec3 rootPivot = worldPivot(model, kRootPieceId);
    EXPECT_VEC3_NEAR(file->root.offset, rootPivot, 1e-4f);
    const auto order = preorderPieces(model);
    ASSERT_EQ(order.size(), 4u);
    const s3o::S3OPiece* flat[4] = {&file->root, &file->root.children[0],
                                    &file->root.children[0].children[0],
                                    &file->root.children[1]};
    const Vec3 reconstructedPivot[4] = {
        file->root.offset,
        file->root.offset + file->root.children[0].offset,
        file->root.offset + file->root.children[0].offset +
            file->root.children[0].children[0].offset,
        file->root.offset + file->root.children[1].offset,
    };
    for (size_t i = 0; i < 4; ++i) {
        EXPECT_VEC3_NEAR(reconstructedPivot[i], worldPivot(model, order[i]), 1e-4f)
            << "piece " << i;
    }

    // Baked vertices equal worldMatrix * local vertex - world pivot; UVs and
    // normals preserved for these non-mirrored transforms.
    for (size_t i = 0; i < 4; ++i) {
        const Piece* src = model.findPiece(order[i]);
        ASSERT_NE(src, nullptr);
        EXPECT_EQ(flat[i]->name, src->name);
        const Mat4 world = worldMatrix(model, order[i]);
        const Vec3 pivot = worldPivot(model, order[i]);
        ASSERT_EQ(flat[i]->vertices.size(), src->mesh.vertices.size());
        const Mat3 linear(world);
        const Mat3 normalMatrix = glm::transpose(glm::inverse(linear));
        for (size_t v = 0; v < src->mesh.vertices.size(); ++v) {
            const Vec3 expectedPos =
                Vec3(world * Vec4(src->mesh.vertices[v].position, 1.0f)) - pivot;
            EXPECT_VEC3_NEAR(flat[i]->vertices[v].position, expectedPos, 1e-3f)
                << "piece " << i << " vertex " << v;
            const Vec3 expectedNormal =
                glm::normalize(normalMatrix * src->mesh.vertices[v].normal);
            EXPECT_VEC3_NEAR(flat[i]->vertices[v].normal, expectedNormal, 1e-3f)
                << "piece " << i << " vertex " << v;
            EXPECT_TRUE(nearVec2(flat[i]->vertices[v].uv, src->mesh.vertices[v].uv, 1e-6f));
        }
        EXPECT_EQ(flat[i]->primitiveType, s3o::PrimitiveType::Triangles);
        EXPECT_EQ(flat[i]->indices.size(), src->mesh.indices.size());
    }
    // Triangle topology order preserved for non-mirrored pieces.
    EXPECT_EQ(file->root.indices, (std::vector<int32_t>{0, 1, 2}));
    EXPECT_EQ(file->root.children[0].children[0].indices,
              (std::vector<int32_t>{0, 1, 2, 0, 2, 3}));

    // import -> re-export gives byte-identical output.
    auto imported = s3o::importModel(*exported, "test_unit");
    ASSERT_TRUE(imported.ok()) << joinDiagnostics(imported.diagnostics);
    const Model& im = imported->model;
    EXPECT_EQ(im.texture1, model.texture1);
    EXPECT_EQ(im.texture2, model.texture2);
    EXPECT_FALSE(im.s3o.autoFit);
    EXPECT_NEAR(im.s3o.radius, file->radius, 1e-5f);
    EXPECT_NEAR(im.s3o.height, file->height, 1e-5f);
    EXPECT_VEC3_NEAR(im.s3o.mid, file->mid, 1e-5f);
    const auto imOrder = preorderPieces(im);
    ASSERT_EQ(imOrder.size(), 4u);
    for (size_t i = 0; i < 4; ++i) {
        const Piece* p = im.findPiece(imOrder[i]);
        ASSERT_NE(p, nullptr);
        EXPECT_EQ(p->name, flat[i]->name);
        EXPECT_VEC3_NEAR(p->transform.position, flat[i]->offset, 1e-5f) << "piece " << i;
        EXPECT_TRUE(isIdentityRotation(p->transform.rotation, 1e-5f));
        EXPECT_VEC3_NEAR(p->transform.scale, Vec3(1.0f), 1e-5f);
        ASSERT_EQ(p->mesh.vertices.size(), flat[i]->vertices.size());
        ASSERT_EQ(p->mesh.indices.size(), flat[i]->indices.size());
        for (size_t v = 0; v < p->mesh.vertices.size(); ++v) {
            EXPECT_VEC3_NEAR(p->mesh.vertices[v].position, flat[i]->vertices[v].position, 1e-5f);
            EXPECT_TRUE(nearVec2(p->mesh.vertices[v].uv, flat[i]->vertices[v].uv, 1e-6f));
        }
    }
    auto reexported = s3o::exportModel(im);
    ASSERT_TRUE(reexported.ok());
    auto reexportedFile = s3o::parse(*reexported);
    ASSERT_TRUE(reexportedFile.ok()) << joinDiagnostics(reexportedFile.diagnostics);
    expectFilesNear(*reexportedFile, *file, 1e-4f);
}

TEST(S3OExportTest, ManualHeaderAndAutoFitHeader) {
    Model model = makeDefaultModelWithCube("cube_unit");
    model.s3o.autoFit = false;
    model.s3o.radius = 7.5f;
    model.s3o.height = 3.2003f;
    model.s3o.mid = Vec3(1.0f, 42.0f, -13.0f);

    auto manualBytes = s3o::exportModel(model);
    ASSERT_TRUE(manualBytes.ok());
    auto manual = s3o::parse(*manualBytes);
    ASSERT_TRUE(manual.ok()) << joinDiagnostics(manual.diagnostics);
    EXPECT_NEAR(manual->radius, 7.5f, 1e-6f);
    EXPECT_NEAR(manual->height, 3.2003f, 1e-6f);
    EXPECT_VEC3_NEAR(manual->mid, Vec3(1.0f, 42.0f, -13.0f), 1e-6f);

    model.s3o.autoFit = true;
    const S3OProperties expected = computeAutoS3O(model);
    auto autoBytes = s3o::exportModel(model);
    ASSERT_TRUE(autoBytes.ok());
    auto autoFile = s3o::parse(*autoBytes);
    ASSERT_TRUE(autoFile.ok()) << joinDiagnostics(autoFile.diagnostics);
    EXPECT_NEAR(autoFile->radius, expected.radius, 1e-5f);
    EXPECT_NEAR(autoFile->height, expected.height, 1e-5f);
    EXPECT_VEC3_NEAR(autoFile->mid, expected.mid, 1e-5f);
    // Cube is centered at origin with size 1: mid = 0, height = 1, radius = sqrt(3)/2.
    EXPECT_VEC3_NEAR(autoFile->mid, Vec3(0.0f), 1e-5f);
    EXPECT_NEAR(autoFile->height, 1.0f, 1e-5f);
    EXPECT_NEAR(autoFile->radius, std::sqrt(3.0f) * 0.5f, 1e-4f);
}

TEST(S3OExportTest, NegativeScaleMirrorsWindingAndNormals) {
    Model model = Model::makeDefault("mirror_unit");
    model.root().mesh = makeTriangleMesh(); // CCW in XY, normal +Z
    PieceId mirrored = addTestPiece(model, kRootPieceId, "mirrored", makeTriangleMesh());
    model.findPiece(mirrored)->transform.scale = Vec3(-1.0f, 1.0f, 1.0f);
    Transform offsetT;
    offsetT.position = Vec3(3.0f, -2.0f, 1.0f);
    PieceId moved = addTestPiece(model, kRootPieceId, "moved", makeTriangleMesh(), offsetT);
    model.findPiece(moved)->transform.scale = Vec3(1.0f, -2.0f, 1.0f);

    auto bytes = s3o::exportModel(model);
    ASSERT_TRUE(bytes.ok());
    auto parsed = s3o::parse(*bytes);
    ASSERT_TRUE(parsed.ok()) << joinDiagnostics(parsed.diagnostics);
    ASSERT_EQ(parsed->root.children.size(), 2u);

    // Mirrored across X: positions mirrored, winding swapped to keep normal +Z.
    const auto& child = parsed->root.children[0];
    EXPECT_VEC3_NEAR(child.vertices[1].position, Vec3(-1.0f, 0.0f, 0.0f), 1e-5f);
    EXPECT_VEC3_NEAR(child.vertices[2].position, Vec3(0.0f, 1.0f, 0.0f), 1e-5f);
    EXPECT_EQ(child.indices, (std::vector<int32_t>{0, 2, 1}));
    {
        const Vec3 a = child.vertices[0].position;
        const Vec3 b = child.vertices[static_cast<size_t>(child.indices[1])].position;
        const Vec3 c = child.vertices[static_cast<size_t>(child.indices[2])].position;
        const Vec3 geom = glm::normalize(glm::cross(b - a, c - a));
        EXPECT_VEC3_NEAR(geom, Vec3(0.0f, 0.0f, 1.0f), 1e-5f);
        EXPECT_VEC3_NEAR(child.vertices[0].normal, geom, 1e-5f);
    }

    // Mirrored across Y: normal transforms with inverse-transpose and winding flips.
    const auto& child2 = parsed->root.children[1];
    EXPECT_EQ(child2.indices, (std::vector<int32_t>{0, 2, 1}));
    EXPECT_VEC3_NEAR(child2.vertices[1].position, Vec3(1.0f, 0.0f, 0.0f), 1e-5f);
    EXPECT_VEC3_NEAR(child2.vertices[2].position, Vec3(0.0f, -2.0f, 0.0f), 1e-5f);
    EXPECT_VEC3_NEAR(child2.vertices[0].normal, Vec3(0.0f, 0.0f, 1.0f), 1e-5f);
    {
        const Vec3 a = child2.vertices[0].position;
        const Vec3 b = child2.vertices[static_cast<size_t>(child2.indices[1])].position;
        const Vec3 c = child2.vertices[static_cast<size_t>(child2.indices[2])].position;
        const Vec3 geom = glm::normalize(glm::cross(b - a, c - a));
        EXPECT_VEC3_NEAR(child2.vertices[0].normal, geom, 1e-5f);
    }

    // Parent-level negative scale also flips child winding.
    Model parentMirror = Model::makeDefault("parent_mirror");
    parentMirror.root().name = "root";
    parentMirror.root().transform.scale = Vec3(-2.0f, 1.0f, 1.30f);
    addTestPiece(parentMirror, kRootPieceId, "child", makeTriangleMesh());
    auto pbytes = s3o::exportModel(parentMirror);
    ASSERT_TRUE(pbytes.ok());
    auto pfile = s3o::parse(*pbytes);
    ASSERT_TRUE(pfile.ok()) << joinDiagnostics(pfile.diagnostics);
    ASSERT_EQ(pfile->root.children.size(), 1u);
    const auto& pc = pfile->root.children[0];
    EXPECT_EQ(pc.indices, (std::vector<int32_t>{0, 2, 1}));
    {
        const Vec3 a = pc.vertices[0].position;
        const Vec3 b = pc.vertices[static_cast<size_t>(pc.indices[1])].position;
        const Vec3 c = pc.vertices[static_cast<size_t>(pc.indices[2])].position;
        const Vec3 geom = glm::normalize(glm::cross(b - a, c - a));
        EXPECT_VEC3_NEAR(pc.vertices[0].normal, geom, 1e-5f);
        EXPECT_VEC3_NEAR(geom, Vec3(0.0f, 0.0f, 1.0f), 1e-5f);
    }
}

TEST(S3OExportTest, WarnsOnHiddenGeometryAndMultipleMaterials) {
    Model model = makeDefaultModelWithCube("warn_unit");
    model.materials.push_back(Material{});
    model.materials[1].name = "second";
    PieceId hidden = addTestPiece(model, kRootPieceId, "hidden_piece", makeTriangleMesh(), {}, 1);
    model.findPiece(hidden)->visible = false;

    std::vector<Diagnostic> diags;
    auto bytes = s3o::exportModel(model, &diags);
    ASSERT_TRUE(bytes.ok()) << joinDiagnostics(diags);
    EXPECT_FALSE(hasError(diags));
    EXPECT_TRUE(hasDiagContainingAny(diags, Severity::Warning, {"Hidden", "hidden"}));
    EXPECT_TRUE(hasDiagContainingAny(diags, Severity::Warning, {"material"}));

    auto parsed = s3o::parse(*bytes);
    ASSERT_TRUE(parsed.ok());
    ASSERT_EQ(parsed->root.children.size(), 1u);
    EXPECT_EQ(parsed->root.children[0].vertices.size(), 3u);
    EXPECT_EQ(parsed->root.children[0].indices.size(), 3u);
}

TEST(S3OExportTest, RejectsInvalidModels) {
    auto expectExportFails = [](const Model& model, const std::string& what) {
        SCOPED_TRACE(what);
        std::vector<Diagnostic> diags;
        auto r = s3o::exportModel(model, &diags);
        EXPECT_FALSE(r.ok());
        EXPECT_TRUE(hasError(r.diagnostics));
        EXPECT_TRUE(hasError(diags));
    };

    expectExportFails(Model{}, "empty model with no pieces");

    {
        Model m = makeDefaultModelWithCube();
        m.pieces[0].id = 7;
        expectExportFails(m, "missing root id 1");
    }
    {
        Model m = makeDefaultModelWithCube();
        m.pieces.push_back(m.pieces[0]);
        expectExportFails(m, "duplicate piece id");
    }
    {
        Model m = makeDefaultModelWithCube();
        PieceId c = addTestPiece(m, kRootPieceId, "c", makeTriangleMesh());
        m.findPiece(c)->parent = 999;
        expectExportFails(m, "orphan piece with missing parent");
    }
    {
        Model m = makeDefaultModelWithCube();
        m.root().children.push_back(kRootPieceId);
        expectExportFails(m, "root lists itself as child");
    }
    {
        Model m = makeDefaultModelWithCube();
        m.root().children.push_back(77);
        expectExportFails(m, "missing child reference");
    }
    {
        Model m = makeDefaultModelWithCube();
        addTestPiece(m, kRootPieceId, "c", makeTriangleMesh());
        m.root().children.clear();
        expectExportFails(m, "unreachable child piece");
    }
    {
        Model m = makeDefaultModelWithCube();
        m.root().children.push_back(42);
        expectExportFails(m, "dangling child id");
    }
    {
        Model m = makeDefaultModelWithCube();
        m.root().name.clear();
        expectExportFails(m, "empty piece name");
    }
    {
        Model m = makeDefaultModelWithCube();
        addTestPiece(m, kRootPieceId, std::string("bad\0name", 8), makeTriangleMesh());
        expectExportFails(m, "NUL in piece name");
    }
    {
        Model m = makeDefaultModelWithCube();
        m.root().mesh.vertices[0].position.x = std::numeric_limits<float>::quiet_NaN();
        expectExportFails(m, "NaN vertex position");
    }
    {
        Model m = makeDefaultModelWithCube();
        m.root().mesh.vertices[0].uv.y = std::numeric_limits<float>::infinity();
        expectExportFails(m, "infinite vertex UV");
    }
    {
        Model m = makeDefaultModelWithCube();
        m.root().transform.position.y = std::numeric_limits<float>::infinity();
        expectExportFails(m, "infinite transform position");
    }
    {
        Model m = makeDefaultModelWithCube();
        m.root().transform.scale.z = 0.0f;
        expectExportFails(m, "zero scale component");
    }
    {
        Model m = makeDefaultModelWithCube();
        m.root().transform.rotation = Quat(0.0f, 0.0f, 0.0f, 0.0f);
        expectExportFails(m, "zero quaternion");
    }
    {
        Model m = makeDefaultModelWithCube();
        m.root().mesh.indices.push_back(0);
        expectExportFails(m, "index count not divisible by 3");
    }
    {
        Model m = makeDefaultModelWithCube();
        m.root().mesh.indices[0] = 99;
        expectExportFails(m, "out-of-range vertex index");
    }
    {
        Model m = makeDefaultModelWithCube();
        m.s3o.autoFit = false;
        m.s3o.radius = std::numeric_limits<float>::quiet_NaN();
        expectExportFails(m, "non-finite manual header");
    }
    {
        Model m = makeDefaultModelWithCube();
        m.root().parent = 1;
        expectExportFails(m, "root with parent");
    }
}

TEST(S3OExportTest, LargeModelRoundtripWithinTimeBudget) {
    Model model = Model::makeDefault("large_unit");
    model.root().mesh = makeGridMesh(224, 224, 1.0f); // 100352 triangles
    ASSERT_EQ(model.root().mesh.triangleCount(), 100352u);

    const auto started = std::chrono::steady_clock::now();
    auto exported = s3o::exportModel(model);
    ASSERT_TRUE(exported.ok());
    auto parsed = s3o::parse(*exported);
    ASSERT_TRUE(parsed.ok()) << joinDiagnostics(parsed.diagnostics);
    auto imported = s3o::importModel(*exported, "large_unit");
    ASSERT_TRUE(imported.ok()) << joinDiagnostics(imported.diagnostics);
    auto reexported = s3o::exportModel(imported->model);
    ASSERT_TRUE(reexported.ok());
    const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                               std::chrono::steady_clock::now() - started)
                               .count();

    EXPECT_EQ(parsed->root.vertices.size(), 224u * 224u + 2u * 224u + 1u);
    EXPECT_EQ(parsed->root.indices.size(), 100352u * 3u);
    EXPECT_EQ(imported->model.root().mesh.triangleCount(), 100352u);
    EXPECT_EQ(*reexported, *exported);
    EXPECT_LT(elapsedMs, 5000) << "large S3O roundtrip took " << elapsedMs << " ms";
}

TEST(S3OExportTest, ExcessiveDepthFailsGracefully) {
    Model model = makeDefaultModelWithCube();
    PieceId parent = kRootPieceId;
    for (int i = 0; i < 300; ++i) {
        parent = addTestPiece(model, parent, "p" + std::to_string(i), {}, {}, -1);
    }
    auto r = s3o::exportModel(model);
    EXPECT_FALSE(r.ok());
    EXPECT_TRUE(hasError(r.diagnostics));

    s3o::S3OFile file;
    file.root.name = "root";
    s3o::S3OPiece* cur = &file.root;
    for (int i = 0; i < 300; ++i) {
        s3o::S3OPiece child;
        child.name = "c" + std::to_string(i);
        cur->children.push_back(std::move(child));
        cur = &cur->children.back();
    }
    auto written = s3o::write(file);
    EXPECT_FALSE(written.ok());
    EXPECT_TRUE(hasError(written.diagnostics));
}

TEST(S3OExportTest, FileRoundtripAndReadErrors) {
    TempDir dir("s3o_file_");
    Model model = makeExportModel();
    const std::string path = dir.file("out.s3o");
    std::vector<Diagnostic> diags;
    auto st = s3o::exportFile(model, path);
    ASSERT_TRUE(st.ok()) << joinDiagnostics(st.diagnostics);
    ASSERT_TRUE(fileExists(path));

    auto parsed = s3o::readFile(path);
    ASSERT_TRUE(parsed.ok()) << joinDiagnostics(parsed.diagnostics);
    auto bytes = s3o::exportModel(model);
    ASSERT_TRUE(bytes.ok());
    auto parsed2 = s3o::parse(*bytes);
    ASSERT_TRUE(parsed2.ok());
    expectFilesNear(*parsed, *parsed2, 1e-4f);

    const std::string path2 = dir.file("written.s3o");
    Status ws = s3o::writeFile(path2, *parsed2);
    ASSERT_TRUE(ws.ok()) << joinDiagnostics(ws.diagnostics);
    auto p3 = s3o::parse(readBytes(path2));
    ASSERT_TRUE(p3.ok()) << joinDiagnostics(p3.diagnostics);
    expectFilesNear(*p3, *parsed2, 1e-5f);

    auto missing = s3o::readFile(dir.file("does_not_exist.s3o"));
    EXPECT_FALSE(missing.ok());
    EXPECT_TRUE(hasError(missing.diagnostics));
    auto missingImport = s3o::importFile(dir.file("does_not_exist.s3o"));
    EXPECT_FALSE(missingImport.ok());
    EXPECT_TRUE(hasError(missingImport.diagnostics));

    Model bad;
    const std::string badPath = dir.file("bad.s3o");
    auto badSt = s3o::exportFile(bad, badPath);
    EXPECT_FALSE(badSt.ok());
    EXPECT_TRUE(hasError(badSt.diagnostics));
    EXPECT_FALSE(fileExists(badPath));
}

} // namespace
} // namespace rme
