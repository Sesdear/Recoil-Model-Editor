#include <gtest/gtest.h>

#include "TestUtils.h"

#include "core/Geometry.h"
#include "core/Transform.h"
#include "scene/TransformOps.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace rme {
namespace {

using namespace rme::test;

std::vector<Vec3> worldPositions(const Model& model, PieceId id) {
    std::vector<Vec3> out;
    const Piece* piece = model.findPiece(id);
    if (!piece) return out;
    const Mat4 m = worldMatrix(model, id);
    out.reserve(piece->mesh.vertices.size());
    for (const Vertex& v : piece->mesh.vertices) {
        out.push_back(Vec3(m * Vec4(v.position, 1.0f)));
    }
    return out;
}

void expectPositionsNear(const std::vector<Vec3>& a, const std::vector<Vec3>& b, float eps = 1e-3f) {
    ASSERT_EQ(a.size(), b.size());
    for (size_t i = 0; i < a.size(); ++i) EXPECT_VEC3_NEAR(a[i], b[i], eps) << "vertex " << i;
}

void expectTransformsNear(const Transform& a, const Transform& b, float eps = 1e-4f) {
    EXPECT_VEC3_NEAR(a.position, b.position, eps);
    EXPECT_TRUE(nearQuat(a.rotation, b.rotation, eps));
    EXPECT_VEC3_NEAR(a.scale, b.scale, eps);
}

void expectModelsEquivalent(const Model& expected, const Model& actual) {
    ASSERT_EQ(actual.pieces.size(), expected.pieces.size());
    for (size_t i = 0; i < expected.pieces.size(); ++i) {
        const Piece& e = expected.pieces[i];
        const Piece& a = actual.pieces[i];
        EXPECT_EQ(a.id, e.id);
        EXPECT_EQ(a.name, e.name);
        EXPECT_EQ(a.parent, e.parent);
        EXPECT_EQ(a.children, e.children);
        EXPECT_EQ(a.material, e.material);
        EXPECT_EQ(a.visible, e.visible);
        EXPECT_EQ(a.locked, e.locked);
        EXPECT_EQ(a.marker, e.marker);
        EXPECT_EQ(static_cast<int>(a.collision.type), static_cast<int>(e.collision.type));
        EXPECT_EQ(static_cast<int>(a.collision.axis), static_cast<int>(e.collision.axis));
        EXPECT_VEC3_NEAR(a.collision.scales, e.collision.scales, 1e-5f);
        EXPECT_VEC3_NEAR(a.collision.offsets, e.collision.offsets, 1e-5f);
        expectTransformsNear(a.transform, e.transform, 1e-5f);
        EXPECT_VEC3_NEAR(a.restOriginLocal, e.restOriginLocal, 1e-5f);
        ASSERT_EQ(a.mesh.vertices.size(), e.mesh.vertices.size());
        ASSERT_EQ(a.mesh.indices, e.mesh.indices);
        for (size_t v = 0; v < e.mesh.vertices.size(); ++v) {
            EXPECT_VEC3_NEAR(a.mesh.vertices[v].position, e.mesh.vertices[v].position, 1e-5f);
            EXPECT_VEC3_NEAR(a.mesh.vertices[v].normal, e.mesh.vertices[v].normal, 1e-5f);
            EXPECT_TRUE(nearVec2(a.mesh.vertices[v].uv, e.mesh.vertices[v].uv, 1e-5f));
        }
    }
}

std::unordered_map<PieceId, Mat4> allWorldMatrices(const Model& model) {
    std::unordered_map<PieceId, Mat4> out;
    for (PieceId id : preorderPieces(model)) out.emplace(id, worldMatrix(model, id));
    return out;
}

void expectWorldMatricesNear(const std::unordered_map<PieceId, Mat4>& expected, const Model& model,
                             const std::unordered_set<PieceId>& ignore = {}, float eps = 3e-3f) {
    for (const auto& [id, matrix] : expected) {
        if (ignore.count(id) != 0) continue;
        EXPECT_TRUE(nearMat4(worldMatrix(model, id), matrix, eps)) << "piece " << id;
    }
}

Mat4 rotationAbout(const Vec3& center, const Vec3& axis, float angle) {
    const Quat q = glm::angleAxis(angle, glm::normalize(axis));
    const Mat4 r = glm::mat4_cast(q);
    return glm::translate(Mat4(1.0f), center) * r * glm::translate(Mat4(1.0f), -center);
}

Mesh makeUnevenMesh() {
    Mesh m;
    m.vertices = {
        makeVertex({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f}),
        makeVertex({3.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {1.0f, 0.0f}),
        makeVertex({0.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 1.0f}),
        makeVertex({5.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f}),
        makeVertex({6.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {1.0f, 0.0f}),
        makeVertex({5.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 1.0f}),
    };
    m.indices = {0, 1, 2, 3, 4, 5};
    return m;
}

struct PivotRig {
    Model model;
    PieceId a = kInvalidPiece;
    PieceId b = kInvalidPiece;
    PieceId c = kInvalidPiece;
    Transform aTransform;
    Transform bTransform;
    Vec3 aInitialWorldPivot{0.0f};
};

PivotRig makePivotRig() {
    PivotRig rig;
    rig.model = Model::makeDefault("unit");
    rig.model.root().name = "root";
    rig.model.root().transform = Transform{Vec3(1.0f, -2.0f, 0.5f),
                                           fromEulerDegrees(Vec3(10.0f, 35.0f, -20.0f)),
                                           Vec3(2.0f, 1.5f, 0.75f)};
    rig.aTransform = Transform{Vec3(0.5f, 1.0f, -0.25f),
                               fromEulerDegrees(Vec3(10.0f, 40.0f, -15.0f)),
                               Vec3(1.5f, 0.75f, 2.0f)};
    rig.a = addTestPiece(rig.model, kRootPieceId, "a", makeQuadMesh(2.0f, 1.0f), rig.aTransform, 0);
    Piece& pa = *rig.model.findPiece(rig.a);
    pa.restOriginLocal = Vec3(0.25f, -0.5f, 0.75f);
    pa.collision.type = CollisionType::Box;
    pa.collision.scales = Vec3(2.0f, 1.0f, 1.5f);
    pa.collision.offsets = Vec3(0.2f, -0.3f, 0.4f);
    rig.bTransform = Transform{Vec3(1.0f, 0.5f, -0.3f),
                               fromEulerDegrees(Vec3(0.0f, 25.0f, 30.0f)),
                               Vec3(2.0f, 1.5f, 0.5f)};
    rig.b = addTestPiece(rig.model, rig.a, "b", makeTriangleMesh(), rig.bTransform, 0);
    rig.c = addTestPiece(rig.model, rig.b, "c", makeQuadMesh(1.0f, 2.0f),
                         Transform{Vec3(-0.2f, 0.8f, 0.6f),
                                   fromEulerDegrees(Vec3(-15.0f, 0.0f, 40.0f)),
                                   Vec3(0.5f, 1.25f, 2.0f)},
                         0);
    rig.aInitialWorldPivot = worldPivot(rig.model, rig.a);
    return rig;
}

Vec3 localShiftForNewPivot(const Model& model, PieceId id, const Vec3& newWorldPivot) {
    const Piece* piece = model.findPiece(id);
    Transform current = piece->transform;
    // Match the implementation's normalized rotation.
    current.rotation = glm::normalize(current.rotation);
    const Mat4 parent = parentWorldMatrix(model, id);
    const Vec3 newPosition(glm::inverse(parent) * Vec4(newWorldPivot, 1.0f));
    const Mat3 linear(transformMatrix(current));
    return glm::inverse(linear) * (current.position - newPosition);
}

// ---------------------------------------------------------------------------
// Single-piece pivot operations with hierarchy
// ---------------------------------------------------------------------------

TEST(PivotTransformTest, PivotMovePreservesRotatedScaledParentSubtree) {
    PivotRig rig = makePivotRig();
    Model& model = rig.model;
    const PieceId a = rig.a;
    const PieceId b = rig.b;
    const PieceId c = rig.c;

    const auto beforeMatrices = allWorldMatrices(model);
    const auto beforePositionsA = worldPositions(model, a);
    const auto beforePositionsB = worldPositions(model, b);
    const auto beforePositionsC = worldPositions(model, c);
    const Transform beforeA = model.findPiece(a)->transform;
    const Transform beforeB = model.findPiece(b)->transform;
    const Transform beforeC = model.findPiece(c)->transform;
    const Vec3 beforeRest = model.findPiece(a)->restOriginLocal;
    const Vec3 beforeOffset = model.findPiece(a)->collision.offsets;
    const std::vector<Vertex> beforeVertices = model.findPiece(a)->mesh.vertices;

    const Vec3 target(2.5f, -0.75f, 1.25f);
    const Vec3 deltaLocal = localShiftForNewPivot(model, a, target);
    ASSERT_TRUE(setWorldPivotKeepGeometry(model, a, target));

    EXPECT_VEC3_NEAR(worldPivot(model, a), target, 1e-3f);
    expectWorldMatricesNear(beforeMatrices, model, {a});
    for (int col = 0; col < 3; ++col) {
        for (int row = 0; row < 3; ++row) {
            EXPECT_NEAR(worldMatrix(model, a)[col][row], beforeMatrices.at(a)[col][row], 1e-3f);
        }
    }
    expectPositionsNear(worldPositions(model, a), beforePositionsA);
    expectPositionsNear(worldPositions(model, b), beforePositionsB);
    expectPositionsNear(worldPositions(model, c), beforePositionsC);

    EXPECT_TRUE(nearQuat(model.findPiece(a)->transform.rotation, beforeA.rotation, 1e-4f));
    EXPECT_VEC3_NEAR(model.findPiece(a)->transform.scale, beforeA.scale, 1e-4f);
    for (size_t i = 0; i < beforeVertices.size(); ++i) {
        EXPECT_VEC3_NEAR(model.findPiece(a)->mesh.vertices[i].position,
                         beforeVertices[i].position + deltaLocal, 1e-3f);
        EXPECT_VEC3_NEAR(model.findPiece(a)->mesh.vertices[i].normal,
                         beforeVertices[i].normal, 1e-5f);
        EXPECT_TRUE(nearVec2(model.findPiece(a)->mesh.vertices[i].uv,
                             beforeVertices[i].uv, 1e-6f));
    }
    EXPECT_VEC3_NEAR(model.findPiece(a)->restOriginLocal, beforeRest + deltaLocal, 1e-4f);
    EXPECT_VEC3_NEAR(model.findPiece(a)->collision.offsets, beforeOffset + deltaLocal, 1e-4f);

    // Direct child keeps its world matrix and rotation/scale; its local position
    // absorbs the pivot shift. Grandchild is untouched locally and in world.
    EXPECT_TRUE(nearQuat(model.findPiece(b)->transform.rotation, beforeB.rotation, 1e-4f));
    EXPECT_VEC3_NEAR(model.findPiece(b)->transform.scale, beforeB.scale, 1e-4f);
    EXPECT_VEC3_NEAR(model.findPiece(b)->transform.position,
                     beforeB.position + deltaLocal, 1e-3f);
    EXPECT_VEC3_NEAR(model.findPiece(c)->transform.position, beforeC.position, 1e-6f);
    EXPECT_TRUE(nearQuat(model.findPiece(c)->transform.rotation, beforeC.rotation, 1e-5f));
    EXPECT_VEC3_NEAR(model.findPiece(c)->transform.scale, beforeC.scale, 1e-5f);

    // movePivotKeepGeometry applies the same invariant with a world delta.
    const auto beforeMatrices2 = allWorldMatrices(model);
    const auto beforePositionsA2 = worldPositions(model, a);
    const Vec3 worldDelta(0.4f, -0.2f, 0.6f);
    const Vec3 expectedPivot2 = worldPivot(model, a) + worldDelta;
    const Vec3 deltaLocal2 = localShiftForNewPivot(model, a, expectedPivot2);
    const Vec3 restBefore2 = model.findPiece(a)->restOriginLocal;
    const Vec3 offsetBefore2 = model.findPiece(a)->collision.offsets;
    ASSERT_TRUE(movePivotKeepGeometry(model, a, worldDelta));

    EXPECT_VEC3_NEAR(worldPivot(model, a), expectedPivot2, 1e-3f);
    expectWorldMatricesNear(beforeMatrices2, model, {a});
    expectPositionsNear(worldPositions(model, a), beforePositionsA2);
    expectPositionsNear(worldPositions(model, b), beforePositionsB);
    expectPositionsNear(worldPositions(model, c), beforePositionsC);
    EXPECT_VEC3_NEAR(model.findPiece(a)->restOriginLocal, restBefore2 + deltaLocal2, 1e-4f);
    EXPECT_VEC3_NEAR(model.findPiece(a)->collision.offsets, offsetBefore2 + deltaLocal2, 1e-4f);
}

TEST(PivotTransformTest, PresetsResetVertexKeepChildrenAndGeometry) {
    PivotRig rig = makePivotRig();
    Model& model = rig.model;
    Piece& aPiece = *model.findPiece(rig.a);
    aPiece.mesh = makeUnevenMesh();
    aPiece.mesh.indices = {0, 1, 2, 3, 4, 5};
    const PieceId a = rig.a;
    const PieceId b = rig.b;
    const PieceId c = rig.c;

    // Explicit expected local weighted centroid for makeUnevenMesh:
    // area1 = 1.5, centroid (1, 1/3, 0); area2 = 0.5, centroid (16/3, 1/3, 0).
    const Vec3 expectedLocalGeometryCenter((1.5f * 1.0f + 0.5f * (16.0f / 3.0f)) / 2.0f,
                                           1.0f / 3.0f, 0.0f);
    const Vec3 expectedGeometryCenter =
        Vec3(worldMatrix(model, a) * Vec4(expectedLocalGeometryCenter, 1.0f));
    EXPECT_VEC3_NEAR(pieceGeometryCenterWorld(model, a), expectedGeometryCenter, 1e-3f);
    const Vec3 expectedReset =
        Vec3(worldMatrix(model, a) * Vec4(model.findPiece(a)->restOriginLocal, 1.0f));

    ASSERT_TRUE(setWorldPivotKeepGeometry(model, a, Vec3(2.0f, -1.0f, 0.5f)));
    const auto geometrySnapshot = allWorldMatrices(model);
    const auto geometryA = worldPositions(model, a);
    const auto geometryB = worldPositions(model, b);
    const auto geometryC = worldPositions(model, c);
    const Vec3 expectedBoundsCenter = pieceBoundsCenterWorld(model, a);
    const Vec3 expectedParentOrigin = pieceParentOriginWorld(model, a);

    EXPECT_TRUE(applyPivotPreset(model, a, PivotPreset::GeometryCenter));
    EXPECT_VEC3_NEAR(worldPivot(model, a), expectedGeometryCenter, 1e-3f);
    expectWorldMatricesNear(geometrySnapshot, model, {a});
    expectPositionsNear(worldPositions(model, a), geometryA);
    expectPositionsNear(worldPositions(model, b), geometryB);
    expectPositionsNear(worldPositions(model, c), geometryC);

    EXPECT_TRUE(applyPivotPreset(model, a, PivotPreset::BoundsCenter));
    EXPECT_VEC3_NEAR(worldPivot(model, a), expectedBoundsCenter, 1e-3f);
    expectWorldMatricesNear(geometrySnapshot, model, {a});
    expectPositionsNear(worldPositions(model, a), geometryA);
    expectPositionsNear(worldPositions(model, b), geometryB);
    expectPositionsNear(worldPositions(model, c), geometryC);

    EXPECT_TRUE(applyPivotPreset(model, a, PivotPreset::ParentOrigin));
    EXPECT_VEC3_NEAR(worldPivot(model, a), expectedParentOrigin, 1e-3f);
    EXPECT_VEC3_NEAR(expectedParentOrigin, worldPivot(model, kRootPieceId), 1e-4f);
    expectWorldMatricesNear(geometrySnapshot, model, {a});
    expectPositionsNear(worldPositions(model, b), geometryB);
    expectPositionsNear(worldPositions(model, c), geometryC);

    EXPECT_TRUE(applyPivotPreset(model, a, PivotPreset::WorldOrigin));
    EXPECT_VEC3_NEAR(worldPivot(model, a), Vec3(0.0f), 1e-3f);
    expectWorldMatricesNear(geometrySnapshot, model, {a});
    expectPositionsNear(worldPositions(model, a), geometryA);
    expectPositionsNear(worldPositions(model, b), geometryB);
    expectPositionsNear(worldPositions(model, c), geometryC);

    // Reset restores the original tracked rest origin world position.
    EXPECT_TRUE(resetPivot(model, a));
    EXPECT_VEC3_NEAR(worldPivot(model, a), expectedReset, 1e-3f);
    expectWorldMatricesNear(geometrySnapshot, model, {a});
    expectPositionsNear(worldPositions(model, b), geometryB);
    expectPositionsNear(worldPositions(model, c), geometryC);

    // Vertex pivot: target is the world position of the selected local vertex.
    const uint32_t vertexIndex = 4;
    const Vec3 vertexLocal = model.findPiece(a)->mesh.vertices[vertexIndex].position;
    const Vec3 expectedVertexWorld = Vec3(worldMatrix(model, a) * Vec4(vertexLocal, 1.0f));
    EXPECT_TRUE(setPivotToVertex(model, a, vertexIndex));
    EXPECT_VEC3_NEAR(worldPivot(model, a), expectedVertexWorld, 1e-3f);
    expectWorldMatricesNear(geometrySnapshot, model, {a});
    expectPositionsNear(worldPositions(model, a), geometryA);
    expectPositionsNear(worldPositions(model, b), geometryB);
    expectPositionsNear(worldPositions(model, c), geometryC);
    EXPECT_FALSE(setPivotToVertex(model, a, 999));
    expectWorldMatricesNear(geometrySnapshot, model, {a});

    // Reset after vertex pivot returns to the original rest origin.
    EXPECT_TRUE(resetPivot(model, a));
    EXPECT_VEC3_NEAR(worldPivot(model, a), expectedReset, 1e-3f);
    expectWorldMatricesNear(geometrySnapshot, model, {a});
}

TEST(PivotTransformTest, MultiPivotOperationsAreAtomicAndPreserveSubtrees) {
    PivotRig rig = makePivotRig();
    Model& model = rig.model;
    const PieceId a = rig.a;
    const PieceId b = rig.b;
    const PieceId c = rig.c;
    const PieceId sibling = addTestPiece(model, kRootPieceId, "sibling", makeTriangleMesh(),
                                         Transform{Vec3(-2.0f, 0.5f, 1.0f),
                                                   fromEulerDegrees(Vec3(0.0f, 20.0f, 5.0f)),
                                                   Vec3(1.5f, 1.0f, 0.5f)},
                                         0);
    model.findPiece(sibling)->restOriginLocal = Vec3(0.1f, 0.2f, -0.3f);

    const auto matricesBefore = allWorldMatrices(model);
    const auto positionsA = worldPositions(model, a);
    const auto positionsB = worldPositions(model, b);
    const auto positionsC = worldPositions(model, c);
    const auto positionsSibling = worldPositions(model, sibling);
    const Vec3 targetA = worldPivot(model, a);
    const Vec3 targetSibling = worldPivot(model, sibling);
    const Vec3 expectedGeometryA = pieceGeometryCenterWorld(model, a);
    const Vec3 expectedGeometrySibling = pieceGeometryCenterWorld(model, sibling);
    const Vec3 expectedParentOriginSibling = pieceParentOriginWorld(model, sibling);

    // Duplicate ids are deduplicated; both pivots move by the same world delta.
    const Vec3 delta(0.3f, -0.4f, 0.2f);
    ASSERT_TRUE(movePivotsKeepGeometry(model, {a, sibling, a}, delta));
    EXPECT_VEC3_NEAR(worldPivot(model, a), targetA + delta, 1e-3f);
    EXPECT_VEC3_NEAR(worldPivot(model, sibling), targetSibling + delta, 1e-3f);
    expectWorldMatricesNear(matricesBefore, model, {a, sibling});
    expectPositionsNear(worldPositions(model, a), positionsA);
    expectPositionsNear(worldPositions(model, b), positionsB);
    expectPositionsNear(worldPositions(model, c), positionsC);
    expectPositionsNear(worldPositions(model, sibling), positionsSibling);

    ASSERT_TRUE(applyPivotPresetToPieces(model, {a, sibling}, PivotPreset::GeometryCenter));
    EXPECT_VEC3_NEAR(worldPivot(model, a), expectedGeometryA, 1e-3f);
    EXPECT_VEC3_NEAR(worldPivot(model, sibling), expectedGeometrySibling, 1e-3f);
    expectWorldMatricesNear(matricesBefore, model, {a, sibling});
    expectPositionsNear(worldPositions(model, a), positionsA);
    expectPositionsNear(worldPositions(model, b), positionsB);
    expectPositionsNear(worldPositions(model, c), positionsC);
    expectPositionsNear(worldPositions(model, sibling), positionsSibling);

    ASSERT_TRUE(applyPivotPresetToPieces(model, {a, sibling}, PivotPreset::ParentOrigin));
    EXPECT_VEC3_NEAR(worldPivot(model, a), worldPivot(model, kRootPieceId), 1e-3f);
    EXPECT_VEC3_NEAR(worldPivot(model, sibling), expectedParentOriginSibling, 1e-3f);
    expectWorldMatricesNear(matricesBefore, model, {a, sibling});
    expectPositionsNear(worldPositions(model, b), positionsB);
    expectPositionsNear(worldPositions(model, c), positionsC);

    ASSERT_TRUE(applyPivotPresetToPieces(model, {a, sibling}, PivotPreset::BoundsCenter));
    EXPECT_VEC3_NEAR(worldPivot(model, a), pieceBoundsCenterWorld(model, a), 1e-3f);
    EXPECT_VEC3_NEAR(worldPivot(model, sibling), pieceBoundsCenterWorld(model, sibling), 1e-3f);
    expectWorldMatricesNear(matricesBefore, model, {a, sibling});

    // Empty/invalid selections reject atomically.
    const Model snapshot = model;
    EXPECT_FALSE(movePivotsKeepGeometry(model, {}, delta));
    expectModelsEquivalent(snapshot, model);
    EXPECT_FALSE(movePivotsKeepGeometry(model, {999}, delta));
    expectModelsEquivalent(snapshot, model);
    EXPECT_FALSE(applyPivotPresetToPieces(model, {}, PivotPreset::WorldOrigin));
    expectModelsEquivalent(snapshot, model);
    EXPECT_FALSE(applyPivotPresetToPieces(model, {999}, PivotPreset::WorldOrigin));
    expectModelsEquivalent(snapshot, model);
    EXPECT_FALSE(movePivotsKeepGeometry(model, {a}, Vec3(std::numeric_limits<float>::quiet_NaN(),
                                                        0.0f, 0.0f)));
    expectModelsEquivalent(snapshot, model);
}

TEST(PivotTransformTest, LockedChildAndFailuresRollBackAtomically) {
    PivotRig rig = makePivotRig();
    Model& model = rig.model;
    const PieceId a = rig.a;
    const PieceId b = rig.b;
    model.findPiece(b)->locked = true;

    const Model snapshot = model;
    EXPECT_FALSE(setWorldPivotKeepGeometry(model, a, Vec3(3.0f, 2.0f, 1.0f)));
    expectModelsEquivalent(snapshot, model);
    EXPECT_FALSE(movePivotKeepGeometry(model, a, Vec3(1.0f, 0.0f, 0.0f)));
    expectModelsEquivalent(snapshot, model);
    EXPECT_FALSE(movePivotsKeepGeometry(model, {a}, Vec3(1.0f, 0.0f, 0.0f)));
    expectModelsEquivalent(snapshot, model);
    EXPECT_FALSE(applyPivotPreset(model, a, PivotPreset::BoundsCenter));
    expectModelsEquivalent(snapshot, model);
    EXPECT_FALSE(applyPivotPresetToPieces(model, {a}, PivotPreset::GeometryCenter));
    expectModelsEquivalent(snapshot, model);
    EXPECT_FALSE(resetPivot(model, a));
    expectModelsEquivalent(snapshot, model);
    EXPECT_FALSE(setPivotToVertex(model, a, 0));
    expectModelsEquivalent(snapshot, model);

    model.findPiece(b)->locked = false;
    model.findPiece(a)->locked = true;
    const Model lockedSnapshot = model;
    EXPECT_FALSE(setWorldPivotKeepGeometry(model, a, Vec3(1.0f, 1.0f, 1.0f)));
    expectModelsEquivalent(lockedSnapshot, model);
    EXPECT_FALSE(movePivotsKeepGeometry(model, {a}, Vec3(1.0f, 0.0f, 0.0f)));
    expectModelsEquivalent(lockedSnapshot, model);
    EXPECT_FALSE(applyPivotPresetToPieces(model, {a}, PivotPreset::WorldOrigin));
    expectModelsEquivalent(lockedSnapshot, model);
    EXPECT_FALSE(resetPivot(model, a));
    expectModelsEquivalent(lockedSnapshot, model);
    model.findPiece(a)->locked = false;

    // Singular parent cannot be inverted; disabled/missing/NaN targets fail.
    model.findPiece(kRootPieceId)->transform.scale = Vec3(0.0f, 1.0f, 1.0f);
    const Model singularSnapshot = model;
    EXPECT_FALSE(setWorldPivotKeepGeometry(model, a, Vec3(1.0f, 1.0f, 1.0f)));
    expectModelsEquivalent(singularSnapshot, model);
    EXPECT_FALSE(applyPivotPresetToPieces(model, {a}, PivotPreset::ParentOrigin));
    expectModelsEquivalent(singularSnapshot, model);

    model = snapshot;
    const Model goodSnapshot = model;
    EXPECT_FALSE(setWorldPivotKeepGeometry(model, 999, Vec3(0.0f)));
    EXPECT_FALSE(setWorldPivotKeepGeometry(
        model, a, Vec3(std::numeric_limits<float>::infinity(), 0.0f, 0.0f)));
    EXPECT_FALSE(movePivotKeepGeometry(model, a, Vec3(0.0f, std::numeric_limits<float>::quiet_NaN(), 0.0f)));
    expectModelsEquivalent(goodSnapshot, model);
}

TEST(PivotTransformTest, ApplyAndMirrorTrackRestOrigin) {
    Model model = Model::makeDefault("unit");
    model.root().name = "root";
    const Transform original{Vec3(1.0f, 2.0f, 3.0f), fromEulerDegrees(Vec3(20.0f, -30.0f, 15.0f)),
                             Vec3(1.5f, 2.0f, 0.5f)};
    const PieceId id = addTestPiece(model, kRootPieceId, "piece", makeTriangleMesh(), original, 0);
    Piece& piece = *model.findPiece(id);
    piece.restOriginLocal = Vec3(0.25f, -0.5f, 1.0f);
    const Vec3 restBefore = piece.restOriginLocal;
    const std::vector<Vertex> verticesBefore = piece.mesh.vertices;
    const Mat3 linear(transformMatrix(original));
    const Vec3 expectedRest = linear * restBefore;
    const Vec3 oldWorldRest = Vec3(worldMatrix(model, id) * Vec4(restBefore, 1.0f));

    auto result = applyPieceTransform(model, id);
    ASSERT_TRUE(result.ok) << result.error;
    EXPECT_VEC3_NEAR(piece.restOriginLocal, expectedRest, 1e-3f);
    EXPECT_VEC3_NEAR(Vec3(worldMatrix(model, id) * Vec4(piece.restOriginLocal, 1.0f)),
                     oldWorldRest, 1e-3f);
    for (size_t i = 0; i < verticesBefore.size(); ++i) {
        EXPECT_VEC3_NEAR(piece.mesh.vertices[i].position,
                         linear * verticesBefore[i].position, 1e-3f);
    }
    // Moving pivot afterwards and resetting restores the baked rest origin; the
    // rest origin becomes the new local zero.
    ASSERT_TRUE(setWorldPivotKeepGeometry(model, id, Vec3(4.0f, -2.0f, 1.0f)));
    EXPECT_TRUE(resetPivot(model, id));
    EXPECT_VEC3_NEAR(piece.restOriginLocal, Vec3(0.0f), 3e-3f);
    EXPECT_VEC3_NEAR(worldPivot(model, id), oldWorldRest, 3e-3f);

    // Mirror flips the rest origin component together with vertex positions.
    const PieceId mirrorId = addTestPiece(model, kRootPieceId, "mirror", makeTriangleMesh());
    Piece& mirror = *model.findPiece(mirrorId);
    mirror.restOriginLocal = Vec3(0.25f, -0.5f, 0.75f);
    const std::vector<Vertex> mirrorBefore = mirror.mesh.vertices;
    EXPECT_TRUE(mirrorPieceGeometry(model, mirrorId, Axis::X));
    EXPECT_VEC3_NEAR(mirror.restOriginLocal, Vec3(-0.25f, -0.5f, 0.75f), 1e-6f);
    for (size_t i = 0; i < mirrorBefore.size(); ++i) {
        EXPECT_NEAR(mirror.mesh.vertices[i].position.x, -mirrorBefore[i].position.x, 1e-6f);
        EXPECT_NEAR(mirror.mesh.vertices[i].position.y, mirrorBefore[i].position.y, 1e-6f);
        EXPECT_NEAR(mirror.mesh.vertices[i].position.z, mirrorBefore[i].position.z, 1e-6f);
        EXPECT_NEAR(mirror.mesh.vertices[i].normal.x, -mirrorBefore[i].normal.x, 1e-6f);
    }
    EXPECT_TRUE(mirrorPieceGeometry(model, mirrorId, Axis::Z));
    EXPECT_VEC3_NEAR(mirror.restOriginLocal, Vec3(-0.25f, -0.5f, -0.75f), 1e-6f);
    EXPECT_TRUE(mirrorPieceGeometry(model, mirrorId, Axis::Y));
    EXPECT_VEC3_NEAR(mirror.restOriginLocal, Vec3(-0.25f, 0.5f, -0.75f), 1e-6f);
}

TEST(PivotTransformTest, GeometryAndBoundsHelpersFallbacks) {
    Model model = Model::makeDefault("unit");
    model.root().name = "root";
    model.root().transform = Transform{Vec3(1.0f, 2.0f, 3.0f),
                                       fromEulerDegrees(Vec3(0.0f, 30.0f, 0.0f)),
                                       Vec3(2.0f, 1.5f, 0.5f)};
    const Transform t{Vec3(0.5f, -1.0f, 2.0f), fromEulerDegrees(Vec3(10.0f, 20.0f, 30.0f)),
                      Vec3(1.0f, 2.0f, 1.5f)};
    const PieceId id = addTestPiece(model, kRootPieceId, "uneven", makeUnevenMesh(), t, 0);
    const Vec3 localWeighted(2.0833333f, 1.0f / 3.0f, 0.0f);
    const Vec3 expectedGeometry = Vec3(worldMatrix(model, id) * Vec4(localWeighted, 1.0f));
    EXPECT_VEC3_NEAR(pieceGeometryCenterWorld(model, id), expectedGeometry, 1e-3f);
    const Vec3 expectedBounds = Vec3(worldMatrix(model, id) * Vec4(3.0f, 0.5f, 0.0f, 1.0f));
    EXPECT_VEC3_NEAR(pieceBoundsCenterWorld(model, id), expectedBounds, 1e-3f);
    EXPECT_VEC3_NEAR(pieceParentOriginWorld(model, id), worldPivot(model, kRootPieceId), 1e-4f);
    EXPECT_VEC3_NEAR(pieceParentOriginWorld(model, kRootPieceId), Vec3(0.0f), 1e-6f);

    // Degenerate triangles fall back to the vertex average.
    Mesh degenerate;
    degenerate.vertices = {
        makeVertex({0.0f, 0.0f, 0.0f}), makeVertex({1.0f, 0.0f, 0.0f}),
        makeVertex({2.0f, 0.0f, 0.0f}),
    };
    degenerate.indices = {0, 1, 2};
    const PieceId degId = addTestPiece(model, kRootPieceId, "degenerate", degenerate, t, 0);
    const Vec3 degExpected = Vec3(worldMatrix(model, degId) * Vec4(1.0f, 0.0f, 0.0f, 1.0f));
    EXPECT_VEC3_NEAR(pieceGeometryCenterWorld(model, degId), degExpected, 1e-3f);
    EXPECT_VEC3_NEAR(pieceBoundsCenterWorld(model, degId),
                     Vec3(worldMatrix(model, degId) * Vec4(1.0f, 0.0f, 0.0f, 1.0f)), 1e-3f);

    // Empty marker falls back to the current world pivot.
    const PieceId marker = addTestPiece(model, kRootPieceId, "marker", Mesh{},
                                        Transform{Vec3(1.0f, 2.0f, 3.0f),
                                                  fromEulerDegrees(Vec3(0.0f, 45.0f, 0.0f)),
                                                  Vec3(1.0f)},
                                        -1, true);
    EXPECT_VEC3_NEAR(pieceGeometryCenterWorld(model, marker), worldPivot(model, marker), 1e-3f);
    EXPECT_VEC3_NEAR(pieceBoundsCenterWorld(model, marker), worldPivot(model, marker), 1e-3f);
}

// ---------------------------------------------------------------------------
// Multi-selection transform math
// ---------------------------------------------------------------------------

struct SelectionRig {
    Model model;
    PieceId a = kInvalidPiece;
    PieceId d = kInvalidPiece;
    PieceId c = kInvalidPiece;
    PieceId e = kInvalidPiece;
};

SelectionRig makeSelectionRig() {
    SelectionRig rig;
    rig.model = Model::makeDefault("unit");
    rig.model.root().name = "root";
    rig.model.root().transform = Transform{Vec3(1.0f, 0.0f, -1.0f),
                                           fromEulerDegrees(Vec3(0.0f, 35.0f, 0.0f)),
                                           Vec3(2.0f, 2.0f, 2.0f)};
    rig.a = addTestPiece(rig.model, kRootPieceId, "a", makeQuadMesh(2.0f, 1.0f),
                         Transform{Vec3(1.0f, 0.5f, 0.0f), fromEulerDegrees(Vec3(0.0f, 20.0f, 10.0f)),
                                   Vec3(1.5f, 1.0f, 2.0f)},
                         0);
    rig.d = addTestPiece(rig.model, rig.a, "d", makeTriangleMesh(),
                         Transform{Vec3(0.5f, 0.2f, 1.0f), fromEulerDegrees(Vec3(15.0f, 0.0f, 25.0f)),
                                   Vec3(2.0f, 1.5f, 1.0f)},
                         0);
    rig.c = addTestPiece(rig.model, kRootPieceId, "c", makeQuadMesh(1.0f, 2.0f),
                         Transform{Vec3(-1.0f, 1.0f, 2.0f), fromEulerDegrees(Vec3(0.0f, -30.0f, 0.0f)),
                                   Vec3(1.0f, 2.0f, 1.0f)},
                         0);
    rig.e = addTestPiece(rig.model, rig.a, "e", makeTriangleMesh(),
                         Transform{Vec3(0.2f, 0.7f, -0.4f), fromEulerDegrees(Vec3(0.0f, 0.0f, 10.0f)),
                                   Vec3(1.0f, 1.0f, 1.0f)},
                         0);
    return rig;
}

const std::vector<PieceId>& selectedIds(const SelectionRig& rig, std::vector<PieceId>& storage) {
    storage = {rig.a, rig.d, rig.c};
    return storage;
}

TEST(PivotTransformTest, RotationModesMatchWorldFormulas) {
    const Vec3 axis(0.25f, 0.8f, -0.5f);
    const float angle = 0.7f;
    const Vec3 axisNorm = glm::normalize(axis);
    const Mat4 R = glm::mat4_cast(glm::angleAxis(angle, axisNorm));
    const RotationMode modes[] = {RotationMode::IndividualOrigins, RotationMode::MedianPoint,
                                  RotationMode::ActiveObject, RotationMode::WorldOrigin};

    for (RotationMode mode : modes) {
        SCOPED_TRACE(static_cast<int>(mode));
        SelectionRig rig = makeSelectionRig();
        Model& model = rig.model;
        std::vector<PieceId> idsStorage;
        const std::vector<PieceId>& ids = selectedIds(rig, idsStorage);
        const PieceId active = rig.d;

        const auto oldMatrices = allWorldMatrices(model);
        const auto oldPositionsA = worldPositions(model, rig.a);
        const auto oldPositionsD = worldPositions(model, rig.d);
        const auto oldPositionsC = worldPositions(model, rig.c);
        const auto oldPositionsE = worldPositions(model, rig.e);
        const Transform oldLocalD = model.findPiece(rig.d)->transform;
        const Transform oldLocalETransform = model.findPiece(rig.e)->transform;
        const Model snapshot = model;

        Vec3 expectedCenter(0.0f);
        if (mode == RotationMode::MedianPoint) {
            expectedCenter = (Vec3(oldMatrices.at(rig.a)[3]) + Vec3(oldMatrices.at(rig.d)[3]) +
                              Vec3(oldMatrices.at(rig.c)[3])) /
                             3.0f;
        } else if (mode == RotationMode::ActiveObject) {
            expectedCenter = Vec3(oldMatrices.at(active)[3]);
        } else if (mode == RotationMode::IndividualOrigins) {
            expectedCenter = Vec3(oldMatrices.at(active)[3]);
        }
        EXPECT_VEC3_NEAR(selectionRotationCenter(model, ids, active, mode), expectedCenter, 1e-3f);

        std::vector<PieceTransformChange> changes;
        std::string error;
        ASSERT_TRUE(computeSelectionRotate(model, ids, active, mode, axis, angle, changes, &error))
            << error;
        EXPECT_TRUE(error.empty());
        expectModelsEquivalent(snapshot, model); // compute must not mutate
        ASSERT_EQ(changes.size(), ids.size());
        std::unordered_set<PieceId> changedIds;
        for (const auto& change : changes) changedIds.insert(change.id);
        EXPECT_EQ(changedIds.size(), ids.size());
        for (PieceId id : ids) EXPECT_EQ(changedIds.count(id), 1u);

        ASSERT_TRUE(applyTransformChanges(model, changes));

        const Mat4 sharedM = rotationAbout(expectedCenter, axis, angle);
        for (PieceId id : ids) {
            Mat4 expectedWorld;
            if (mode == RotationMode::IndividualOrigins) {
                const Vec3 ownPivot = Vec3(oldMatrices.at(id)[3]);
                expectedWorld = rotationAbout(ownPivot, axis, angle) * oldMatrices.at(id);
                EXPECT_VEC3_NEAR(worldPivot(model, id), ownPivot, 1e-3f);
                const Mat3 expectedLinear = Mat3(R) * Mat3(oldMatrices.at(id));
                const Mat3 actualLinear = Mat3(worldMatrix(model, id));
                for (int col = 0; col < 3; ++col) {
                    for (int row = 0; row < 3; ++row) {
                        EXPECT_NEAR(actualLinear[col][row], expectedLinear[col][row], 2e-3f);
                    }
                }
            } else {
                expectedWorld = sharedM * oldMatrices.at(id);
            }
            EXPECT_TRUE(nearMat4(worldMatrix(model, id), expectedWorld, 2e-3f)) << "piece " << id;
        }

        // Unselected child follows its selected parent rigidly via local matrix.
        const Mat4 oldLocalEMatrix = localMatrix(*snapshot.findPiece(rig.e));
        const Mat4 expectedEWorld =
            (mode == RotationMode::IndividualOrigins
                 ? rotationAbout(Vec3(oldMatrices.at(rig.a)[3]), axis, angle) * oldMatrices.at(rig.a)
                 : sharedM * oldMatrices.at(rig.a)) *
            oldLocalEMatrix;
        EXPECT_TRUE(nearMat4(worldMatrix(model, rig.e), expectedEWorld, 2e-3f));
        expectTransformsNear(model.findPiece(rig.e)->transform, oldLocalETransform, 1e-4f);

        if (mode != RotationMode::IndividualOrigins) {
            // Selected parent+child share the common rigid world delta, so the
            // child's local transform is unchanged (no double transform).
            expectTransformsNear(model.findPiece(rig.d)->transform, oldLocalD, 1e-3f);
        } else {
            // Individual origins: child pivot stays fixed and world orientation
            // rotates once; its local transform compensates the parent rotation.
            EXPECT_VEC3_NEAR(worldPivot(model, rig.d), Vec3(oldMatrices.at(rig.d)[3]), 1e-3f);
        }
        if (mode == RotationMode::ActiveObject) {
            EXPECT_VEC3_NEAR(worldPivot(model, active), expectedCenter, 1e-3f);
        }
        if (mode == RotationMode::MedianPoint) {
            const Vec3 newCenter = selectionRotationCenter(model, ids, active, mode);
            EXPECT_VEC3_NEAR(newCenter, expectedCenter, 1e-3f);
        }
        if (mode == RotationMode::WorldOrigin) {
            EXPECT_VEC3_NEAR(selectionRotationCenter(model, ids, active, mode), Vec3(0.0f), 1e-6f);
        }
        // Geometry world positions of selected pieces match their transformed
        // vertices (sanity against accidental mesh edits).
        EXPECT_EQ(worldPositions(model, rig.a).size(), oldPositionsA.size());
        EXPECT_EQ(worldPositions(model, rig.d).size(), oldPositionsD.size());
        EXPECT_EQ(worldPositions(model, rig.c).size(), oldPositionsC.size());
        EXPECT_EQ(worldPositions(model, rig.e).size(), oldPositionsE.size());
    }

    // ActiveObject falls back deterministically to the first selected piece.
    {
        SelectionRig rig = makeSelectionRig();
        std::vector<PieceId> idsStorage;
        const std::vector<PieceId>& ids = selectedIds(rig, idsStorage);
        const Vec3 firstPivot = worldPivot(rig.model, ids.front());
        EXPECT_VEC3_NEAR(selectionRotationCenter(rig.model, ids, kInvalidPiece,
                                                 RotationMode::ActiveObject),
                         firstPivot, 1e-4f);
        const Vec3 notSelectedActive = worldPivot(rig.model, rig.e);
        EXPECT_NE(notSelectedActive, firstPivot);
        std::vector<PieceTransformChange> changes;
        std::string error;
        EXPECT_TRUE(computeSelectionRotate(rig.model, ids, rig.e, RotationMode::ActiveObject,
                                           Vec3(0.0f, 0.0f, 1.0f), 0.5f, changes, &error))
            << error;
    }
}

TEST(PivotTransformTest, RotationFailuresAreAtomicAndReportErrors) {
    SelectionRig rig = makeSelectionRig();
    Model& model = rig.model;
    std::vector<PieceId> idsStorage;
    const std::vector<PieceId>& ids = selectedIds(rig, idsStorage);
    std::vector<PieceTransformChange> changes;
    std::string error;

    Model snapshot = model;
    EXPECT_FALSE(computeSelectionRotate(model, {}, rig.a, RotationMode::WorldOrigin,
                                        Vec3(0.0f, 0.0f, 1.0f), 1.0f, changes, &error));
    EXPECT_FALSE(error.empty());
    EXPECT_TRUE(changes.empty());
    expectModelsEquivalent(snapshot, model);

    error.clear();
    EXPECT_FALSE(computeSelectionRotate(model, {999}, rig.a, RotationMode::WorldOrigin,
                                        Vec3(0.0f, 0.0f, 1.0f), 1.0f, changes, &error));
    EXPECT_FALSE(error.empty());
    EXPECT_TRUE(changes.empty());

    error.clear();
    EXPECT_FALSE(computeSelectionRotate(model, ids, rig.a, RotationMode::WorldOrigin,
                                        Vec3(0.0f, 0.0f, 0.0f), 1.0f, changes, &error));
    EXPECT_FALSE(error.empty());
    EXPECT_TRUE(changes.empty());

    error.clear();
    EXPECT_FALSE(computeSelectionRotate(model, ids, rig.a, RotationMode::WorldOrigin,
                                        Vec3(std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f),
                                        1.0f, changes, &error));
    EXPECT_FALSE(error.empty());
    error.clear();
    EXPECT_FALSE(computeSelectionRotate(model, ids, rig.a, RotationMode::WorldOrigin,
                                        Vec3(0.0f, 0.0f, 1.0f),
                                        std::numeric_limits<float>::quiet_NaN(), changes, &error));
    EXPECT_FALSE(error.empty());

    model.findPiece(rig.c)->locked = true;
    snapshot = model;
    error.clear();
    EXPECT_FALSE(computeSelectionRotate(model, ids, rig.a, RotationMode::MedianPoint,
                                        Vec3(0.0f, 0.0f, 1.0f), 1.0f, changes, &error));
    EXPECT_FALSE(error.empty());
    EXPECT_TRUE(changes.empty());
    expectModelsEquivalent(snapshot, model);
    model.findPiece(rig.c)->locked = false;

    // Non-uniformly scaled parent + non-axis-aligned world rotation introduces
    // local shear that TRS cannot represent; reject atomically.
    Model shearModel = Model::makeDefault("shear");
    shearModel.root().name = "root";
    shearModel.root().transform = Transform{Vec3(0.0f), Quat(1.0f, 0.0f, 0.0f, 0.0f),
                                            Vec3(2.0f, 1.0f, 1.0f)};
    const PieceId child = addTestPiece(shearModel, kRootPieceId, "child", makeQuadMesh(),
                                       Transform{Vec3(1.0f, 0.0f, 0.0f)}, 0);
    const Model shearSnapshot = shearModel;
    changes.clear();
    error.clear();
    EXPECT_FALSE(computeSelectionRotate(shearModel, {child}, kInvalidPiece,
                                        RotationMode::WorldOrigin, Vec3(0.0f, 0.0f, 1.0f),
                                        kPi / 4.0f, changes, &error));
    EXPECT_FALSE(error.empty());
    EXPECT_TRUE(changes.empty());
    expectModelsEquivalent(shearSnapshot, shearModel);
}

TEST(PivotTransformTest, SelectionMoveFormulasAndFailures) {
    SelectionRig rig = makeSelectionRig();
    Model& model = rig.model;
    std::vector<PieceId> idsStorage;
    const std::vector<PieceId>& ids = selectedIds(rig, idsStorage);
    const auto oldMatrices = allWorldMatrices(model);
    const Transform oldLocalD = model.findPiece(rig.d)->transform;
    const Transform oldLocalE = model.findPiece(rig.e)->transform;
    Model snapshot = model;
    const Vec3 delta(0.5f, -0.25f, 1.0f);
    const Mat4 moveMatrix = glm::translate(Mat4(1.0f), delta);

    std::vector<PieceTransformChange> changes;
    std::string error;
    ASSERT_TRUE(computeSelectionMove(model, {rig.a, rig.d, rig.c, rig.a}, delta, changes, &error))
        << error;
    expectModelsEquivalent(snapshot, model);
    ASSERT_EQ(changes.size(), ids.size());
    ASSERT_TRUE(applyTransformChanges(model, changes));

    for (PieceId id : ids) {
        EXPECT_TRUE(nearMat4(worldMatrix(model, id), moveMatrix * oldMatrices.at(id), 2e-3f));
    }
    EXPECT_TRUE(nearMat4(worldMatrix(model, rig.e), moveMatrix * oldMatrices.at(rig.e), 2e-3f));
    expectTransformsNear(model.findPiece(rig.d)->transform, oldLocalD, 1e-3f);
    expectTransformsNear(model.findPiece(rig.e)->transform, oldLocalE, 1e-4f);

    // Moving a child under a non-uniformly scaled/rotated parent works: only
    // translation is conjugated, never shear.
    Model scaleParent = Model::makeDefault("scale_parent");
    scaleParent.root().name = "root";
    scaleParent.root().transform = Transform{Vec3(1.0f, 2.0f, 3.0f),
                                             fromEulerDegrees(Vec3(10.0f, 25.0f, -15.0f)),
                                             Vec3(2.0f, 1.0f, 0.5f)};
    const PieceId child = addTestPiece(scaleParent, kRootPieceId, "child", makeTriangleMesh(),
                                       Transform{Vec3(0.2f, 0.4f, 0.6f),
                                                 fromEulerDegrees(Vec3(0.0f, 15.0f, 0.0f)),
                                                 Vec3(1.0f, 2.0f, 1.0f)},
                                       0);
    const Mat4 childOldWorld = worldMatrix(scaleParent, child);
    changes.clear();
    ASSERT_TRUE(computeSelectionMove(scaleParent, {child}, Vec3(-1.0f, 0.5f, 2.0f), changes, &error))
        << error;
    ASSERT_TRUE(applyTransformChanges(scaleParent, changes));
    EXPECT_TRUE(nearMat4(worldMatrix(scaleParent, child),
                         glm::translate(Mat4(1.0f), Vec3(-1.0f, 0.5f, 2.0f)) * childOldWorld,
                         2e-3f));

    // Failures leave model and output untouched.
    Model bad = rig.model;
    snapshot = bad;
    changes.clear();
    error.clear();
    EXPECT_FALSE(computeSelectionMove(bad, {}, delta, changes, &error));
    EXPECT_FALSE(error.empty());
    EXPECT_FALSE(computeSelectionMove(bad, {999}, delta, changes, &error));
    EXPECT_FALSE(computeSelectionMove(
        bad, ids, Vec3(std::numeric_limits<float>::infinity(), 0.0f, 0.0f), changes, &error));
    EXPECT_TRUE(changes.empty());
    expectModelsEquivalent(snapshot, bad);
    bad.findPiece(rig.a)->locked = true;
    snapshot = bad;
    EXPECT_FALSE(computeSelectionMove(bad, ids, delta, changes, &error));
    EXPECT_TRUE(changes.empty());
    expectModelsEquivalent(snapshot, bad);
}

TEST(PivotTransformTest, SelectionScaleFormulaBasisNormalizationAndFailures) {
    const Quat basisQuat =
        glm::angleAxis(0.6f, glm::normalize(Vec3(1.0f, 1.0f, 0.5f)));
    const Mat3 basis = glm::mat3_cast(basisQuat);

    Model model = Model::makeDefault("unit");
    model.root().name = "root";
    model.root().transform = Transform{Vec3(0.5f, -1.0f, 0.25f),
                                       Quat(1.0f, 0.0f, 0.0f, 0.0f),
                                       Vec3(2.0f, 2.0f, 2.0f)};
    const PieceId a = addTestPiece(model, kRootPieceId, "a", makeQuadMesh(),
                                   Transform{Vec3(1.0f, 0.5f, 0.0f), basisQuat,
                                             Vec3(1.0f, 1.0f, 1.0f)},
                                   0);
    const PieceId d = addTestPiece(model, a, "d", makeTriangleMesh(),
                                   Transform{Vec3(0.5f, 0.2f, 1.0f),
                                             Quat(1.0f, 0.0f, 0.0f, 0.0f),
                                             Vec3(1.0f, 1.0f, 1.0f)},
                                   0);
    const PieceId c = addTestPiece(model, kRootPieceId, "c", makeQuadMesh(),
                                   Transform{Vec3(-1.0f, 1.0f, 2.0f), basisQuat,
                                             Vec3(1.0f, 1.0f, 1.0f)},
                                   0);
    const PieceId e = addTestPiece(model, a, "e", makeTriangleMesh(),
                                   Transform{Vec3(0.2f, 0.7f, -0.4f),
                                             Quat(1.0f, 0.0f, 0.0f, 0.0f),
                                             Vec3(1.0f, 1.0f, 1.0f)},
                                   0);
    const std::vector<PieceId> ids = {a, d, c};
    const auto oldMatrices = allWorldMatrices(model);
    const Transform oldLocalD = model.findPiece(d)->transform;
    const Transform oldLocalE = model.findPiece(e)->transform;
    const Model snapshot = model;

    const Vec3 center(1.0f, -0.5f, 2.0f);
    Mat3 unnormalizedBasis = basis;
    unnormalizedBasis[0] *= 3.0f;
    unnormalizedBasis[1] *= 0.25f;
    unnormalizedBasis[2] *= 2.0f;
    const Vec3 factors(1.5f, 0.5f, 2.0f);
    Mat3 diag(0.0f);
    diag[0][0] = factors.x;
    diag[1][1] = factors.y;
    diag[2][2] = factors.z;
    const Mat3 linear = basis * diag * glm::transpose(basis); // orthonormal basis inverse
    Mat4 scaleMatrix(1.0f);
    for (int col = 0; col < 3; ++col) {
        for (int row = 0; row < 3; ++row) scaleMatrix[col][row] = linear[col][row];
    }
    scaleMatrix[3] = Vec4(center - linear * center, 1.0f);
    const Mat4 expectedM = scaleMatrix;

    std::vector<PieceTransformChange> changes;
    std::string error;
    ASSERT_TRUE(computeSelectionScale(model, ids, center, unnormalizedBasis, factors, changes, &error))
        << error;
    expectModelsEquivalent(snapshot, model);
    ASSERT_EQ(changes.size(), ids.size());
    ASSERT_TRUE(applyTransformChanges(model, changes));
    for (PieceId id : ids) {
        EXPECT_TRUE(nearMat4(worldMatrix(model, id), expectedM * oldMatrices.at(id), 3e-3f));
    }
    EXPECT_TRUE(nearMat4(worldMatrix(model, e), expectedM * oldMatrices.at(e), 3e-3f));
    expectTransformsNear(model.findPiece(d)->transform, oldLocalD, 1e-3f);
    expectTransformsNear(model.findPiece(e)->transform, oldLocalE, 1e-4f);

    Model bad = snapshot;
    changes.clear();
    error.clear();
    EXPECT_FALSE(computeSelectionScale(bad, {}, center, basis, factors, changes, &error));
    EXPECT_FALSE(error.empty());
    EXPECT_FALSE(computeSelectionScale(bad, {999}, center, basis, factors, changes, &error));
    EXPECT_FALSE(computeSelectionScale(bad, ids, center, basis, Vec3(1.0f, 0.0f, 1.0f),
                                       changes, &error));
    EXPECT_FALSE(error.empty());
    EXPECT_FALSE(computeSelectionScale(bad, ids, center, basis,
                                       Vec3(1.0f, std::numeric_limits<float>::quiet_NaN(), 1.0f),
                                       changes, &error));
    EXPECT_FALSE(computeSelectionScale(bad, ids, Vec3(std::numeric_limits<float>::infinity(), 0.0f, 0.0f),
                                       basis, factors, changes, &error));
    Mat3 degenerateBasis = basis;
    degenerateBasis[1] = Vec3(0.0f);
    EXPECT_FALSE(computeSelectionScale(bad, ids, center, degenerateBasis, factors, changes, &error));
    EXPECT_TRUE(changes.empty());
    expectModelsEquivalent(snapshot, bad);
    bad.findPiece(c)->locked = true;
    const Model lockedSnapshot = bad;
    EXPECT_FALSE(computeSelectionScale(bad, ids, center, basis, factors, changes, &error));
    EXPECT_TRUE(changes.empty());
    expectModelsEquivalent(lockedSnapshot, bad);

    // World scale in axes misaligned with a rotated parent introduces shear in
    // local TRS; reject atomically.
    Model shearModel = Model::makeDefault("scale_shear");
    shearModel.root().name = "root";
    shearModel.root().transform = Transform{Vec3(0.0f), fromEulerDegrees(Vec3(0.0f, 30.0f, 0.0f)),
                                            Vec3(2.0f, 2.0f, 2.0f)};
    const PieceId shearChild = addTestPiece(shearModel, kRootPieceId, "child", makeQuadMesh());
    const Model shearSnapshot = shearModel;
    changes.clear();
    error.clear();
    EXPECT_FALSE(computeSelectionScale(shearModel, {shearChild}, Vec3(0.0f), Mat3(1.0f),
                                        Vec3(2.0f, 1.0f, 1.0f), changes, &error));
    EXPECT_FALSE(error.empty());
    EXPECT_TRUE(changes.empty());
    expectModelsEquivalent(shearSnapshot, shearModel);
}

TEST(PivotTransformTest, ApplyTransformChangesValidatesAtomically) {
    Model model = Model::makeDefault("unit");
    model.root().name = "root";
    const PieceId a = addTestPiece(model, kRootPieceId, "a", makeTriangleMesh(), {}, 0);
    const PieceId b = addTestPiece(model, kRootPieceId, "b", makeTriangleMesh(), {}, 0);

    Transform validA;
    validA.position = Vec3(1.0f, 2.0f, 3.0f);
    validA.rotation = Quat(0.0f, 0.0f, 0.0f, 2.0f); // non-normalized, valid
    validA.scale = Vec3(2.0f, 1.0f, 0.5f);
    ASSERT_TRUE(applyTransformChanges(model, {{a, validA}}));
    EXPECT_VEC3_NEAR(model.findPiece(a)->transform.position, validA.position, 1e-6f);
    EXPECT_NEAR(glm::length(model.findPiece(a)->transform.rotation), 1.0f, 1e-5f);
    EXPECT_VEC3_NEAR(model.findPiece(a)->transform.scale, validA.scale, 1e-6f);

    const Model snapshot = model;
    Transform validB;
    validB.position = Vec3(-1.0f, 0.0f, 2.0f);
    validB.rotation = Quat(1.0f, 0.0f, 0.0f, 0.0f);
    EXPECT_FALSE(applyTransformChanges(model, {{b, validB}, {999, Transform{}}}));
    expectModelsEquivalent(snapshot, model);

    Transform zeroScale = validB;
    zeroScale.scale = Vec3(1.0f, 0.0f, 1.0f);
    EXPECT_FALSE(applyTransformChanges(model, {{b, validB}, {a, zeroScale}}));
    expectModelsEquivalent(snapshot, model);

    Transform zeroRotation = validB;
    zeroRotation.rotation = Quat(0.0f, 0.0f, 0.0f, 0.0f);
    EXPECT_FALSE(applyTransformChanges(model, {{b, validB}, {a, zeroRotation}}));
    expectModelsEquivalent(snapshot, model);

    Transform nanPosition = validB;
    nanPosition.position.x = std::numeric_limits<float>::quiet_NaN();
    EXPECT_FALSE(applyTransformChanges(model, {{b, validB}, {a, nanPosition}}));
    expectModelsEquivalent(snapshot, model);

    model.findPiece(b)->locked = true;
    const Model lockedSnapshot = model;
    EXPECT_FALSE(applyTransformChanges(model, {{a, validB}, {b, validB}}));
    expectModelsEquivalent(lockedSnapshot, model);
    model.findPiece(b)->locked = false;

    EXPECT_TRUE(applyTransformChanges(model, {}));
    EXPECT_TRUE(applyTransformChanges(model, {{a, validB}, {b, validB}}));
    expectTransformsNear(model.findPiece(a)->transform, validB, 1e-5f);
    expectTransformsNear(model.findPiece(b)->transform, validB, 1e-5f);
}

} // namespace
} // namespace rme
