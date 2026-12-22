#include <gtest/gtest.h>

#include "TestUtils.h"
#include "core/Geometry.h"
#include "core/Transform.h"
#include "renderer/MoveSnap.h"
#include "renderer/SnapTargets.h"
#include "scene/SceneOps.h"
#include "scene/TransformOps.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>
#include <unordered_map>
#include <vector>

namespace rme::renderer {
namespace {

using namespace rme::test;

Model makeSnapModel(PieceId& a, PieceId& b, PieceId& child) {
    a = kInvalidPiece;
    b = kInvalidPiece;
    child = kInvalidPiece;
    Model model = Model::makeDefault("snap_unit");
    model.root().mesh = makeTriangleMesh();
    model.root().material = 0;

    Transform transformA;
    transformA.position = Vec3(0.35f, 2.0f, 0.5f);
    auto resultA = addPiece(model, kRootPieceId, "piece_a", makeTriangleMesh(), transformA);
    EXPECT_TRUE(resultA.ok());
    if (!resultA.ok()) return model;
    a = *resultA;

    Transform transformB;
    transformB.position = Vec3(-1.25f, -0.75f, 1.5f);
    auto resultB = addPiece(model, kRootPieceId, "piece_b", makeQuadMesh(), transformB);
    EXPECT_TRUE(resultB.ok());
    if (!resultB.ok()) return model;
    b = *resultB;

    Transform transformChild;
    transformChild.position = Vec3(0.2f, 0.3f, 0.0f);
    auto resultChild = addPiece(model, a, "piece_a_child", makeTriangleMesh(), transformChild);
    EXPECT_TRUE(resultChild.ok());
    if (!resultChild.ok()) return model;
    child = *resultChild;
    return model;
}

const PieceTransformChange* findChange(const std::vector<PieceTransformChange>& changes,
                                       PieceId id) {
    for (const PieceTransformChange& change : changes) {
        if (change.id == id) return &change;
    }
    return nullptr;
}

TEST(SnapTargetsTest, SnappedSelectionMoveAxisXIsRelativeToStart) {
    PieceId a = kInvalidPiece;
    PieceId b = kInvalidPiece;
    PieceId child = kInvalidPiece;
    Model model = makeSnapModel(a, b, child);
    ASSERT_NE(a, kInvalidPiece);
    ASSERT_NE(b, kInvalidPiece);
    ASSERT_NE(child, kInvalidPiece);

    const Mat3 identity(1.0f);
    std::vector<PieceTransformChange> out;
    std::string error;
    ASSERT_TRUE(computeSnappedSelectionMove(model, {a, b}, Vec3(0.6f, 0.0f, 0.0f), identity,
                                            MoveConstraint::AxisX, 1.0f, &out, &error))
        << error;
    ASSERT_EQ(out.size(), 2u);
    const PieceTransformChange* changeA = findChange(out, a);
    const PieceTransformChange* changeB = findChange(out, b);
    ASSERT_NE(changeA, nullptr);
    ASSERT_NE(changeB, nullptr);
    EXPECT_EQ(findChange(out, child), nullptr);

    // Delta 0.6 snaps to +1 relative to the fractional start (not absolute snap).
    EXPECT_VEC3_NEAR(changeA->transform.position, Vec3(1.35f, 2.0f, 0.5f), 1e-4f);
    EXPECT_VEC3_NEAR(changeB->transform.position, Vec3(-0.25f, -0.75f, 1.5f), 1e-4f);
    EXPECT_TRUE(isIdentityRotation(changeA->transform.rotation, 1e-5f));
    EXPECT_VEC3_NEAR(changeA->transform.scale, Vec3(1.0f), 1e-5f);

    ASSERT_TRUE(applyTransformChanges(model, out));
    const Piece* pieceA = model.findPiece(a);
    const Piece* pieceB = model.findPiece(b);
    const Piece* pieceChild = model.findPiece(child);
    ASSERT_NE(pieceA, nullptr);
    ASSERT_NE(pieceB, nullptr);
    ASSERT_NE(pieceChild, nullptr);
    EXPECT_VEC3_NEAR(pieceA->transform.position, Vec3(1.35f, 2.0f, 0.5f), 1e-4f);
    EXPECT_VEC3_NEAR(pieceB->transform.position, Vec3(-0.25f, -0.75f, 1.5f), 1e-4f);
    EXPECT_EQ(pieceA->parent, kRootPieceId);
    EXPECT_EQ(pieceB->parent, kRootPieceId);
    EXPECT_EQ(pieceChild->parent, a);
    EXPECT_NE(std::find(pieceA->children.begin(), pieceA->children.end(), child),
              pieceA->children.end());
    EXPECT_EQ(model.root().children, (std::vector<PieceId>{a, b}));
    EXPECT_VEC3_NEAR(pieceChild->transform.position, Vec3(0.2f, 0.3f, 0.0f), 1e-5f);
    EXPECT_EQ(pieceChild->mesh.vertices.size(), 3u);
}

TEST(SnapTargetsTest, SnappedSelectionMovePlaneXYAndFree) {
    const Mat3 identity(1.0f);

    {
        PieceId a = kInvalidPiece;
        PieceId b = kInvalidPiece;
        PieceId child = kInvalidPiece;
        Model model = makeSnapModel(a, b, child);
        ASSERT_NE(a, kInvalidPiece);
        ASSERT_NE(b, kInvalidPiece);
        std::vector<PieceTransformChange> out;
        ASSERT_TRUE(computeSnappedSelectionMove(model, {a, b}, Vec3(0.6f, -0.6f, 1.7f), identity,
                                                MoveConstraint::PlaneXY, 1.0f, &out));
        ASSERT_EQ(out.size(), 2u);
        const PieceTransformChange* changeA = findChange(out, a);
        const PieceTransformChange* changeB = findChange(out, b);
        ASSERT_NE(changeA, nullptr);
        ASSERT_NE(changeB, nullptr);
        EXPECT_VEC3_NEAR(changeA->transform.position, Vec3(1.35f, 1.0f, 0.5f), 1e-4f);
        EXPECT_VEC3_NEAR(changeB->transform.position, Vec3(-0.25f, -1.75f, 1.5f), 1e-4f);
    }

    {
        PieceId a = kInvalidPiece;
        PieceId b = kInvalidPiece;
        PieceId child = kInvalidPiece;
        Model model = makeSnapModel(a, b, child);
        ASSERT_NE(a, kInvalidPiece);
        ASSERT_NE(b, kInvalidPiece);
        std::vector<PieceTransformChange> out;
        ASSERT_TRUE(computeSnappedSelectionMove(model, {a, b}, Vec3(0.6f, 0.4f, -0.6f), identity,
                                                MoveConstraint::Free, 1.0f, &out));
        ASSERT_EQ(out.size(), 2u);
        const PieceTransformChange* changeA = findChange(out, a);
        const PieceTransformChange* changeB = findChange(out, b);
        ASSERT_NE(changeA, nullptr);
        ASSERT_NE(changeB, nullptr);
        EXPECT_VEC3_NEAR(changeA->transform.position, Vec3(1.35f, 2.0f, -0.5f), 1e-4f);
        EXPECT_VEC3_NEAR(changeB->transform.position, Vec3(-0.25f, -0.75f, 0.5f), 1e-4f);
    }
}

TEST(SnapTargetsTest, SnappedSelectionMoveFailsForLockedPiece) {
    PieceId a = kInvalidPiece;
    PieceId b = kInvalidPiece;
    PieceId child = kInvalidPiece;
    Model model = makeSnapModel(a, b, child);
    ASSERT_NE(a, kInvalidPiece);
    ASSERT_NE(b, kInvalidPiece);
    ASSERT_TRUE(setPieceLocked(model, a, true));

    std::vector<PieceTransformChange> out;
    std::string error;
    EXPECT_FALSE(computeSnappedSelectionMove(model, {a, b}, Vec3(0.6f, 0.0f, 0.0f),
                                             Mat3(1.0f), MoveConstraint::AxisX, 1.0f, &out,
                                             &error));
    EXPECT_TRUE(out.empty());
    ASSERT_NE(model.findPiece(a), nullptr);
    ASSERT_NE(model.findPiece(b), nullptr);
    EXPECT_VEC3_NEAR(model.findPiece(a)->transform.position, Vec3(0.35f, 2.0f, 0.5f), 1e-5f);
    EXPECT_VEC3_NEAR(model.findPiece(b)->transform.position, Vec3(-1.25f, -0.75f, 1.5f), 1e-5f);
}

TEST(SnapTargetsTest, SnappedPivotChangesOffsetAllPivotsAndPreserveRelativePositions) {
    const std::vector<PieceId> ids = {2u, 3u, 4u};
    const std::unordered_map<PieceId, Vec3> starts = {
        {2u, Vec3(0.35f, 1.2f, -0.4f)},
        {3u, Vec3(-2.55f, 0.0f, 3.1f)},
        {4u, Vec3(4.05f, 2.2f, 0.5f)},
    };
    std::vector<PiecePivotChange> out;
    std::string error;
    ASSERT_TRUE(computeSnappedPivotChanges(ids, starts, Vec3(0.6f, -0.4f, 0.3f), Mat3(1.0f),
                                           MoveConstraint::Free, 1.0f, &out, &error))
        << error;
    ASSERT_EQ(out.size(), 3u);
    const Vec3 snappedDelta(1.0f, 0.0f, 0.0f);
    for (const PiecePivotChange& change : out) {
        const auto it = starts.find(change.piece);
        ASSERT_NE(it, starts.end()) << change.piece;
        EXPECT_VEC3_NEAR(change.worldPivot, it->second + snappedDelta, 1e-4f);
    }

    auto pivotFor = [&out](PieceId id) -> Vec3 {
        for (const PiecePivotChange& change : out) {
            if (change.piece == id) return change.worldPivot;
        }
        return Vec3(0.0f);
    };
    for (PieceId x : ids) {
        for (PieceId y : ids) {
            EXPECT_VEC3_NEAR(pivotFor(x) - pivotFor(y), starts.at(x) - starts.at(y), 1e-4f);
        }
    }
}

TEST(SnapTargetsTest, SnappedPivotChangesFailsForMissingStartEntry) {
    const std::vector<PieceId> ids = {2u, 3u};
    const std::unordered_map<PieceId, Vec3> starts = {
        {2u, Vec3(0.35f, 0.0f, 0.0f)},
    };
    std::vector<PiecePivotChange> out;
    std::string error;
    EXPECT_FALSE(computeSnappedPivotChanges(ids, starts, Vec3(0.6f, 0.0f, 0.0f), Mat3(1.0f),
                                            MoveConstraint::Free, 1.0f, &out, &error));
    EXPECT_TRUE(out.empty());
}

TEST(SnapTargetsTest, SnappedCollisionMoveUnitIdentityAndFields) {
    CollisionVolume start;
    start.type = CollisionType::Cylinder;
    start.axis = Axis::Z;
    start.scales = Vec3(2.0f, 3.0f, 4.0f);
    start.offsets = Vec3(0.5f, -0.25f, 1.0f);

    CollisionVolume out;
    std::string error;
    ASSERT_TRUE(computeSnappedCollisionMove(start, Vec3(0.6f, -0.6f, 1.6f), Mat3(1.0f),
                                            Mat3(1.0f), MoveConstraint::PlaneXY, 1.0f, &out,
                                            &error))
        << error;
    EXPECT_EQ(static_cast<int>(out.type), static_cast<int>(start.type));
    EXPECT_EQ(static_cast<int>(out.axis), static_cast<int>(start.axis));
    EXPECT_VEC3_NEAR(out.scales, start.scales, 1e-5f);
    EXPECT_VEC3_NEAR(out.offsets, start.offsets + Vec3(1.0f, -1.0f, 0.0f), 1e-4f);

    ASSERT_TRUE(computeSnappedCollisionMove(start, Vec3(0.6f, -0.6f, 1.6f), Mat3(1.0f),
                                            Mat3(1.0f), MoveConstraint::Free, 1.0f, &out,
                                            &error));
    EXPECT_EQ(static_cast<int>(out.type), static_cast<int>(start.type));
    EXPECT_EQ(static_cast<int>(out.axis), static_cast<int>(start.axis));
    EXPECT_VEC3_NEAR(out.scales, start.scales, 1e-5f);
    EXPECT_VEC3_NEAR(out.offsets, start.offsets + Vec3(1.0f, -1.0f, 2.0f), 1e-4f);
}

TEST(SnapTargetsTest, SnappedCollisionMoveAppliesInverseOwnerLinear) {
    CollisionVolume start;
    start.type = CollisionType::Box;
    start.axis = Axis::Y;
    start.scales = Vec3(1.0f, 2.0f, 3.0f);
    start.offsets = Vec3(0.0f, 0.5f, -1.0f);

    // Owner world scale 2 -> local delta is halved.
    CollisionVolume out;
    std::string error;
    ASSERT_TRUE(computeSnappedCollisionMove(start, Vec3(0.6f, 0.0f, 0.0f), Mat3(0.5f),
                                            Mat3(1.0f), MoveConstraint::Free, 1.0f, &out,
                                            &error));
    EXPECT_VEC3_NEAR(out.offsets, start.offsets + Vec3(0.5f, 0.0f, 0.0f), 1e-4f);
    EXPECT_VEC3_NEAR(out.scales, start.scales, 1e-5f);
    EXPECT_EQ(static_cast<int>(out.type), static_cast<int>(CollisionType::Box));
    EXPECT_EQ(static_cast<int>(out.axis), static_cast<int>(Axis::Y));

    // Rotated inverse linear (owner rotated +90 degrees around Z).
    const Mat3 invOwnerLinear =
        Mat3(glm::rotate(Mat4(1.0f), -kPi * 0.5f, Vec3(0.0f, 0.0f, 1.0f)));
    ASSERT_TRUE(computeSnappedCollisionMove(start, Vec3(0.6f, 0.0f, 0.0f), invOwnerLinear,
                                            Mat3(1.0f), MoveConstraint::AxisX, 1.0f, &out,
                                            &error));
    const Vec3 expectedLocalDelta = invOwnerLinear * Vec3(1.0f, 0.0f, 0.0f);
    EXPECT_GT(glm::length(expectedLocalDelta - Vec3(1.0f, 0.0f, 0.0f)), 0.5f);
    EXPECT_VEC3_NEAR(out.offsets, start.offsets + expectedLocalDelta, 1e-4f);
    EXPECT_VEC3_NEAR(out.scales, start.scales, 1e-5f);
    EXPECT_EQ(static_cast<int>(out.type), static_cast<int>(start.type));
    EXPECT_EQ(static_cast<int>(out.axis), static_cast<int>(start.axis));
}

TEST(SnapTargetsTest, SnappedCollisionMoveRejectsNonFiniteInput) {
    CollisionVolume start;
    start.type = CollisionType::Cylinder;
    start.axis = Axis::X;
    start.scales = Vec3(1.0f, 2.0f, 3.0f);
    start.offsets = Vec3(0.5f, -0.25f, 1.0f);

    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    CollisionVolume out;
    std::string error;

    EXPECT_FALSE(computeSnappedCollisionMove(start, Vec3(nan, 0.0f, 0.0f), Mat3(1.0f),
                                             Mat3(1.0f), MoveConstraint::Free, 1.0f, &out,
                                             &error));
    EXPECT_FALSE(computeSnappedCollisionMove(start, Vec3(0.0f, inf, 0.0f), Mat3(1.0f),
                                             Mat3(1.0f), MoveConstraint::Free, 1.0f, &out,
                                             &error));

    CollisionVolume badOffsets = start;
    badOffsets.offsets.x = nan;
    EXPECT_FALSE(computeSnappedCollisionMove(badOffsets, Vec3(0.6f, 0.0f, 0.0f), Mat3(1.0f),
                                             Mat3(1.0f), MoveConstraint::Free, 1.0f, &out,
                                             &error));

    CollisionVolume badScales = start;
    badScales.scales.z = inf;
    EXPECT_FALSE(computeSnappedCollisionMove(badScales, Vec3(0.6f, 0.0f, 0.0f), Mat3(1.0f),
                                             Mat3(1.0f), MoveConstraint::Free, 1.0f, &out,
                                             &error));

    Mat3 badInverse(1.0f);
    badInverse[0][0] = nan;
    EXPECT_FALSE(computeSnappedCollisionMove(start, Vec3(0.6f, 0.0f, 0.0f), badInverse,
                                             Mat3(1.0f), MoveConstraint::Free, 1.0f, &out,
                                             &error));

    Mat3 badBasis(1.0f);
    badBasis[1][1] = inf;
    EXPECT_FALSE(computeSnappedCollisionMove(start, Vec3(0.6f, 0.0f, 0.0f), Mat3(1.0f),
                                             badBasis, MoveConstraint::Free, 1.0f, &out,
                                             &error));
}

} // namespace
} // namespace rme::renderer
