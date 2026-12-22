#include <gtest/gtest.h>

#include "TestUtils.h"

#include "core/Geometry.h"
#include "core/Model.h"
#include "core/Primitives.h"
#include "core/Transform.h"
#include "scene/SceneOps.h"
#include "scene/TransformOps.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>
#include <vector>

namespace rme {
namespace {

using namespace rme::test;

constexpr PrimitiveType kAllPrimitives[] = {
    PrimitiveType::Cube,   PrimitiveType::Sphere, PrimitiveType::Cylinder,
    PrimitiveType::Cone,   PrimitiveType::Plane,  PrimitiveType::Capsule,
    PrimitiveType::Torus,  PrimitiveType::Empty,
};

float maxAbsComponent(const Vec3& v) {
    return std::max(std::fabs(v.x), std::max(std::fabs(v.y), std::fabs(v.z)));
}

void expectValidPrimitiveMesh(const Mesh& mesh, PrimitiveType type, float expectedSize) {
    SCOPED_TRACE(primitiveTypeName(type));
    ASSERT_FALSE(mesh.vertices.empty());
    ASSERT_FALSE(mesh.indices.empty());
    ASSERT_EQ(mesh.indices.size() % 3u, 0u);

    for (size_t i = 0; i < mesh.vertices.size(); ++i) {
        const Vertex& v = mesh.vertices[i];
        ASSERT_TRUE(isFinite(v.position)) << "vertex " << i;
        ASSERT_TRUE(isFinite(v.normal)) << "vertex " << i;
        ASSERT_TRUE(std::isfinite(v.uv.x) && std::isfinite(v.uv.y)) << "vertex " << i;
        const float normalLength = glm::length(v.normal);
        EXPECT_NEAR(normalLength, 1.0f, 1e-3f) << "vertex " << i;
    }
    for (uint32_t idx : mesh.indices) {
        EXPECT_LT(static_cast<size_t>(idx), mesh.vertices.size());
    }

    const BoundingBox bounds = localBounds(mesh);
    ASSERT_TRUE(bounds.valid);
    EXPECT_VEC3_NEAR(bounds.center(), Vec3(0.0f), std::max(1.0e-3f, expectedSize * 0.02f));
    const float extent = maxAbsComponent(bounds.size());
    EXPECT_NEAR(extent, expectedSize, expectedSize * 0.2f);
}

// ---------------------------------------------------------------------------
// Mesh generation
// ---------------------------------------------------------------------------

TEST(PrimitivesTest, MeshesAreValidForAllTypes) {
    for (PrimitiveType type : kAllPrimitives) {
        SCOPED_TRACE(primitiveTypeName(type));
        PrimitiveParams params;
        params.size = 2.0f;
        std::string error;
        const Mesh mesh = makePrimitiveMesh(type, params, &error);
        EXPECT_TRUE(error.empty());
        if (type == PrimitiveType::Empty) {
            EXPECT_TRUE(mesh.vertices.empty());
            EXPECT_TRUE(mesh.indices.empty());
            EXPECT_TRUE(mesh.empty());
        } else {
            expectValidPrimitiveMesh(mesh, type, params.size);
        }
    }
}

TEST(PrimitivesTest, RoundedPrimitivesRespondToSegmentsAndPolygons) {
    const PrimitiveType rounded[] = {
        PrimitiveType::Sphere, PrimitiveType::Cylinder, PrimitiveType::Cone,
        PrimitiveType::Capsule, PrimitiveType::Torus,
    };
    for (PrimitiveType type : rounded) {
        SCOPED_TRACE(primitiveTypeName(type));
        ASSERT_TRUE(primitiveIsRounded(type));

        PrimitiveParams low;
        low.segments = 6;
        low.polygons = 3;
        low.size = 1.0f;
        PrimitiveParams high;
        high.segments = 24;
        high.polygons = 12;
        high.size = 1.0f;

        const Mesh lowMesh = makePrimitiveMesh(type, low);
        const Mesh highMesh = makePrimitiveMesh(type, high);
        expectValidPrimitiveMesh(lowMesh, type, low.size);
        expectValidPrimitiveMesh(highMesh, type, high.size);
        EXPECT_GT(highMesh.vertices.size(), lowMesh.vertices.size());
        EXPECT_GT(highMesh.triangleCount(), lowMesh.triangleCount());
    }
}

TEST(PrimitivesTest, SanitizeClampsLowAndHighParametersAndKeepsHelper) {
    for (PrimitiveType type : kAllPrimitives) {
        SCOPED_TRACE(primitiveTypeName(type));
        PrimitiveParams low;
        low.segments = -100;
        low.polygons = -50;
        low.size = -4.0f;
        low.helper = true;
        const PrimitiveParams sanitizedLow = sanitizePrimitiveParams(type, low);
        EXPECT_TRUE(sanitizedLow.helper);
        EXPECT_TRUE(std::isfinite(sanitizedLow.size));
        EXPECT_GT(sanitizedLow.size, 0.0f);
        EXPECT_GE(sanitizedLow.segments, 1);
        EXPECT_GE(sanitizedLow.polygons, 1);
        if (primitiveIsRounded(type)) {
            EXPECT_GE(sanitizedLow.segments, 3);
            EXPECT_GE(sanitizedLow.polygons, 2);
        }
        const Mesh mesh = makePrimitiveMesh(type, sanitizedLow);
        if (type == PrimitiveType::Empty) {
            EXPECT_TRUE(mesh.empty());
        } else {
            expectValidPrimitiveMesh(mesh, type, sanitizedLow.size);
        }

        PrimitiveParams high;
        high.segments = 1000000;
        high.polygons = 1000000;
        high.size = 1.0e30f;
        high.helper = false;
        const PrimitiveParams sanitizedHigh = sanitizePrimitiveParams(type, high);
        EXPECT_FALSE(sanitizedHigh.helper);
        EXPECT_LT(sanitizedHigh.segments, 1000000);
        EXPECT_LT(sanitizedHigh.polygons, 1000000);
        EXPECT_TRUE(std::isfinite(sanitizedHigh.size));
        EXPECT_GT(sanitizedHigh.size, 0.0f);
        EXPECT_LE(sanitizedHigh.size, 1.0e6f);

        PrimitiveParams nanSize;
        nanSize.size = std::numeric_limits<float>::quiet_NaN();
        const PrimitiveParams sanitizedNan = sanitizePrimitiveParams(type, nanSize);
        EXPECT_TRUE(std::isfinite(sanitizedNan.size));
        EXPECT_GT(sanitizedNan.size, 0.0f);
    }
}

TEST(PrimitivesTest, TypeNamesDisplayNamesAndFromNameRoundtrip) {
    struct Entry {
        PrimitiveType type;
        const char* name;
        const char* display;
        bool rounded;
    };
    const Entry entries[] = {
        {PrimitiveType::Cube, "cube", "Cube", false},
        {PrimitiveType::Sphere, "sphere", "Sphere", true},
        {PrimitiveType::Cylinder, "cylinder", "Cylinder", true},
        {PrimitiveType::Cone, "cone", "Cone", true},
        {PrimitiveType::Plane, "plane", "Plane", false},
        {PrimitiveType::Capsule, "capsule", "Capsule", true},
        {PrimitiveType::Torus, "torus", "Torus", true},
        {PrimitiveType::Empty, "empty", "Empty", false},
    };
    for (const Entry& entry : entries) {
        SCOPED_TRACE(entry.name);
        EXPECT_STREQ(primitiveTypeName(entry.type), entry.name);
        EXPECT_STREQ(primitiveDisplayName(entry.type), entry.display);
        PrimitiveType parsed = PrimitiveType::Cube;
        EXPECT_TRUE(primitiveTypeFromName(entry.name, &parsed));
        EXPECT_EQ(static_cast<int>(parsed), static_cast<int>(entry.type));
        EXPECT_EQ(primitiveIsRounded(entry.type), entry.rounded);
    }
    PrimitiveType out = PrimitiveType::Cube;
    EXPECT_FALSE(primitiveTypeFromName("", &out));
    EXPECT_FALSE(primitiveTypeFromName("not_a_primitive", &out));
    EXPECT_FALSE(primitiveTypeFromName("cubee", &out));
}

// ---------------------------------------------------------------------------
// addPrimitive
// ---------------------------------------------------------------------------

TEST(PrimitivesTest, AddPrimitiveCreatesIndependentPieceWithMetadata) {
    Model model = Model::makeDefault("prim_test");
    model.materials.clear();

    PrimitiveParams params;
    params.segments = 16;
    params.polygons = 8;
    params.size = 1.5f;
    params.helper = false;

    auto first = addPrimitive(model, PrimitiveType::Sphere, params, kInvalidPiece, "ball");
    ASSERT_TRUE(first.ok()) << joinDiagnostics(first.diagnostics);
    const PieceId firstId = *first;
    const Piece* piece = model.findPiece(firstId);
    ASSERT_NE(piece, nullptr);
    EXPECT_EQ(piece->parent, kRootPieceId);
    EXPECT_EQ(piece->name, "ball");
    EXPECT_FALSE(piece->marker);
    EXPECT_FALSE(piece->excludedFromExport);
    ASSERT_EQ(model.materials.size(), 1u);
    EXPECT_EQ(piece->material, 0);
    EXPECT_EQ(piece->primitiveType, "sphere");
    EXPECT_EQ(piece->primitiveSegments, params.segments);
    EXPECT_EQ(piece->primitivePolygons, params.polygons);
    EXPECT_FALSE(piece->mesh.empty());
    const Mesh expectedMesh = makePrimitiveMesh(PrimitiveType::Sphere, params);
    EXPECT_EQ(piece->mesh.vertices.size(), expectedMesh.vertices.size());
    EXPECT_EQ(piece->mesh.indices, expectedMesh.indices);
    const std::string firstName = piece->name;
    EXPECT_NE(std::find(model.root().children.begin(), model.root().children.end(), firstId),
              model.root().children.end());

    // Duplicate supplied name must receive a unique name.
    auto second = addPrimitive(model, PrimitiveType::Cube, params, kInvalidPiece, "ball");
    ASSERT_TRUE(second.ok()) << joinDiagnostics(second.diagnostics);
    const PieceId secondId = *second;
    const Piece* secondPiece = model.findPiece(secondId);
    ASSERT_NE(secondPiece, nullptr);
    EXPECT_NE(secondId, firstId);
    EXPECT_NE(secondPiece->name, firstName);
    EXPECT_EQ(secondPiece->parent, kRootPieceId);
    EXPECT_EQ(secondPiece->primitiveType, "cube");
    EXPECT_EQ(model.materials.size(), 1u);
    EXPECT_EQ(secondPiece->material, 0);
    const std::string secondName = secondPiece->name;

    // Empty name still produces a unique, non-empty name.
    auto third = addPrimitive(model, PrimitiveType::Plane, params, kInvalidPiece, "");
    ASSERT_TRUE(third.ok()) << joinDiagnostics(third.diagnostics);
    const PieceId thirdId = *third;
    const Piece* thirdPiece = model.findPiece(thirdId);
    ASSERT_NE(thirdPiece, nullptr);
    EXPECT_FALSE(thirdPiece->name.empty());
    EXPECT_NE(thirdPiece->name, firstName);
    EXPECT_NE(thirdPiece->name, secondName);
    EXPECT_EQ(thirdPiece->primitiveType, "plane");

    // Pieces own independent mesh data.
    const size_t secondVertexCount = model.findPiece(secondId)->mesh.vertices.size();
    const Vec3 secondFirstPosition = model.findPiece(secondId)->mesh.vertices.front().position;
    ASSERT_FALSE(model.findPiece(firstId)->mesh.vertices.empty());
    model.findPiece(firstId)->mesh.vertices.front().position.x += 10.0f;
    ASSERT_NE(model.findPiece(secondId), nullptr);
    EXPECT_EQ(model.findPiece(secondId)->mesh.vertices.size(), secondVertexCount);
    EXPECT_VEC3_NEAR(model.findPiece(secondId)->mesh.vertices.front().position, secondFirstPosition,
                     1e-6f);
}

TEST(PrimitivesTest, AddPrimitiveHelperExcludedAndEmptyMarker) {
    Model model = Model::makeDefault("helper_test");

    PrimitiveParams helperParams;
    helperParams.helper = true;
    auto helper = addPrimitive(model, PrimitiveType::Cube, helperParams, kInvalidPiece, "proxy");
    ASSERT_TRUE(helper.ok()) << joinDiagnostics(helper.diagnostics);
    const Piece* helperPiece = model.findPiece(*helper);
    ASSERT_NE(helperPiece, nullptr);
    EXPECT_TRUE(helperPiece->excludedFromExport);
    EXPECT_FALSE(helperPiece->marker);
    EXPECT_FALSE(helperPiece->mesh.empty());

    PrimitiveParams emptyParams;
    auto empty = addPrimitive(model, PrimitiveType::Empty, emptyParams, kInvalidPiece, "marker");
    ASSERT_TRUE(empty.ok()) << joinDiagnostics(empty.diagnostics);
    const Piece* emptyPiece = model.findPiece(*empty);
    ASSERT_NE(emptyPiece, nullptr);
    EXPECT_TRUE(emptyPiece->marker);
    EXPECT_TRUE(emptyPiece->mesh.empty());
    EXPECT_TRUE(emptyPiece->mesh.vertices.empty());
    EXPECT_TRUE(emptyPiece->mesh.indices.empty());
    EXPECT_EQ(emptyPiece->primitiveType, "empty");
    EXPECT_FALSE(emptyPiece->excludedFromExport);
    EXPECT_EQ(emptyPiece->parent, kRootPieceId);

    PrimitiveParams helperEmptyParams;
    helperEmptyParams.helper = true;
    auto helperEmpty =
        addPrimitive(model, PrimitiveType::Empty, helperEmptyParams, kInvalidPiece, "marker_helper");
    ASSERT_TRUE(helperEmpty.ok()) << joinDiagnostics(helperEmpty.diagnostics);
    const Piece* helperEmptyPiece = model.findPiece(*helperEmpty);
    ASSERT_NE(helperEmptyPiece, nullptr);
    EXPECT_TRUE(helperEmptyPiece->marker);
    EXPECT_TRUE(helperEmptyPiece->excludedFromExport);
    EXPECT_TRUE(helperEmptyPiece->mesh.empty());
}

TEST(PrimitivesTest, AddPrimitiveParentSelectionAndLockedParentFailure) {
    Model model = Model::makeDefault("parent_test");
    auto parentResult = addPiece(model, kRootPieceId, "parent", makeTriangleMesh(), Transform{});
    ASSERT_TRUE(parentResult.ok()) << joinDiagnostics(parentResult.diagnostics);
    const PieceId parent = *parentResult;

    EXPECT_EQ(defaultPrimitiveParent(model, parent), parent);
    EXPECT_EQ(defaultPrimitiveParent(model, kRootPieceId), kRootPieceId);
    EXPECT_EQ(defaultPrimitiveParent(model, kInvalidPiece), kRootPieceId);
    EXPECT_EQ(defaultPrimitiveParent(model, 9999u), kRootPieceId);

    PrimitiveParams params;
    params.segments = 8;
    params.polygons = 4;
    auto childResult = addPrimitive(model, PrimitiveType::Cube, params, parent, "child_cube");
    ASSERT_TRUE(childResult.ok()) << joinDiagnostics(childResult.diagnostics);
    const PieceId child = *childResult;
    const Piece* childPiece = model.findPiece(child);
    ASSERT_NE(childPiece, nullptr);
    EXPECT_EQ(childPiece->parent, parent);
    const Piece* parentPiece = model.findPiece(parent);
    ASSERT_NE(parentPiece, nullptr);
    EXPECT_NE(std::find(parentPiece->children.begin(), parentPiece->children.end(), child),
              parentPiece->children.end());

    ASSERT_TRUE(setPieceLocked(model, parent, true));
    EXPECT_EQ(defaultPrimitiveParent(model, parent), kRootPieceId);

    const size_t piecesBefore = model.pieces.size();
    const PieceId nextIdBefore = model.nextPieceId;
    const size_t parentChildrenBefore = model.findPiece(parent)->children.size();
    auto lockedResult = addPrimitive(model, PrimitiveType::Sphere, params, parent, "should_fail");
    EXPECT_FALSE(lockedResult.ok());
    EXPECT_TRUE(hasError(lockedResult.diagnostics));
    EXPECT_EQ(model.pieces.size(), piecesBefore);
    EXPECT_EQ(model.nextPieceId, nextIdBefore);
    ASSERT_NE(model.findPiece(parent), nullptr);
    EXPECT_EQ(model.findPiece(parent)->children.size(), parentChildrenBefore);

    // A missing parent falls back to root; if root is locked the add still fails
    // without mutating the model.
    ASSERT_TRUE(setPieceLocked(model, kRootPieceId, true));
    auto rootLockedResult = addPrimitive(model, PrimitiveType::Cube, params, kInvalidPiece, "no_parent");
    EXPECT_FALSE(rootLockedResult.ok());
    EXPECT_TRUE(hasError(rootLockedResult.diagnostics));
    EXPECT_EQ(model.pieces.size(), piecesBefore);
    EXPECT_EQ(model.nextPieceId, nextIdBefore);
}

// ---------------------------------------------------------------------------
// Regeneration / params / transforms
// ---------------------------------------------------------------------------

TEST(PrimitivesTest, RegeneratePreservesTransformAndLocalBoundsCenter) {
    Model model = Model::makeDefault("regen_test");
    PrimitiveParams original;
    original.segments = 8;
    original.polygons = 4;
    original.size = 2.0f;
    auto created = addPrimitive(model, PrimitiveType::Sphere, original, kInvalidPiece, "sphere_part");
    ASSERT_TRUE(created.ok()) << joinDiagnostics(created.diagnostics);
    const PieceId id = *created;

    Transform transform;
    transform.position = Vec3(3.0f, -4.0f, 5.0f);
    transform.rotation = fromEulerDegrees(Vec3(15.0f, -30.0f, 45.0f));
    transform.scale = Vec3(1.5f, 0.75f, 2.0f);
    ASSERT_TRUE(setPieceTransform(model, id, transform));

    Piece* piece = model.findPiece(id);
    ASSERT_NE(piece, nullptr);
    const Vec3 shift(1.25f, -0.5f, 2.0f);
    for (Vertex& v : piece->mesh.vertices) v.position += shift;
    const BoundingBox beforeBounds = localBounds(piece->mesh);
    ASSERT_TRUE(beforeBounds.valid);
    const size_t beforeVertices = piece->mesh.vertices.size();
    const size_t beforeTriangles = piece->mesh.triangleCount();
    const Transform beforeTransform = piece->transform;

    PrimitiveParams updated;
    updated.segments = 20;
    updated.polygons = 10;
    updated.size = 4.0f;
    ASSERT_TRUE(regeneratePrimitiveMesh(model, id, updated));

    piece = model.findPiece(id);
    ASSERT_NE(piece, nullptr);
    EXPECT_NE(piece->mesh.vertices.size(), beforeVertices);
    EXPECT_NE(piece->mesh.triangleCount(), beforeTriangles);
    EXPECT_VEC3_NEAR(piece->transform.position, beforeTransform.position, 1e-5f);
    EXPECT_TRUE(nearQuat(piece->transform.rotation, beforeTransform.rotation, 1e-5f));
    EXPECT_VEC3_NEAR(piece->transform.scale, beforeTransform.scale, 1e-5f);
    EXPECT_EQ(piece->primitiveType, "sphere");
    EXPECT_EQ(piece->primitiveSegments, updated.segments);
    EXPECT_EQ(piece->primitivePolygons, updated.polygons);

    const BoundingBox afterBounds = localBounds(piece->mesh);
    ASSERT_TRUE(afterBounds.valid);
    EXPECT_VEC3_NEAR(afterBounds.center(), beforeBounds.center(), 1e-3f);
    EXPECT_NEAR(maxAbsComponent(afterBounds.size()), updated.size, updated.size * 0.2f);
}

TEST(PrimitivesTest, RegenerateFailsForLockedNonPrimitiveAndMissingPieces) {
    Model model = Model::makeDefault("regen_fail");
    PrimitiveParams params;
    params.segments = 8;
    params.polygons = 4;
    auto primitiveResult = addPrimitive(model, PrimitiveType::Cube, params, kInvalidPiece, "cube_part");
    ASSERT_TRUE(primitiveResult.ok());
    const PieceId primitiveId = *primitiveResult;

    auto customResult = addPiece(model, kRootPieceId, "custom", makeTriangleMesh(), Transform{});
    ASSERT_TRUE(customResult.ok());
    const PieceId customId = *customResult;
    const size_t customVertices = model.findPiece(customId)->mesh.vertices.size();

    PrimitiveParams updated;
    updated.segments = 16;
    updated.polygons = 8;
    updated.size = 2.0f;
    EXPECT_FALSE(regeneratePrimitiveMesh(model, customId, updated));
    ASSERT_NE(model.findPiece(customId), nullptr);
    EXPECT_EQ(model.findPiece(customId)->mesh.vertices.size(), customVertices);

    ASSERT_TRUE(setPieceLocked(model, primitiveId, true));
    const Mesh beforeMesh = model.findPiece(primitiveId)->mesh;
    const int beforeSegments = model.findPiece(primitiveId)->primitiveSegments;
    const int beforePolygons = model.findPiece(primitiveId)->primitivePolygons;
    EXPECT_FALSE(regeneratePrimitiveMesh(model, primitiveId, updated));
    ASSERT_NE(model.findPiece(primitiveId), nullptr);
    EXPECT_EQ(model.findPiece(primitiveId)->mesh.vertices.size(), beforeMesh.vertices.size());
    EXPECT_EQ(model.findPiece(primitiveId)->mesh.indices, beforeMesh.indices);
    EXPECT_EQ(model.findPiece(primitiveId)->primitiveSegments, beforeSegments);
    EXPECT_EQ(model.findPiece(primitiveId)->primitivePolygons, beforePolygons);

    EXPECT_FALSE(regeneratePrimitiveMesh(model, 9999u, updated));
}

TEST(PrimitivesTest, ParamsForPieceReadsMetadataAndDefaults) {
    Model model = Model::makeDefault("params_test");
    PrimitiveParams params;
    params.segments = 12;
    params.polygons = 6;
    params.helper = true;
    auto primitiveResult = addPrimitive(model, PrimitiveType::Torus, params, kInvalidPiece, "torus");
    ASSERT_TRUE(primitiveResult.ok());
    const Piece* piece = model.findPiece(*primitiveResult);
    ASSERT_NE(piece, nullptr);
    const PrimitiveParams stored = primitiveParamsForPiece(*piece);
    EXPECT_EQ(stored.segments, params.segments);
    EXPECT_EQ(stored.polygons, params.polygons);
    EXPECT_TRUE(stored.helper);
    EXPECT_GT(stored.size, 0.0f);

    auto customResult = addPiece(model, kRootPieceId, "custom", makeTriangleMesh(), Transform{});
    ASSERT_TRUE(customResult.ok());
    const Piece* customPiece = model.findPiece(*customResult);
    ASSERT_NE(customPiece, nullptr);
    const PrimitiveParams defaults = primitiveParamsForPiece(*customPiece);
    EXPECT_EQ(defaults.segments, PrimitiveParams{}.segments);
    EXPECT_EQ(defaults.polygons, PrimitiveParams{}.polygons);
    EXPECT_GT(defaults.size, 0.0f);
    EXPECT_FALSE(defaults.helper);
}

TEST(PrimitivesTest, PrimitivesTransformIndependently) {
    Model model = Model::makeDefault("xform_test");
    PrimitiveParams params;
    auto firstResult = addPrimitive(model, PrimitiveType::Cube, params, kInvalidPiece, "a");
    auto secondResult = addPrimitive(model, PrimitiveType::Sphere, params, kInvalidPiece, "b");
    ASSERT_TRUE(firstResult.ok());
    ASSERT_TRUE(secondResult.ok());
    const PieceId a = *firstResult;
    const PieceId b = *secondResult;

    EXPECT_TRUE(setPiecePosition(model, a, Vec3(2.0f, 3.0f, 4.0f)));
    ASSERT_NE(model.findPiece(a), nullptr);
    ASSERT_NE(model.findPiece(b), nullptr);
    EXPECT_VEC3_NEAR(model.findPiece(a)->transform.position, Vec3(2.0f, 3.0f, 4.0f), 1e-5f);
    EXPECT_VEC3_NEAR(model.findPiece(b)->transform.position, Vec3(0.0f), 1e-5f);

    const size_t aVertices = model.findPiece(a)->mesh.vertices.size();
    const size_t bVertices = model.findPiece(b)->mesh.vertices.size();
    EXPECT_TRUE(setPiecePosition(model, b, Vec3(-1.0f, -2.0f, -3.0f)));
    ASSERT_NE(model.findPiece(a), nullptr);
    ASSERT_NE(model.findPiece(b), nullptr);
    EXPECT_VEC3_NEAR(model.findPiece(a)->transform.position, Vec3(2.0f, 3.0f, 4.0f), 1e-5f);
    EXPECT_VEC3_NEAR(model.findPiece(b)->transform.position, Vec3(-1.0f, -2.0f, -3.0f), 1e-5f);
    EXPECT_EQ(model.findPiece(a)->mesh.vertices.size(), aVertices);
    EXPECT_EQ(model.findPiece(b)->mesh.vertices.size(), bVertices);
}

} // namespace
} // namespace rme
