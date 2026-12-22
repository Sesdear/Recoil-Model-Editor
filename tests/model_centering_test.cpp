#include <gtest/gtest.h>

#include "TestUtils.h"

#include "animation/Animation.h"
#include "core/Geometry.h"
#include "core/Transform.h"
#include "scene/TransformOps.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

namespace rme {
namespace {

using namespace rme::test;

CollisionVolume makeVolume(CollisionType type, Axis axis, const Vec3& scales, const Vec3& offsets) {
    CollisionVolume volume;
    volume.type = type;
    volume.axis = axis;
    volume.scales = scales;
    volume.offsets = offsets;
    return volume;
}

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

void snapshotWorldGeometry(const Model& model, std::vector<std::vector<Vec3>>& positions,
                           std::vector<Vec3>& pivots) {
    positions.clear();
    pivots.clear();
    positions.reserve(model.pieces.size());
    pivots.reserve(model.pieces.size());
    for (const Piece& piece : model.pieces) {
        positions.push_back(worldPositions(model, piece.id));
        pivots.push_back(worldPivot(model, piece.id));
    }
}

void expectWorldGeometryShifted(const std::vector<std::vector<Vec3>>& positionsBefore,
                                const std::vector<Vec3>& pivotsBefore, const Model& model,
                                const Vec3& delta, float eps = 1e-3f) {
    ASSERT_EQ(positionsBefore.size(), model.pieces.size());
    ASSERT_EQ(pivotsBefore.size(), model.pieces.size());
    for (size_t i = 0; i < model.pieces.size(); ++i) {
        const Piece& piece = model.pieces[i];
        const std::vector<Vec3> after = worldPositions(model, piece.id);
        ASSERT_EQ(after.size(), positionsBefore[i].size()) << "piece " << piece.name;
        for (size_t v = 0; v < after.size(); ++v) {
            EXPECT_VEC3_NEAR(after[v], positionsBefore[i][v] + delta, eps)
                << "piece " << piece.name << " vertex " << v;
        }
        EXPECT_VEC3_NEAR(worldPivot(model, piece.id), pivotsBefore[i] + delta, eps)
            << "piece " << piece.name;
    }
}

void expectCollisionSame(const CollisionVolume& actual, const CollisionVolume& expected) {
    EXPECT_EQ(static_cast<int>(actual.type), static_cast<int>(expected.type));
    EXPECT_EQ(static_cast<int>(actual.axis), static_cast<int>(expected.axis));
    EXPECT_VEC3_NEAR(actual.scales, expected.scales, 1e-6f);
    EXPECT_VEC3_NEAR(actual.offsets, expected.offsets, 1e-6f);
}

void expectModelShapePreserved(const Model& before, const Model& after) {
    ASSERT_EQ(after.pieces.size(), before.pieces.size());
    std::vector<PieceId> ids;
    ids.reserve(before.pieces.size());
    for (const Piece& piece : before.pieces) ids.push_back(piece.id);

    for (size_t i = 0; i < before.pieces.size(); ++i) {
        const Piece& b = before.pieces[i];
        const Piece& a = after.pieces[i];
        EXPECT_EQ(a.id, b.id);
        EXPECT_EQ(a.name, b.name);
        EXPECT_EQ(a.parent, b.parent);
        EXPECT_EQ(a.children, b.children);
        EXPECT_EQ(a.material, b.material);
        EXPECT_EQ(a.visible, b.visible);
        EXPECT_EQ(a.locked, b.locked);
        EXPECT_EQ(a.marker, b.marker);
        EXPECT_VEC3_NEAR(a.restOriginLocal, b.restOriginLocal, 1e-6f);
        EXPECT_TRUE(nearQuat(a.transform.rotation, b.transform.rotation, 1e-6f));
        EXPECT_VEC3_NEAR(a.transform.scale, b.transform.scale, 1e-6f);
        const bool topLevel = b.parent == kInvalidPiece ||
                              std::find(ids.begin(), ids.end(), b.parent) == ids.end();
        if (!topLevel) {
            EXPECT_VEC3_NEAR(a.transform.position, b.transform.position, 1e-6f);
        }

        ASSERT_EQ(a.mesh.vertices.size(), b.mesh.vertices.size());
        ASSERT_EQ(a.mesh.indices, b.mesh.indices);
        for (size_t v = 0; v < b.mesh.vertices.size(); ++v) {
            EXPECT_VEC3_NEAR(a.mesh.vertices[v].position, b.mesh.vertices[v].position, 1e-6f);
            EXPECT_VEC3_NEAR(a.mesh.vertices[v].normal, b.mesh.vertices[v].normal, 1e-6f);
            EXPECT_TRUE(nearVec2(a.mesh.vertices[v].uv, b.mesh.vertices[v].uv, 1e-6f));
        }
    }

    EXPECT_EQ(after.nextPieceId, before.nextPieceId);
    EXPECT_EQ(after.materials.size(), before.materials.size());
    ASSERT_EQ(after.animations.size(), before.animations.size());
    for (size_t i = 0; i < before.animations.size(); ++i) {
        const Animation& b = before.animations[i];
        const Animation& a = after.animations[i];
        EXPECT_EQ(a.name, b.name);
        EXPECT_DOUBLE_EQ(a.duration, b.duration);
        EXPECT_EQ(a.loop, b.loop);
        ASSERT_EQ(a.tracks.size(), b.tracks.size());
        for (size_t t = 0; t < b.tracks.size(); ++t) {
            EXPECT_EQ(a.tracks[t].piece, b.tracks[t].piece);
            EXPECT_EQ(static_cast<int>(a.tracks[t].channel),
                      static_cast<int>(b.tracks[t].channel));
            ASSERT_EQ(a.tracks[t].keyframes.size(), b.tracks[t].keyframes.size());
            for (size_t k = 0; k < b.tracks[t].keyframes.size(); ++k) {
                EXPECT_DOUBLE_EQ(a.tracks[t].keyframes[k].time,
                                 b.tracks[t].keyframes[k].time);
                EXPECT_VEC3_NEAR(a.tracks[t].keyframes[k].value,
                                 b.tracks[t].keyframes[k].value, 1e-6f);
            }
        }
    }
}

struct NestedRig {
    Model model;
    PieceId arm = kInvalidPiece;
    PieceId hand = kInvalidPiece;
    PieceId mast = kInvalidPiece;
};

NestedRig makeNestedRig() {
    NestedRig rig;
    rig.model = Model::makeDefault("unit");
    Model& m = rig.model;

    Piece& root = m.root();
    root.mesh = makeCubeMesh(2.0f, Vec3(0.5f, -1.0f, 1.5f));
    root.transform.position = Vec3(12.0f, -4.0f, 7.0f);
    root.restOriginLocal = Vec3(0.25f, 0.5f, -0.75f);
    root.collision = makeVolume(CollisionType::Box, Axis::Y, Vec3(2.0f, 3.0f, 4.0f),
                                Vec3(0.5f, -0.5f, 1.5f));

    const Transform armTransform{Vec3(3.0f, 2.0f, 1.0f),
                                 fromEulerDegrees(Vec3(25.0f, -15.0f, 40.0f)),
                                 Vec3(2.0f, 1.5f, 0.75f)};
    rig.arm = addTestPiece(m, kRootPieceId, "arm", makeCubeMesh(1.5f, Vec3(0.2f, -0.3f, 0.4f)),
                           armTransform, 0);
    Piece* arm = m.findPiece(rig.arm);
    arm->restOriginLocal = Vec3(0.4f, -0.3f, 0.2f);
    arm->collision = makeVolume(CollisionType::Box, Axis::Y, Vec3(1.5f, 2.5f, 3.5f),
                                Vec3(0.5f, -0.5f, 0.25f));

    const Transform handTransform{Vec3(-1.5f, 0.75f, 2.0f),
                                  fromEulerDegrees(Vec3(-30.0f, 55.0f, 10.0f)),
                                  Vec3(0.5f, 2.0f, 1.25f)};
    rig.hand = addTestPiece(m, rig.arm, "hand", makeQuadMesh(1.5f, 0.75f), handTransform, 0);
    Piece* hand = m.findPiece(rig.hand);
    hand->restOriginLocal = Vec3(-0.2f, 0.35f, 0.1f);
    hand->collision = makeVolume(CollisionType::Cylinder, Axis::X, Vec3(0.75f, 1.25f, 1.75f),
                                 Vec3(-0.25f, 0.4f, -0.6f));

    const Transform mastTransform{Vec3(-2.0f, 5.0f, -3.0f),
                                  fromEulerDegrees(Vec3(10.0f, 20.0f, 30.0f)),
                                  Vec3(1.25f, 0.8f, 2.0f)};
    rig.mast = addTestPiece(m, kRootPieceId, "mast", makeTriangleMesh(), mastTransform, 0);
    Piece* mast = m.findPiece(rig.mast);
    mast->restOriginLocal = Vec3(0.15f, -0.25f, 0.35f);
    mast->collision = makeVolume(CollisionType::Disabled, Axis::Z, Vec3(9.0f, 9.0f, 9.0f),
                                 Vec3(1.1f, 2.2f, 3.3f));

    m.unitCollision = makeVolume(CollisionType::Box, Axis::Y, Vec3(5.0f, 6.0f, 7.0f),
                                 Vec3(1.0f, 2.0f, 3.0f));
    m.selectionCollision = makeVolume(CollisionType::Sphere, Axis::Z, Vec3(4.0f, 4.0f, 4.0f),
                                      Vec3(-2.0f, 0.5f, 1.25f));
    m.s3o.mid = Vec3(2.5f, -1.0f, 0.75f);
    m.s3o.radius = 13.5f;
    m.s3o.height = 4.25f;
    m.s3o.autoFit = false;
    m.s3o.manualBounds = true;
    m.s3o.boundsOverride.expand(Vec3(-5.0f, -4.0f, -3.0f));
    m.s3o.boundsOverride.expand(Vec3(6.0f, 7.0f, 8.0f));

    Animation anim;
    anim.name = "march";
    anim.duration = 2.0;
    setKeyframe(anim, rig.arm, AnimationChannel::Rotation, 0.0, Vec3(0.0f));
    setKeyframe(anim, rig.arm, AnimationChannel::Rotation, 1.0, Vec3(0.0f, 90.0f, 0.0f));
    m.animations.push_back(std::move(anim));
    return rig;
}

TEST(ModelCenteringTest, CenterModelToOriginCentersBoundsAndKeepsHierarchy) {
    NestedRig rig = makeNestedRig();
    Model& model = rig.model;
    const Model before = model;
    std::vector<std::vector<Vec3>> positionsBefore;
    std::vector<Vec3> pivotsBefore;
    snapshotWorldGeometry(model, positionsBefore, pivotsBefore);
    const BoundingBox boundsBefore = modelBounds(model, true);
    ASSERT_TRUE(boundsBefore.valid);
    ASSERT_TRUE(isFinite(boundsBefore.center()));
    const Vec3 delta = -boundsBefore.center();

    ASSERT_TRUE(centerModelToOrigin(model));

    const BoundingBox boundsAfter = modelBounds(model, true);
    ASSERT_TRUE(boundsAfter.valid);
    EXPECT_VEC3_NEAR(boundsAfter.center(), Vec3(0.0f), 1e-3f);
    EXPECT_VEC3_NEAR(boundsAfter.min, boundsBefore.min + delta, 1e-3f);
    EXPECT_VEC3_NEAR(boundsAfter.max, boundsBefore.max + delta, 1e-3f);

    expectModelShapePreserved(before, model);
    expectWorldGeometryShifted(positionsBefore, pivotsBefore, model, delta, 1e-3f);

    const Piece* rootBefore = before.findPiece(kRootPieceId);
    const Piece* rootAfter = model.findPiece(kRootPieceId);
    ASSERT_NE(rootBefore, nullptr);
    ASSERT_NE(rootAfter, nullptr);
    EXPECT_VEC3_NEAR(rootAfter->transform.position, rootBefore->transform.position + delta, 1e-4f);
    EXPECT_TRUE(nearQuat(rootAfter->transform.rotation, rootBefore->transform.rotation, 1e-6f));
    EXPECT_VEC3_NEAR(rootAfter->transform.scale, rootBefore->transform.scale, 1e-6f);

    // World-space collision volumes shift; local piece volumes stay intact.
    EXPECT_VEC3_NEAR(model.unitCollision.offsets, before.unitCollision.offsets + delta, 1e-4f);
    EXPECT_VEC3_NEAR(model.unitCollision.scales, before.unitCollision.scales, 1e-6f);
    EXPECT_VEC3_NEAR(model.selectionCollision.offsets, before.selectionCollision.offsets + delta,
                     1e-4f);
    EXPECT_VEC3_NEAR(model.selectionCollision.scales, before.selectionCollision.scales, 1e-6f);
    for (size_t i = 0; i < model.pieces.size(); ++i) {
        expectCollisionSame(model.pieces[i].collision, before.pieces[i].collision);
    }

    // S3O metadata shifts with the model; flags stay unchanged.
    EXPECT_VEC3_NEAR(model.s3o.mid, before.s3o.mid + delta, 1e-4f);
    EXPECT_TRUE(model.s3o.manualBounds);
    EXPECT_FALSE(model.s3o.autoFit);
    EXPECT_NEAR(model.s3o.radius, before.s3o.radius, 1e-6f);
    EXPECT_NEAR(model.s3o.height, before.s3o.height, 1e-6f);
    ASSERT_TRUE(model.s3o.boundsOverride.valid);
    EXPECT_VEC3_NEAR(model.s3o.boundsOverride.min, before.s3o.boundsOverride.min + delta, 1e-4f);
    EXPECT_VEC3_NEAR(model.s3o.boundsOverride.max, before.s3o.boundsOverride.max + delta, 1e-4f);
}

TEST(ModelCenteringTest, CenterModelToOriginDoesNotZeroIndividualPivots) {
    Model model = Model::makeDefault("pivots");
    Piece& root = model.root();
    root.transform.position = Vec3(10.0f, 0.0f, 0.0f);
    root.mesh = makeCubeMesh(2.0f);
    root.restOriginLocal = Vec3(0.25f, 0.0f, 0.0f);

    const Transform childTransform{Vec3(5.0f, 0.0f, 0.0f), Quat(1.0f, 0.0f, 0.0f, 0.0f),
                                   Vec3(1.0f, 1.0f, 1.0f)};
    const PieceId child = addTestPiece(model, kRootPieceId, "child", makeCubeMesh(2.0f),
                                       childTransform, 0);
    model.findPiece(child)->restOriginLocal = Vec3(0.75f, -0.25f, 0.5f);

    // Root bounds x [9, 11], child bounds x [14, 16]: center x = 12.5.
    const Model before = model;
    ASSERT_TRUE(centerModelToOrigin(model));
    EXPECT_VEC3_NEAR(modelBounds(model, true).center(), Vec3(0.0f), 1e-3f);
    EXPECT_VEC3_NEAR(worldPivot(model, child), Vec3(2.5f, 0.0f, 0.0f), 1e-3f);
    EXPECT_FALSE(nearVec3(worldPivot(model, child), Vec3(0.0f), 1e-3f));
    EXPECT_VEC3_NEAR(model.findPiece(child)->transform.position, childTransform.position, 1e-6f);
    EXPECT_VEC3_NEAR(model.findPiece(child)->restOriginLocal,
                     before.findPiece(child)->restOriginLocal, 1e-6f);
    EXPECT_VEC3_NEAR(model.root().transform.position, Vec3(-2.5f, 0.0f, 0.0f), 1e-4f);
    EXPECT_VEC3_NEAR(model.root().restOriginLocal, before.root().restOriginLocal, 1e-6f);
}

TEST(ModelCenteringTest, PlaceModelOnGroundCentersXZAndPutsBottomAtZero) {
    NestedRig rig = makeNestedRig();
    Model& model = rig.model;
    const Model before = model;
    std::vector<std::vector<Vec3>> positionsBefore;
    std::vector<Vec3> pivotsBefore;
    snapshotWorldGeometry(model, positionsBefore, pivotsBefore);
    const BoundingBox boundsBefore = modelBounds(model, true);
    ASSERT_TRUE(boundsBefore.valid);
    ASSERT_TRUE(isFinite(boundsBefore.min));
    const Vec3 centerBefore = boundsBefore.center();
    const Vec3 delta(-centerBefore.x, -boundsBefore.min.y, -centerBefore.z);

    ASSERT_TRUE(placeModelOnGround(model));

    const BoundingBox boundsAfter = modelBounds(model, true);
    ASSERT_TRUE(boundsAfter.valid);
    EXPECT_NEAR(boundsAfter.center().x, 0.0f, 1e-3f);
    EXPECT_NEAR(boundsAfter.center().z, 0.0f, 1e-3f);
    EXPECT_NEAR(boundsAfter.min.y, 0.0f, 1e-3f);
    EXPECT_NEAR(boundsAfter.center().y, centerBefore.y - boundsBefore.min.y, 1e-3f);
    EXPECT_VEC3_NEAR(boundsAfter.min, boundsBefore.min + delta, 1e-3f);
    EXPECT_VEC3_NEAR(boundsAfter.max, boundsBefore.max + delta, 1e-3f);

    expectModelShapePreserved(before, model);
    expectWorldGeometryShifted(positionsBefore, pivotsBefore, model, delta, 1e-3f);
    EXPECT_VEC3_NEAR(model.root().transform.position, before.root().transform.position + delta,
                     1e-4f);
    EXPECT_VEC3_NEAR(model.unitCollision.offsets, before.unitCollision.offsets + delta, 1e-4f);
    EXPECT_VEC3_NEAR(model.selectionCollision.offsets, before.selectionCollision.offsets + delta,
                     1e-4f);
    EXPECT_VEC3_NEAR(model.s3o.mid, before.s3o.mid + delta, 1e-4f);
    for (size_t i = 0; i < model.pieces.size(); ++i) {
        expectCollisionSame(model.pieces[i].collision, before.pieces[i].collision);
    }
}

TEST(ModelCenteringTest, TranslateModelWorldZeroDeltaIsNoOpAndRejectsNonFinite) {
    NestedRig rig = makeNestedRig();
    Model& model = rig.model;
    const Model before = model;
    ASSERT_TRUE(translateModelWorld(model, Vec3(0.0f)));
    expectModelShapePreserved(before, model);
    EXPECT_VEC3_NEAR(model.root().transform.position, before.root().transform.position, 1e-6f);
    expectCollisionSame(model.unitCollision, before.unitCollision);
    expectCollisionSame(model.selectionCollision, before.selectionCollision);
    EXPECT_VEC3_NEAR(model.s3o.mid, before.s3o.mid, 1e-6f);
    EXPECT_VEC3_NEAR(model.s3o.boundsOverride.min, before.s3o.boundsOverride.min, 1e-6f);
    EXPECT_VEC3_NEAR(model.s3o.boundsOverride.max, before.s3o.boundsOverride.max, 1e-6f);

    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    const Vec3 badDeltas[] = {Vec3(nan, 0.0f, 0.0f), Vec3(0.0f, inf, 0.0f),
                              Vec3(0.0f, 0.0f, -inf)};
    for (const Vec3& bad : badDeltas) {
        EXPECT_FALSE(translateModelWorld(model, bad));
        expectModelShapePreserved(before, model);
        EXPECT_VEC3_NEAR(model.root().transform.position, before.root().transform.position,
                         1e-6f);
        expectCollisionSame(model.unitCollision, before.unitCollision);
        expectCollisionSame(model.selectionCollision, before.selectionCollision);
        EXPECT_VEC3_NEAR(model.s3o.mid, before.s3o.mid, 1e-6f);
        EXPECT_VEC3_NEAR(model.s3o.boundsOverride.min, before.s3o.boundsOverride.min, 1e-6f);
        EXPECT_VEC3_NEAR(model.s3o.boundsOverride.max, before.s3o.boundsOverride.max, 1e-6f);
    }
}

TEST(ModelCenteringTest, TranslateModelWorldShiftsWorldCollisionsAndS3OBounds) {
    NestedRig rig = makeNestedRig();
    Model& model = rig.model;
    const Model before = model;
    std::vector<std::vector<Vec3>> positionsBefore;
    std::vector<Vec3> pivotsBefore;
    snapshotWorldGeometry(model, positionsBefore, pivotsBefore);
    const Vec3 delta(5.0f, -2.0f, 3.5f);

    ASSERT_TRUE(translateModelWorld(model, delta));

    expectModelShapePreserved(before, model);
    expectWorldGeometryShifted(positionsBefore, pivotsBefore, model, delta, 1e-3f);
    EXPECT_VEC3_NEAR(model.root().transform.position, before.root().transform.position + delta,
                     1e-5f);

    EXPECT_VEC3_NEAR(model.unitCollision.offsets, before.unitCollision.offsets + delta, 1e-5f);
    EXPECT_VEC3_NEAR(model.unitCollision.scales, before.unitCollision.scales, 1e-6f);
    EXPECT_EQ(static_cast<int>(model.unitCollision.type),
              static_cast<int>(before.unitCollision.type));
    EXPECT_EQ(static_cast<int>(model.unitCollision.axis),
              static_cast<int>(before.unitCollision.axis));
    EXPECT_VEC3_NEAR(model.selectionCollision.offsets, before.selectionCollision.offsets + delta,
                     1e-5f);
    EXPECT_VEC3_NEAR(model.selectionCollision.scales, before.selectionCollision.scales, 1e-6f);
    for (size_t i = 0; i < model.pieces.size(); ++i) {
        expectCollisionSame(model.pieces[i].collision, before.pieces[i].collision);
    }

    EXPECT_VEC3_NEAR(model.s3o.mid, before.s3o.mid + delta, 1e-5f);
    ASSERT_TRUE(model.s3o.boundsOverride.valid);
    EXPECT_VEC3_NEAR(model.s3o.boundsOverride.min, before.s3o.boundsOverride.min + delta, 1e-5f);
    EXPECT_VEC3_NEAR(model.s3o.boundsOverride.max, before.s3o.boundsOverride.max + delta, 1e-5f);
    EXPECT_EQ(model.s3o.manualBounds, before.s3o.manualBounds);
    EXPECT_EQ(model.s3o.autoFit, before.s3o.autoFit);
    EXPECT_NEAR(model.s3o.radius, before.s3o.radius, 1e-6f);
    EXPECT_NEAR(model.s3o.height, before.s3o.height, 1e-6f);
}

TEST(ModelCenteringTest, TranslateModelWorldLeavesDisabledVolumesUntouched) {
    Model model = Model::makeDefault("disabled");
    model.root().mesh = makeCubeMesh(2.0f);
    model.unitCollision = makeVolume(CollisionType::Disabled, Axis::X, Vec3(2.0f, 3.0f, 4.0f),
                                     Vec3(7.0f, 8.0f, 9.0f));
    model.selectionCollision =
        makeVolume(CollisionType::Disabled, Axis::Z, Vec3(1.5f, 2.5f, 3.5f),
                   Vec3(-4.0f, 5.0f, 6.0f));
    model.s3o.mid = Vec3(1.0f, 2.0f, 3.0f);
    model.s3o.manualBounds = false;
    model.s3o.boundsOverride.expand(Vec3(-1.0f, -2.0f, -3.0f));
    model.s3o.boundsOverride.expand(Vec3(4.0f, 5.0f, 6.0f));
    const Model before = model;
    const Vec3 delta(2.0f, -3.0f, 4.0f);

    ASSERT_TRUE(translateModelWorld(model, delta));

    expectCollisionSame(model.unitCollision, before.unitCollision);
    expectCollisionSame(model.selectionCollision, before.selectionCollision);
    EXPECT_FALSE(model.s3o.manualBounds);
    EXPECT_VEC3_NEAR(model.s3o.mid, before.s3o.mid + delta, 1e-5f);
    EXPECT_VEC3_NEAR(model.s3o.boundsOverride.min, before.s3o.boundsOverride.min + delta, 1e-5f);
    EXPECT_VEC3_NEAR(model.s3o.boundsOverride.max, before.s3o.boundsOverride.max + delta, 1e-5f);
    EXPECT_VEC3_NEAR(model.root().transform.position, delta, 1e-6f);
    expectModelShapePreserved(before, model);
}

TEST(ModelCenteringTest, TranslateModelWorldFailsAtomicallyOnNonFiniteResult) {
    Model model = Model::makeDefault("overflow");
    Piece& root = model.root();
    root.mesh = makeCubeMesh();
    root.transform.position = Vec3(std::numeric_limits<float>::max(), 0.0f, 0.0f);
    model.unitCollision = makeVolume(CollisionType::Box, Axis::Y, Vec3(1.0f, 1.0f, 1.0f),
                                     Vec3(1.0f, 2.0f, 3.0f));
    model.selectionCollision = makeVolume(CollisionType::Box, Axis::Y, Vec3(1.0f, 1.0f, 1.0f),
                                          Vec3(4.0f, 5.0f, 6.0f));
    model.s3o.mid = Vec3(1.0f, 2.0f, 3.0f);
    model.s3o.manualBounds = true;
    model.s3o.boundsOverride.expand(Vec3(0.0f));
    model.s3o.boundsOverride.expand(Vec3(1.0f));
    const Model before = model;

    EXPECT_FALSE(translateModelWorld(
        model, Vec3(std::numeric_limits<float>::max(), 1.0f, 1.0f)));
    expectModelShapePreserved(before, model);
    EXPECT_VEC3_NEAR(model.root().transform.position, before.root().transform.position, 1e-6f);
    expectCollisionSame(model.unitCollision, before.unitCollision);
    expectCollisionSame(model.selectionCollision, before.selectionCollision);
    EXPECT_VEC3_NEAR(model.s3o.mid, before.s3o.mid, 1e-6f);
    EXPECT_VEC3_NEAR(model.s3o.boundsOverride.min, before.s3o.boundsOverride.min, 1e-6f);
    EXPECT_VEC3_NEAR(model.s3o.boundsOverride.max, before.s3o.boundsOverride.max, 1e-6f);

    // Overflow in a collision offset must also leave the root position unchanged.
    Model collisionModel = Model::makeDefault("collision_overflow");
    collisionModel.root().mesh = makeCubeMesh();
    collisionModel.unitCollision =
        makeVolume(CollisionType::Box, Axis::Y, Vec3(1.0f),
                   Vec3(std::numeric_limits<float>::max(), 0.0f, 0.0f));
    collisionModel.s3o.mid = Vec3(1.0f, 1.0f, 1.0f);
    const Model collisionBefore = collisionModel;

    EXPECT_FALSE(translateModelWorld(
        collisionModel, Vec3(std::numeric_limits<float>::max(), 0.0f, 0.0f)));
    EXPECT_VEC3_NEAR(collisionModel.root().transform.position,
                     collisionBefore.root().transform.position, 1e-6f);
    expectCollisionSame(collisionModel.unitCollision, collisionBefore.unitCollision);
    EXPECT_VEC3_NEAR(collisionModel.s3o.mid, collisionBefore.s3o.mid, 1e-6f);
}

TEST(ModelCenteringTest, TranslateModelWorldTranslatesRootWithRotationAndScale) {
    Model model = Model::makeDefault("rotated");
    Piece& root = model.root();
    root.mesh = makeCubeMesh(2.0f, Vec3(0.5f, 0.25f, -0.75f));
    root.transform.position = Vec3(2.0f, 3.0f, 4.0f);
    root.transform.rotation = fromEulerDegrees(Vec3(20.0f, 35.0f, -15.0f));
    root.transform.scale = Vec3(1.5f, 0.75f, 2.0f);
    const Transform childTransform{Vec3(1.0f, -2.0f, 0.5f),
                                   fromEulerDegrees(Vec3(10.0f, -25.0f, 30.0f)),
                                   Vec3(0.75f, 1.25f, 0.5f)};
    const PieceId child = addTestPiece(
        model, kRootPieceId, "child", makeCubeMesh(1.0f, Vec3(0.1f, 0.2f, -0.3f)),
        childTransform, 0);

    const Model before = model;
    std::vector<std::vector<Vec3>> positionsBefore;
    std::vector<Vec3> pivotsBefore;
    snapshotWorldGeometry(model, positionsBefore, pivotsBefore);
    const BoundingBox boundsBefore = modelBounds(model, true);
    ASSERT_TRUE(boundsBefore.valid);
    const Vec3 delta(7.0f, -4.0f, 2.5f);

    ASSERT_TRUE(translateModelWorld(model, delta));

    const BoundingBox boundsAfter = modelBounds(model, true);
    ASSERT_TRUE(boundsAfter.valid);
    EXPECT_VEC3_NEAR(boundsAfter.min, boundsBefore.min + delta, 1e-3f);
    EXPECT_VEC3_NEAR(boundsAfter.max, boundsBefore.max + delta, 1e-3f);
    EXPECT_VEC3_NEAR(boundsAfter.center(), boundsBefore.center() + delta, 1e-3f);
    expectWorldGeometryShifted(positionsBefore, pivotsBefore, model, delta, 1e-3f);
    expectModelShapePreserved(before, model);
    EXPECT_VEC3_NEAR(model.root().transform.position, before.root().transform.position + delta,
                     1e-5f);
    EXPECT_TRUE(nearQuat(model.root().transform.rotation, before.root().transform.rotation, 1e-6f));
    EXPECT_VEC3_NEAR(model.root().transform.scale, before.root().transform.scale, 1e-6f);
    EXPECT_VEC3_NEAR(model.findPiece(child)->transform.position, childTransform.position, 1e-6f);
}

TEST(ModelCenteringTest, TranslateModelWorldSupportsMultipleTopLevelPieces) {
    Model model = Model::makeDefault("multi");
    model.root().mesh = makeCubeMesh(1.0f);
    model.root().transform.position = Vec3(1.0f, 0.0f, 0.0f);
    const PieceId child = addTestPiece(model, kRootPieceId, "child", makeTriangleMesh(),
                                       Transform{Vec3(1.0f, 1.0f, 0.0f),
                                                 Quat(1.0f, 0.0f, 0.0f, 0.0f),
                                                 Vec3(1.0f, 1.0f, 1.0f)},
                                       0);
    const PieceId orphanRoot = addTestPiece(
        model, kInvalidPiece, "orphan_invalid", makeCubeMesh(1.0f),
        Transform{Vec3(5.0f, 0.0f, 0.0f), fromEulerDegrees(Vec3(0.0f, 45.0f, 0.0f)),
                  Vec3(1.0f, 1.0f, 1.0f)},
        0);
    const PieceId orphanMissing = addTestPiece(
        model, 9999u, "orphan_missing", makeCubeMesh(1.0f),
        Transform{Vec3(-3.0f, 2.0f, 4.0f), fromEulerDegrees(Vec3(15.0f, 0.0f, 0.0f)),
                  Vec3(1.0f, 1.0f, 1.0f)},
        0);
    ASSERT_NE(model.findPiece(orphanRoot), nullptr);
    EXPECT_EQ(model.findPiece(orphanRoot)->parent, kInvalidPiece);
    ASSERT_NE(model.findPiece(orphanMissing), nullptr);
    EXPECT_EQ(model.findPiece(orphanMissing)->parent, 9999u);

    const Model before = model;
    std::vector<std::vector<Vec3>> positionsBefore;
    std::vector<Vec3> pivotsBefore;
    snapshotWorldGeometry(model, positionsBefore, pivotsBefore);
    const BoundingBox boundsBefore = modelBounds(model, true);
    ASSERT_TRUE(boundsBefore.valid);
    const Vec3 delta(2.0f, -3.0f, 4.0f);

    ASSERT_TRUE(translateModelWorld(model, delta));

    EXPECT_VEC3_NEAR(model.root().transform.position, before.root().transform.position + delta,
                     1e-5f);
    EXPECT_VEC3_NEAR(model.findPiece(orphanRoot)->transform.position,
                     before.findPiece(orphanRoot)->transform.position + delta, 1e-5f);
    EXPECT_VEC3_NEAR(model.findPiece(orphanMissing)->transform.position,
                     before.findPiece(orphanMissing)->transform.position + delta, 1e-5f);
    EXPECT_VEC3_NEAR(model.findPiece(child)->transform.position,
                     before.findPiece(child)->transform.position, 1e-6f);
    expectModelShapePreserved(before, model);
    expectWorldGeometryShifted(positionsBefore, pivotsBefore, model, delta, 1e-3f);
    const BoundingBox boundsAfter = modelBounds(model, true);
    ASSERT_TRUE(boundsAfter.valid);
    EXPECT_VEC3_NEAR(boundsAfter.min, boundsBefore.min + delta, 1e-3f);
    EXPECT_VEC3_NEAR(boundsAfter.max, boundsBefore.max + delta, 1e-3f);
}

TEST(ModelCenteringTest, LockedTopLevelPieceBlocksTransformations) {
    NestedRig rig = makeNestedRig();
    Model& model = rig.model;
    model.root().locked = true;
    const Model before = model;

    EXPECT_FALSE(translateModelWorld(model, Vec3(1.0f, 2.0f, 3.0f)));
    expectModelShapePreserved(before, model);
    EXPECT_VEC3_NEAR(model.root().transform.position, before.root().transform.position, 1e-6f);
    expectCollisionSame(model.unitCollision, before.unitCollision);
    expectCollisionSame(model.selectionCollision, before.selectionCollision);
    EXPECT_VEC3_NEAR(model.s3o.mid, before.s3o.mid, 1e-6f);
    EXPECT_VEC3_NEAR(model.s3o.boundsOverride.min, before.s3o.boundsOverride.min, 1e-6f);
    EXPECT_VEC3_NEAR(model.s3o.boundsOverride.max, before.s3o.boundsOverride.max, 1e-6f);

    EXPECT_FALSE(centerModelToOrigin(model));
    EXPECT_FALSE(placeModelOnGround(model));
    expectModelShapePreserved(before, model);
    EXPECT_VEC3_NEAR(model.root().transform.position, before.root().transform.position, 1e-6f);
    expectCollisionSame(model.unitCollision, before.unitCollision);
    expectCollisionSame(model.selectionCollision, before.selectionCollision);
    EXPECT_VEC3_NEAR(model.s3o.mid, before.s3o.mid, 1e-6f);

    // A locked non-root top-level piece also blocks the whole translation.
    Model multi = Model::makeDefault("multi_lock");
    multi.root().mesh = makeCubeMesh(1.0f);
    const PieceId orphan = addTestPiece(
        multi, kInvalidPiece, "orphan", makeCubeMesh(1.0f),
        Transform{Vec3(5.0f, 0.0f, 0.0f), Quat(1.0f, 0.0f, 0.0f, 0.0f),
                  Vec3(1.0f, 1.0f, 1.0f)},
        0);
    multi.findPiece(orphan)->locked = true;
    const Model multiBefore = multi;
    EXPECT_FALSE(translateModelWorld(multi, Vec3(1.0f, 0.0f, 0.0f)));
    EXPECT_VEC3_NEAR(multi.root().transform.position, multiBefore.root().transform.position,
                     1e-6f);
    EXPECT_VEC3_NEAR(multi.findPiece(orphan)->transform.position,
                     multiBefore.findPiece(orphan)->transform.position, 1e-6f);
}

TEST(ModelCenteringTest, LockedDescendantDoesNotBlockCentering) {
    NestedRig rig = makeNestedRig();
    Model& model = rig.model;
    model.findPiece(rig.hand)->locked = true;
    const Model before = model;
    std::vector<std::vector<Vec3>> positionsBefore;
    std::vector<Vec3> pivotsBefore;
    snapshotWorldGeometry(model, positionsBefore, pivotsBefore);
    const BoundingBox boundsBefore = modelBounds(model, true);
    ASSERT_TRUE(boundsBefore.valid);
    const Vec3 delta = -boundsBefore.center();

    ASSERT_TRUE(centerModelToOrigin(model));

    EXPECT_VEC3_NEAR(modelBounds(model, true).center(), Vec3(0.0f), 1e-3f);
    expectModelShapePreserved(before, model);
    expectWorldGeometryShifted(positionsBefore, pivotsBefore, model, delta, 1e-3f);
    EXPECT_TRUE(model.findPiece(rig.hand)->locked);
    EXPECT_VEC3_NEAR(model.root().transform.position, before.root().transform.position + delta,
                     1e-4f);
    EXPECT_VEC3_NEAR(model.findPiece(rig.hand)->transform.position,
                     before.findPiece(rig.hand)->transform.position, 1e-6f);
    expectCollisionSame(model.findPiece(rig.hand)->collision,
                        before.findPiece(rig.hand)->collision);
}

TEST(ModelCenteringTest, RecalculateModelBoundingBoxUpdatesS3OAndManualBounds) {
    NestedRig rig = makeNestedRig();
    Model& model = rig.model;
    const Model beforePieces = model;
    const BoundingBox bounds = modelBounds(model, true);
    ASSERT_TRUE(bounds.valid);

    model.s3o.radius = 0.0f;
    model.s3o.height = 0.0f;
    model.s3o.mid = Vec3(99.0f, -99.0f, 42.0f);
    model.s3o.autoFit = false;
    model.s3o.manualBounds = true;
    model.s3o.boundsOverride = BoundingBox{};
    model.s3o.boundsOverride.expand(Vec3(-100.0f));
    model.s3o.boundsOverride.expand(Vec3(100.0f));

    ASSERT_TRUE(recalculateModelBoundingBox(model));
    EXPECT_VEC3_NEAR(model.s3o.mid, bounds.center(), 1e-5f);
    EXPECT_NEAR(model.s3o.radius, bounds.radiusFrom(bounds.center()), 1e-4f);
    EXPECT_NEAR(model.s3o.height, bounds.size().y, 1e-5f);
    ASSERT_TRUE(model.s3o.boundsOverride.valid);
    EXPECT_VEC3_NEAR(model.s3o.boundsOverride.min, bounds.min, 1e-5f);
    EXPECT_VEC3_NEAR(model.s3o.boundsOverride.max, bounds.max, 1e-5f);
    EXPECT_TRUE(model.s3o.manualBounds);
    EXPECT_FALSE(model.s3o.autoFit);
    expectModelShapePreserved(beforePieces, model);

    // manualBounds disabled: header updates, boundsOverride and autoFit stay untouched.
    Model model2 = Model::makeDefault("manual_off");
    model2.root().mesh = makeCubeMesh(2.0f, Vec3(1.0f, 2.0f, 3.0f));
    model2.s3o.autoFit = true;
    model2.s3o.manualBounds = false;
    model2.s3o.boundsOverride = BoundingBox{};
    model2.s3o.boundsOverride.expand(Vec3(-7.0f, -8.0f, -9.0f));
    model2.s3o.boundsOverride.expand(Vec3(7.0f, 8.0f, 9.0f));
    const BoundingBox bounds2 = modelBounds(model2, true);
    ASSERT_TRUE(bounds2.valid);
    const BoundingBox overrideBefore = model2.s3o.boundsOverride;

    ASSERT_TRUE(recalculateModelBoundingBox(model2));
    EXPECT_VEC3_NEAR(model2.s3o.mid, bounds2.center(), 1e-5f);
    EXPECT_NEAR(model2.s3o.radius, bounds2.radiusFrom(bounds2.center()), 1e-4f);
    EXPECT_NEAR(model2.s3o.height, bounds2.size().y, 1e-5f);
    EXPECT_VEC3_NEAR(model2.s3o.boundsOverride.min, overrideBefore.min, 1e-6f);
    EXPECT_VEC3_NEAR(model2.s3o.boundsOverride.max, overrideBefore.max, 1e-6f);
    EXPECT_FALSE(model2.s3o.manualBounds);
    EXPECT_TRUE(model2.s3o.autoFit);
}

TEST(ModelCenteringTest, EmptyModelAndNoGeometryReturnFalseWithoutChanges) {
    Model empty;
    const Model emptyBefore = empty;
    ASSERT_TRUE(empty.pieces.empty());
    EXPECT_FALSE(translateModelWorld(empty, Vec3(1.0f, 2.0f, 3.0f)));
    EXPECT_FALSE(centerModelToOrigin(empty));
    EXPECT_FALSE(placeModelOnGround(empty));
    EXPECT_FALSE(recalculateModelBoundingBox(empty));
    EXPECT_EQ(empty.pieces.size(), emptyBefore.pieces.size());
    EXPECT_VEC3_NEAR(empty.s3o.mid, emptyBefore.s3o.mid, 1e-6f);
    EXPECT_NEAR(empty.s3o.radius, emptyBefore.s3o.radius, 1e-6f);
    EXPECT_NEAR(empty.s3o.height, emptyBefore.s3o.height, 1e-6f);
    EXPECT_EQ(empty.s3o.manualBounds, emptyBefore.s3o.manualBounds);
    EXPECT_EQ(empty.s3o.boundsOverride.valid, emptyBefore.s3o.boundsOverride.valid);

    Model noGeometry = Model::makeDefault("empty");
    noGeometry.root().transform.position = Vec3(4.0f, 5.0f, 6.0f);
    noGeometry.s3o.mid = Vec3(1.0f, 2.0f, 3.0f);
    noGeometry.s3o.radius = 5.0f;
    noGeometry.s3o.height = 2.0f;
    noGeometry.unitCollision = makeVolume(CollisionType::Box, Axis::Y, Vec3(1.0f),
                                          Vec3(1.0f, 2.0f, 3.0f));
    const Model noGeometryBefore = noGeometry;

    EXPECT_FALSE(centerModelToOrigin(noGeometry));
    EXPECT_FALSE(placeModelOnGround(noGeometry));
    EXPECT_FALSE(recalculateModelBoundingBox(noGeometry));
    expectModelShapePreserved(noGeometryBefore, noGeometry);
    EXPECT_VEC3_NEAR(noGeometry.root().transform.position, Vec3(4.0f, 5.0f, 6.0f), 1e-6f);
    expectCollisionSame(noGeometry.unitCollision, noGeometryBefore.unitCollision);
    EXPECT_VEC3_NEAR(noGeometry.s3o.mid, noGeometryBefore.s3o.mid, 1e-6f);
    EXPECT_NEAR(noGeometry.s3o.radius, noGeometryBefore.s3o.radius, 1e-6f);
    EXPECT_NEAR(noGeometry.s3o.height, noGeometryBefore.s3o.height, 1e-6f);

    // Top-level translation itself does not require geometry.
    EXPECT_TRUE(translateModelWorld(noGeometry, Vec3(1.0f, -1.0f, 2.0f)));
    EXPECT_VEC3_NEAR(noGeometry.root().transform.position, Vec3(5.0f, 4.0f, 8.0f), 1e-6f);
}

} // namespace
} // namespace rme
