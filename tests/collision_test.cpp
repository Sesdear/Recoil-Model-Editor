#include <gtest/gtest.h>

#include "TestUtils.h"

#include "collision/CollisionVolumes.h"
#include "core/Geometry.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>
#include <vector>

namespace rme {
namespace {

using namespace rme::test;

CollisionVolume makeVolume(CollisionType type, Vec3 scales, Vec3 offsets,
                           Axis axis = Axis::Y) {
    CollisionVolume v;
    v.type = type;
    v.axis = axis;
    v.scales = scales;
    v.offsets = offsets;
    return v;
}

BoundingBox makeBox(const Vec3& min, const Vec3& max) {
    BoundingBox b;
    b.expand(min);
    b.expand(max);
    return b;
}

struct PointBounds {
    Vec3 min{std::numeric_limits<float>::max()};
    Vec3 max{std::numeric_limits<float>::lowest()};
    bool valid = false;
};

PointBounds boundsOf(const std::vector<Vec3>& points) {
    PointBounds b;
    for (const Vec3& p : points) {
        if (!b.valid) {
            b.min = b.max = p;
            b.valid = true;
        } else {
            b.min = glm::min(b.min, p);
            b.max = glm::max(b.max, p);
        }
    }
    return b;
}

bool containsPoint(const std::vector<Vec3>& points, const Vec3& p, float eps = 1e-4f) {
    return std::any_of(points.begin(), points.end(),
                       [&](const Vec3& q) { return nearVec3(q, p, eps); });
}

// ---------------------------------------------------------------------------
// Auto volumes
// ---------------------------------------------------------------------------

TEST(CollisionVolumesTest, CollisionFromBoundsAndAutoVolumes) {
    const BoundingBox bounds = makeBox(Vec3(-1, -2, -3), Vec3(3, 2, 1));
    CollisionVolume box = collisionFromBounds(bounds);
    EXPECT_EQ(box.type, CollisionType::Box);
    EXPECT_TRUE(box.enabled());
    EXPECT_VEC3_NEAR(box.scales, Vec3(4, 4, 4), 1e-5f);
    EXPECT_VEC3_NEAR(box.offsets, Vec3(1, 0, -1), 1e-5f);

    CollisionVolume sphere = collisionFromBounds(bounds, CollisionType::Sphere);
    EXPECT_EQ(sphere.type, CollisionType::Sphere);
    EXPECT_VEC3_NEAR(sphere.scales, Vec3(4, 4, 4), 1e-5f);
    EXPECT_VEC3_NEAR(sphere.offsets, Vec3(1, 0, -1), 1e-5f);

    // Invalid bounds yield a finite neutral volume of the requested type.
    CollisionVolume invalid = collisionFromBounds(BoundingBox{}, CollisionType::Ellipsoid);
    EXPECT_EQ(invalid.type, CollisionType::Ellipsoid);
    EXPECT_TRUE(invalid.isFinite());
    EXPECT_VEC3_NEAR(invalid.scales, Vec3(1), 1e-5f);
    EXPECT_VEC3_NEAR(invalid.offsets, Vec3(0), 1e-5f);

    CollisionVolume disabled = collisionFromBounds(bounds, CollisionType::Disabled);
    EXPECT_FALSE(disabled.enabled());
    EXPECT_TRUE(disabled.isFinite());

    // Degenerate bounds are clamped to a positive minimum extent.
    BoundingBox flat = makeBox(Vec3(0.5f, 0.5f, 0.5f), Vec3(0.5f, 0.5f, 0.5f));
    CollisionVolume flatVol = collisionFromBounds(flat);
    EXPECT_GE(flatVol.scales.x, 0.01f);
    EXPECT_GE(flatVol.scales.y, 0.01f);
    EXPECT_GE(flatVol.scales.z, 0.01f);
    EXPECT_VEC3_NEAR(flatVol.offsets, Vec3(0.5f), 1e-5f);

    // autoPieceCollision uses local mesh bounds, ignoring the piece transform.
    Model model = Model::makeDefault("unit");
    model.root().mesh = makeCubeMesh(2.0f);
    Transform rootT;
    rootT.position = Vec3(10, 20, 30);
    rootT.rotation = fromEulerDegrees(Vec3(0, 45, 0));
    rootT.scale = Vec3(5, 5, 5);
    model.root().transform = rootT;
    CollisionVolume pieceVol = autoPieceCollision(model, kRootPieceId);
    EXPECT_EQ(pieceVol.type, CollisionType::Box);
    EXPECT_VEC3_NEAR(pieceVol.scales, Vec3(2, 2, 2), 1e-4f);
    EXPECT_VEC3_NEAR(pieceVol.offsets, Vec3(0), 1e-4f);
    CollisionVolume pieceSphere = autoPieceCollision(model, kRootPieceId, CollisionType::Sphere);
    EXPECT_EQ(pieceSphere.type, CollisionType::Sphere);
    EXPECT_VEC3_NEAR(pieceSphere.scales, Vec3(2, 2, 2), 1e-4f);
    // Missing / empty / disabled.
    CollisionVolume missing = autoPieceCollision(model, 999, CollisionType::Box);
    EXPECT_TRUE(missing.isFinite());
    EXPECT_EQ(missing.type, CollisionType::Box);
    PieceId empty = addTestPiece(model, kRootPieceId, "empty", {}, {}, -1, true);
    CollisionVolume emptyVol = autoPieceCollision(model, empty, CollisionType::Sphere);
    EXPECT_TRUE(emptyVol.isFinite());
    EXPECT_EQ(emptyVol.type, CollisionType::Sphere);
    CollisionVolume disabledPiece = autoPieceCollision(model, kRootPieceId, CollisionType::Disabled);
    EXPECT_FALSE(disabledPiece.enabled());

    // Unit and selection volumes use effectiveBounds (manual override or geometric).
    Model worldModel = Model::makeDefault("world");
    worldModel.root().mesh = makeCubeMesh(2.0f); // [-1,1]^3
    Transform childT;
    childT.position = Vec3(3, 0, 0);
    childT.scale = Vec3(2, 2, 2);
    addTestPiece(worldModel, kRootPieceId, "child", makeCubeMesh(1.0f), childT, 0);
    // Child world cube: center (3,0,0), half extent 1 -> [2,4] x [-1,1] x [-1,1].
    CollisionVolume unit = autoUnitCollision(worldModel);
    EXPECT_EQ(unit.type, CollisionType::Box);
    EXPECT_VEC3_NEAR(unit.scales, Vec3(5, 2, 2), 1e-3f);
    EXPECT_VEC3_NEAR(unit.offsets, Vec3(1.5f, 0, 0), 1e-3f);
    CollisionVolume selection =
        autoSelectionVolume(worldModel, CollisionType::Ellipsoid);
    EXPECT_EQ(selection.type, CollisionType::Ellipsoid);
    EXPECT_VEC3_NEAR(selection.scales, Vec3(5, 2, 2), 1e-3f);
    EXPECT_VEC3_NEAR(selection.offsets, Vec3(1.5f, 0, 0), 1e-3f);

    worldModel.s3o.manualBounds = true;
    worldModel.s3o.boundsOverride = makeBox(Vec3(0, 0, 0), Vec3(2, 4, 6));
    CollisionVolume manualUnit = autoUnitCollision(worldModel);
    EXPECT_VEC3_NEAR(manualUnit.scales, Vec3(2, 4, 6), 1e-5f);
    EXPECT_VEC3_NEAR(manualUnit.offsets, Vec3(1, 2, 3), 1e-5f);
    CollisionVolume manualSelection = autoSelectionVolume(worldModel);
    EXPECT_VEC3_NEAR(manualSelection.scales, Vec3(2, 4, 6), 1e-5f);
    EXPECT_VEC3_NEAR(manualSelection.offsets, Vec3(1, 2, 3), 1e-5f);

    // Invalid manual override falls back to geometry.
    worldModel.s3o.boundsOverride = BoundingBox{};
    CollisionVolume fallbackUnit = autoUnitCollision(worldModel);
    EXPECT_VEC3_NEAR(fallbackUnit.scales, Vec3(5, 2, 2), 1e-3f);
    EXPECT_VEC3_NEAR(fallbackUnit.offsets, Vec3(1.5f, 0, 0), 1e-3f);
}

TEST(CollisionVolumesTest, FitCollisionToBoundsKeepsTypeAndAxis) {
    CollisionVolume volume =
        makeVolume(CollisionType::Cylinder, Vec3(1, 1, 1), Vec3(0), Axis::Z);
    const BoundingBox bounds = makeBox(Vec3(-2, -1, 0), Vec3(2, 1, 3));
    CollisionVolume fitted = fitCollisionToBounds(volume, bounds);
    EXPECT_EQ(fitted.type, CollisionType::Cylinder);
    EXPECT_EQ(fitted.axis, Axis::Z);
    EXPECT_VEC3_NEAR(fitted.scales, Vec3(4, 2, 3), 1e-5f);
    EXPECT_VEC3_NEAR(fitted.offsets, Vec3(0, 0, 1.5f), 1e-5f);

    // Disabled volume is left untouched.
    CollisionVolume disabled =
        makeVolume(CollisionType::Disabled, Vec3(7, 8, 9), Vec3(1, 2, 3), Axis::X);
    CollisionVolume fittedDisabled = fitCollisionToBounds(disabled, bounds);
    EXPECT_EQ(fittedDisabled.type, CollisionType::Disabled);
    EXPECT_VEC3_NEAR(fittedDisabled.scales, Vec3(7, 8, 9), 1e-6f);
    EXPECT_VEC3_NEAR(fittedDisabled.offsets, Vec3(1, 2, 3), 1e-6f);

    // Invalid bounds leave the volume untouched.
    CollisionVolume untouched = fitCollisionToBounds(volume, BoundingBox{});
    EXPECT_VEC3_NEAR(untouched.scales, volume.scales, 1e-6f);
    EXPECT_VEC3_NEAR(untouched.offsets, volume.offsets, 1e-6f);
}

TEST(CollisionVolumesTest, GenerateResetCopyAndSanitize) {
    Model model = Model::makeDefault("unit");
    model.root().mesh = makeCubeMesh(2.0f);
    PieceId child = addTestPiece(model, kRootPieceId, "child", makeCubeMesh(1.0f),
                                 Transform{Vec3(3, 0, 0), Quat(1, 0, 0, 0), Vec3(2, 2, 2)}, 0);
    PieceId locked = addTestPiece(model, kRootPieceId, "locked", makeCubeMesh(2.0f),
                                  Transform{Vec3(-5, 0, 0), Quat(1, 0, 0, 0), Vec3(1)}, 0);
    PieceId marker = addTestPiece(model, kRootPieceId, "marker", {}, {}, -1, true);
    PieceId empty = addTestPiece(model, kRootPieceId, "empty", {}, {}, 0);
    PieceId hidden = addTestPiece(model, kRootPieceId, "hidden", makeCubeMesh(4.0f),
                                  Transform{Vec3(10, 0, 0), Quat(1, 0, 0, 0), Vec3(1)}, 0);
    model.findPiece(hidden)->visible = false;

    model.findPiece(locked)->locked = true;
    model.findPiece(locked)->collision =
        makeVolume(CollisionType::Sphere, Vec3(9, 9, 9), Vec3(1, 1, 1));
    model.findPiece(marker)->collision =
        makeVolume(CollisionType::Cylinder, Vec3(3, 3, 3), Vec3(0), Axis::X);
    model.findPiece(empty)->collision =
        makeVolume(CollisionType::Box, Vec3(4, 4, 4), Vec3(0));

    ASSERT_TRUE(generateAllCollisions(model, CollisionType::Box));
    // Unlocked pieces with geometry get geometry-derived box volumes.
    const CollisionVolume& rootVol = model.findPiece(kRootPieceId)->collision;
    EXPECT_EQ(rootVol.type, CollisionType::Box);
    EXPECT_VEC3_NEAR(rootVol.scales, Vec3(2, 2, 2), 1e-4f);
    EXPECT_VEC3_NEAR(rootVol.offsets, Vec3(0), 1e-4f);
    const CollisionVolume& childVol = model.findPiece(child)->collision;
    EXPECT_EQ(childVol.type, CollisionType::Box);
    EXPECT_VEC3_NEAR(childVol.scales, Vec3(1, 1, 1), 1e-4f);
    // Locked, marker, and empty pieces are untouched.
    EXPECT_EQ(model.findPiece(locked)->collision.type, CollisionType::Sphere);
    EXPECT_VEC3_NEAR(model.findPiece(locked)->collision.scales, Vec3(9, 9, 9), 1e-5f);
    EXPECT_EQ(model.findPiece(marker)->collision.type, CollisionType::Cylinder);
    EXPECT_EQ(model.findPiece(marker)->collision.axis, Axis::X);
    EXPECT_VEC3_NEAR(model.findPiece(marker)->collision.scales, Vec3(3, 3, 3), 1e-5f);
    EXPECT_EQ(model.findPiece(empty)->collision.type, CollisionType::Box);
    EXPECT_VEC3_NEAR(model.findPiece(empty)->collision.scales, Vec3(4, 4, 4), 1e-5f);
    // Hidden pieces with geometry are still unlocked geometry pieces and get volumes.
    const CollisionVolume& hiddenVol = model.findPiece(hidden)->collision;
    EXPECT_EQ(hiddenVol.type, CollisionType::Box);
    EXPECT_VEC3_NEAR(hiddenVol.scales, Vec3(4, 4, 4), 1e-4f);
    EXPECT_VEC3_NEAR(hiddenVol.offsets, Vec3(0), 1e-4f);
    // Unit/selection volumes follow effectiveBounds.
    EXPECT_TRUE(model.unitCollision.enabled());
    EXPECT_TRUE(model.selectionCollision.enabled());
    const BoundingBox effective = effectiveBounds(model);
    EXPECT_VEC3_NEAR(model.unitCollision.scales, effective.size(), 1e-3f);
    EXPECT_VEC3_NEAR(model.unitCollision.offsets, effective.center(), 1e-3f);

    // pieceType parameter applies to piece volumes; enable flags control unit/selection.
    model.unitCollision = makeVolume(CollisionType::Box, Vec3(11, 11, 11), Vec3(0));
    model.selectionCollision = makeVolume(CollisionType::Box, Vec3(12, 12, 12), Vec3(0));
    ASSERT_TRUE(generateAllCollisions(model, CollisionType::Sphere, false, false));
    EXPECT_EQ(model.findPiece(kRootPieceId)->collision.type, CollisionType::Sphere);
    EXPECT_EQ(model.findPiece(child)->collision.type, CollisionType::Sphere);
    EXPECT_VEC3_NEAR(model.unitCollision.scales, Vec3(11, 11, 11), 1e-5f);
    EXPECT_VEC3_NEAR(model.selectionCollision.scales, Vec3(12, 12, 12), 1e-5f);

    // resetPieceCollisions updates unlocked geometry pieces only.
    model.findPiece(locked)->collision =
        makeVolume(CollisionType::Cylinder, Vec3(7, 7, 7), Vec3(0), Axis::Y);
    model.findPiece(marker)->collision =
        makeVolume(CollisionType::Sphere, Vec3(2, 2, 2), Vec3(0));
    size_t resetCount = resetPieceCollisions(model, CollisionType::Ellipsoid);
    EXPECT_EQ(resetCount, 3u); // root, child, hidden
    EXPECT_EQ(model.findPiece(kRootPieceId)->collision.type, CollisionType::Ellipsoid);
    EXPECT_EQ(model.findPiece(child)->collision.type, CollisionType::Ellipsoid);
    EXPECT_EQ(model.findPiece(hidden)->collision.type, CollisionType::Ellipsoid);
    EXPECT_EQ(model.findPiece(locked)->collision.type, CollisionType::Cylinder);
    EXPECT_NE(model.findPiece(marker)->collision.type, CollisionType::Disabled);
    EXPECT_EQ(model.findPiece(empty)->collision.type, CollisionType::Disabled);
    EXPECT_FALSE(model.findPiece(empty)->collision.enabled());

    // Copy helpers.
    EXPECT_TRUE(copyCollisionToPiece(model, child, rootVol));
    EXPECT_EQ(model.findPiece(child)->collision.type, rootVol.type);
    EXPECT_VEC3_NEAR(model.findPiece(child)->collision.scales, rootVol.scales, 1e-6f);
    const CollisionVolume lockedBefore = model.findPiece(locked)->collision;
    EXPECT_FALSE(copyCollisionToPiece(model, locked, rootVol));
    EXPECT_EQ(model.findPiece(locked)->collision.type, lockedBefore.type);
    EXPECT_FALSE(copyCollisionToPiece(model, 999, rootVol));
    EXPECT_FALSE(copyCollisionBetweenPieces(model, 999, child));
    EXPECT_FALSE(copyCollisionBetweenPieces(model, child, 999));
    EXPECT_TRUE(copyCollisionBetweenPieces(model, kRootPieceId, child));
    EXPECT_VEC3_NEAR(model.findPiece(child)->collision.scales, rootVol.scales, 1e-6f);
    EXPECT_FALSE(copyCollisionBetweenPieces(model, kRootPieceId, locked));
    EXPECT_EQ(model.findPiece(locked)->collision.type, lockedBefore.type);

    // Reset all.
    resetAllCollisions(model);
    for (const Piece& p : model.pieces) {
        EXPECT_FALSE(p.collision.enabled()) << p.name;
    }
    EXPECT_FALSE(model.unitCollision.enabled());
    EXPECT_FALSE(model.selectionCollision.enabled());
    model.unitCollision = makeVolume(CollisionType::Box, Vec3(1, 1, 1), Vec3(0));
    resetUnitCollision(model);
    EXPECT_FALSE(model.unitCollision.enabled());
    model.selectionCollision = makeVolume(CollisionType::Box, Vec3(1, 1, 1), Vec3(0));
    resetSelectionVolume(model);
    EXPECT_FALSE(model.selectionCollision.enabled());

    // Missing root returns false.
    Model noRoot = Model::makeDefault("noroot");
    noRoot.pieces.erase(noRoot.pieces.begin());
    EXPECT_FALSE(generateAllCollisions(noRoot, CollisionType::Box));
}

TEST(CollisionVolumesTest, SanitizeClampsAndValidates) {
    CollisionVolume v =
        makeVolume(CollisionType::Box, Vec3(0.0f, -5.0f, 0.005f), Vec3(1, 2, 3), Axis::Z);
    std::string error = "old";
    EXPECT_TRUE(sanitizeCollisionVolume(v, &error));
    EXPECT_TRUE(error.empty());
    EXPECT_NEAR(v.scales.x, 0.01f, 1e-6f);
    EXPECT_NEAR(v.scales.y, 0.01f, 1e-6f);
    EXPECT_NEAR(v.scales.z, 0.01f, 1e-6f);
    EXPECT_VEC3_NEAR(v.offsets, Vec3(1, 2, 3), 1e-6f);
    EXPECT_EQ(v.axis, Axis::Z);

    CollisionVolume valid =
        makeVolume(CollisionType::Sphere, Vec3(2, 3, 4), Vec3(0, 1, 0));
    EXPECT_TRUE(sanitizeCollisionVolume(valid));
    EXPECT_VEC3_NEAR(valid.scales, Vec3(2, 3, 4), 1e-6f);
    EXPECT_VEC3_NEAR(valid.offsets, Vec3(0, 1, 0), 1e-6f);

    CollisionVolume nonFinite =
        makeVolume(CollisionType::Box, Vec3(std::numeric_limits<float>::quiet_NaN(), 1, 1), Vec3(0));
    error.clear();
    EXPECT_FALSE(sanitizeCollisionVolume(nonFinite, &error));
    EXPECT_FALSE(error.empty());
    CollisionVolume infOffsets =
        makeVolume(CollisionType::Box, Vec3(1), Vec3(0, std::numeric_limits<float>::infinity(), 0));
    EXPECT_FALSE(sanitizeCollisionVolume(infOffsets, &error));

    CollisionVolume badType = makeVolume(static_cast<CollisionType>(99), Vec3(1), Vec3(0));
    EXPECT_FALSE(sanitizeCollisionVolume(badType, &error));
    CollisionVolume badAxis =
        makeVolume(CollisionType::Cylinder, Vec3(1), Vec3(0), static_cast<Axis>(7));
    EXPECT_FALSE(sanitizeCollisionVolume(badAxis, &error));

    // Disabled volumes keep numeric fields untouched (no clamping).
    CollisionVolume disabled =
        makeVolume(CollisionType::Disabled, Vec3(0, 0, 0), Vec3(0, 0, 0), Axis::X);
    EXPECT_TRUE(sanitizeCollisionVolume(disabled, &error));
    EXPECT_VEC3_NEAR(disabled.scales, Vec3(0), 1e-6f);
    EXPECT_VEC3_NEAR(disabled.offsets, Vec3(0), 1e-6f);
    EXPECT_EQ(disabled.axis, Axis::X);
    EXPECT_FALSE(disabled.enabled());
}

TEST(CollisionVolumesTest, CollisionFromBoundsTypeIsFinite) {
    const BoundingBox bounds = makeBox(Vec3(0, 0, 0), Vec3(1, 2, 3));
    for (CollisionType type : {CollisionType::Disabled, CollisionType::Ellipsoid,
                               CollisionType::Cylinder, CollisionType::Box,
                               CollisionType::Sphere}) {
        const CollisionVolume v = collisionFromBounds(bounds, type);
        EXPECT_EQ(v.type, type);
        EXPECT_TRUE(v.isFinite());
    }
}

// ---------------------------------------------------------------------------
// Wireframe
// ---------------------------------------------------------------------------

TEST(CollisionVolumesTest, WireframeBoxLines) {
    EXPECT_TRUE(collisionWireframeLines(makeVolume(CollisionType::Disabled, Vec3(1), Vec3(0))).empty());
    CollisionVolume nanVol = makeVolume(CollisionType::Box, Vec3(1), Vec3(0));
    nanVol.scales.x = std::numeric_limits<float>::quiet_NaN();
    EXPECT_TRUE(collisionWireframeLines(nanVol).empty());

    CollisionVolume box = makeVolume(CollisionType::Box, Vec3(2, 4, 6), Vec3(1, 2, 3));
    const std::vector<Vec3> lines = collisionWireframeLines(box, 12);
    ASSERT_EQ(lines.size(), 24u); // 12 edges * 2 points
    const PointBounds pb = boundsOf(lines);
    EXPECT_VEC3_NEAR(pb.min, Vec3(0, 0, 0), 1e-4f);
    EXPECT_VEC3_NEAR(pb.max, Vec3(2, 4, 6), 1e-4f);
    for (size_t i = 0; i + 1 < lines.size(); i += 2) {
        const Vec3& a = lines[i];
        const Vec3& b = lines[i + 1];
        // Axis-aligned segment lying on the box surface.
        int differing = 0;
        for (int axis = 0; axis < 3; ++axis) {
            if (!near(a[axis], b[axis], 1e-5f)) ++differing;
        }
        EXPECT_EQ(differing, 1);
        EXPECT_GE(std::min(a.x, b.x), pb.min.x - 1e-4f);
        EXPECT_LE(std::max(a.x, b.x), pb.max.x + 1e-4f);
        EXPECT_GE(std::min(a.y, b.y), pb.min.y - 1e-4f);
        EXPECT_LE(std::max(a.y, b.y), pb.max.y + 1e-4f);
        EXPECT_GE(std::min(a.z, b.z), pb.min.z - 1e-4f);
        EXPECT_LE(std::max(a.z, b.z), pb.max.z + 1e-4f);
    }
    // The 8 corners are present.
    for (int mask = 0; mask < 8; ++mask) {
        const Vec3 corner((mask & 1) ? 2.0f : 0.0f, (mask & 2) ? 4.0f : 0.0f,
                          (mask & 4) ? 6.0f : 0.0f);
        EXPECT_TRUE(containsPoint(lines, corner, 1e-4f)) << "corner " << mask;
    }

    // Box shapes are axis-aligned and ignore the axis field.
    const std::vector<Vec3> linesX = collisionWireframeLines(
        makeVolume(CollisionType::Box, Vec3(2, 4, 6), Vec3(1, 2, 3), Axis::X), 12);
    const std::vector<Vec3> linesZ = collisionWireframeLines(
        makeVolume(CollisionType::Box, Vec3(2, 4, 6), Vec3(1, 2, 3), Axis::Z), 12);
    ASSERT_EQ(linesX.size(), lines.size());
    for (size_t i = 0; i < lines.size(); ++i) {
        EXPECT_VEC3_NEAR(linesX[i], lines[i], 1e-6f);
        EXPECT_VEC3_NEAR(linesZ[i], lines[i], 1e-6f);
    }
}

TEST(CollisionVolumesTest, WireframeSphereAndEllipsoid) {
    const int segments = 8;
    const Vec3 center(1, 2, 3);
    CollisionVolume sphere = makeVolume(CollisionType::Sphere, Vec3(2, 2, 2), center);
    const std::vector<Vec3> sphereLines = collisionWireframeLines(sphere, segments);
    ASSERT_EQ(sphereLines.size(), static_cast<size_t>(3 * segments * 2));
    const PointBounds spb = boundsOf(sphereLines);
    EXPECT_VEC3_NEAR(spb.min, center - Vec3(1.0f), 1e-4f);
    EXPECT_VEC3_NEAR(spb.max, center + Vec3(1.0f), 1e-4f);
    for (const Vec3& p : sphereLines) {
        EXPECT_NEAR(glm::length(p - center), 1.0f, 1e-4f);
    }

    CollisionVolume ellipsoid = makeVolume(CollisionType::Ellipsoid, Vec3(4, 2, 6), center);
    const std::vector<Vec3> ellLines = collisionWireframeLines(ellipsoid, segments);
    ASSERT_EQ(ellLines.size(), static_cast<size_t>(3 * segments * 2));
    const PointBounds epb = boundsOf(ellLines);
    EXPECT_VEC3_NEAR(epb.min, center - Vec3(2, 1, 3), 1e-4f);
    EXPECT_VEC3_NEAR(epb.max, center + Vec3(2, 1, 3), 1e-4f);
    for (const Vec3& p : ellLines) {
        const float nx = (p.x - center.x) / 2.0f;
        const float ny = (p.y - center.y) / 1.0f;
        const float nz = (p.z - center.z) / 3.0f;
        // Every point lies on one of the three principal ellipses (one
        // normalized coordinate is zero, the sum of the other two squares is 1).
        const float sum = nx * nx + ny * ny + nz * nz;
        EXPECT_NEAR(sum, 1.0f, 1e-3f);
        const bool onPrincipalPlane = near(nx, 0.0f, 1e-4f) || near(ny, 0.0f, 1e-4f) ||
                                       near(nz, 0.0f, 1e-4f);
        EXPECT_TRUE(onPrincipalPlane);
    }
}

TEST(CollisionVolumesTest, WireframeCylinderAxes) {
    const int segments = 12;
    const Vec3 center(1, 2, 3);
    const Vec3 scales(2, 4, 6);
    const size_t expectedPoints = static_cast<size_t>(2 * (2 * segments + 4));

    for (Axis axis : {Axis::X, Axis::Y, Axis::Z}) {
        SCOPED_TRACE(static_cast<int>(axis));
        CollisionVolume cyl = makeVolume(CollisionType::Cylinder, scales, center, axis);
        const std::vector<Vec3> lines = collisionWireframeLines(cyl, segments);
        ASSERT_EQ(lines.size(), expectedPoints);
        const PointBounds pb = boundsOf(lines);
        EXPECT_VEC3_NEAR(pb.min, center - scales * 0.5f, 1e-4f);
        EXPECT_VEC3_NEAR(pb.max, center + scales * 0.5f, 1e-4f);

        const int axisIndex = static_cast<int>(axis);
        int capEdges = 0;
        int sideEdges = 0;
        const Vec3 half = scales * 0.5f;
        for (size_t i = 0; i + 1 < lines.size(); i += 2) {
            const Vec3& a = lines[i];
            const Vec3& b = lines[i + 1];
            if (near(a[axisIndex], b[axisIndex], 1e-4f)) {
                ++capEdges;
                // Cap circle lies at one cylinder end along the axis.
                const float along = a[axisIndex];
                EXPECT_TRUE(near(along, center[axisIndex] - half[axisIndex], 1e-4f) ||
                            near(along, center[axisIndex] + half[axisIndex], 1e-4f));
                // Endpoints lie on the elliptical cap rim.
                for (const Vec3& p : {a, b}) {
                    double rim = 0.0;
                    for (int k = 0; k < 3; ++k) {
                        if (k == axisIndex) continue;
                        const double n = (p[k] - center[k]) / half[k];
                        rim += n * n;
                    }
                    EXPECT_NEAR(rim, 1.0, 1e-3);
                }
            } else {
                ++sideEdges;
                // Side edges span the full length along the primary axis.
                const float lo = std::min(a[axisIndex], b[axisIndex]);
                const float hi = std::max(a[axisIndex], b[axisIndex]);
                EXPECT_NEAR(lo, center[axisIndex] - half[axisIndex], 1e-4f);
                EXPECT_NEAR(hi, center[axisIndex] + half[axisIndex], 1e-4f);
                // Other coordinates are constant along the side edge.
                for (int k = 0; k < 3; ++k) {
                    if (k == axisIndex) continue;
                    EXPECT_NEAR(a[k], b[k], 1e-4f);
                }
            }
        }
        EXPECT_EQ(capEdges, 2 * segments);
        EXPECT_EQ(sideEdges, 4);
    }
}

// ---------------------------------------------------------------------------
// Names, codes, parsing
// ---------------------------------------------------------------------------

TEST(CollisionVolumesTest, NamesCodesAndParsing) {
    EXPECT_EQ(static_cast<int>(CollisionType::Disabled), -1);
    EXPECT_EQ(static_cast<int>(CollisionType::Ellipsoid), 0);
    EXPECT_EQ(static_cast<int>(CollisionType::Cylinder), 1);
    EXPECT_EQ(static_cast<int>(CollisionType::Box), 2);
    EXPECT_EQ(static_cast<int>(CollisionType::Sphere), 3);
    EXPECT_EQ(static_cast<int>(Axis::X), 0);
    EXPECT_EQ(static_cast<int>(Axis::Y), 1);
    EXPECT_EQ(static_cast<int>(Axis::Z), 2);

    const CollisionVolume box = makeVolume(CollisionType::Box, Vec3(1), Vec3(0));
    const CollisionVolume sphere = makeVolume(CollisionType::Sphere, Vec3(1), Vec3(0));
    const CollisionVolume ellipsoid = makeVolume(CollisionType::Ellipsoid, Vec3(1), Vec3(0));
    const CollisionVolume cylX = makeVolume(CollisionType::Cylinder, Vec3(1), Vec3(0), Axis::X);
    const CollisionVolume cylY = makeVolume(CollisionType::Cylinder, Vec3(1), Vec3(0), Axis::Y);
    const CollisionVolume cylZ = makeVolume(CollisionType::Cylinder, Vec3(1), Vec3(0), Axis::Z);
    const CollisionVolume disabled = makeVolume(CollisionType::Disabled, Vec3(1), Vec3(0));

    EXPECT_EQ(collisionTypeDisplayName(box), "Box");
    EXPECT_EQ(collisionTypeDisplayName(sphere), "Sphere");
    EXPECT_EQ(collisionTypeDisplayName(ellipsoid), "Ellipsoid");
    EXPECT_EQ(collisionTypeDisplayName(cylX), "CylinderX");
    EXPECT_EQ(collisionTypeDisplayName(cylY), "CylinderY");
    EXPECT_EQ(collisionTypeDisplayName(cylZ), "CylinderZ");
    EXPECT_EQ(collisionTypeDisplayName(disabled), "Disabled");

    EXPECT_EQ(collisionTypeBaseName(box), "Box");
    EXPECT_EQ(collisionTypeBaseName(sphere), "Sphere");
    EXPECT_EQ(collisionTypeBaseName(ellipsoid), "Ellipsoid");
    EXPECT_EQ(collisionTypeBaseName(cylX), "Cylinder");
    EXPECT_EQ(collisionTypeBaseName(cylY), "Cylinder");
    EXPECT_EQ(collisionTypeBaseName(cylZ), "Cylinder");
    EXPECT_EQ(collisionTypeBaseName(disabled), "Disabled");

    EXPECT_EQ(collisionTypeCode(disabled), -1);
    EXPECT_EQ(collisionTypeCode(ellipsoid), 0);
    EXPECT_EQ(collisionTypeCode(cylX), 1);
    EXPECT_EQ(collisionTypeCode(box), 2);
    EXPECT_EQ(collisionTypeCode(sphere), 3);
    EXPECT_EQ(collisionAxisCode(cylX), 0);
    EXPECT_EQ(collisionAxisCode(cylY), 1);
    EXPECT_EQ(collisionAxisCode(cylZ), 2);

    // Parse roundtrips for every display name (case/space insensitive).
    for (const CollisionVolume& source : {box, sphere, ellipsoid, cylX, cylY, cylZ, disabled}) {
        CollisionVolume parsed =
            makeVolume(CollisionType::Box, Vec3(9, 8, 7), Vec3(1, 2, 3), Axis::X);
        const std::string name = collisionTypeDisplayName(source);
        EXPECT_TRUE(parseCollisionTypeName(name, parsed)) << name;
        EXPECT_EQ(parsed.type, source.type) << name;
        if (source.type == CollisionType::Cylinder) {
            EXPECT_EQ(parsed.axis, source.axis) << name;
        }
        // Existing finite scales/offsets are preserved.
        EXPECT_VEC3_NEAR(parsed.scales, Vec3(9, 8, 7), 1e-6f);
        EXPECT_VEC3_NEAR(parsed.offsets, Vec3(1, 2, 3), 1e-6f);
    }

    CollisionVolume parsed;
    EXPECT_TRUE(parseCollisionTypeName("  cylinderz  ", parsed));
    EXPECT_EQ(parsed.type, CollisionType::Cylinder);
    EXPECT_EQ(parsed.axis, Axis::Z);
    EXPECT_TRUE(parseCollisionTypeName("ELLIPSOID", parsed));
    EXPECT_EQ(parsed.type, CollisionType::Ellipsoid);
    EXPECT_TRUE(parseCollisionTypeName("ellipsoid", parsed));
    EXPECT_EQ(parsed.type, CollisionType::Ellipsoid);
    EXPECT_TRUE(parseCollisionTypeName("cylinder", parsed));
    EXPECT_EQ(parsed.type, CollisionType::Cylinder);
    EXPECT_EQ(parsed.axis, Axis::Y);
    EXPECT_TRUE(parseCollisionTypeName("disabled", parsed));
    EXPECT_FALSE(parsed.enabled());
    EXPECT_TRUE(parseCollisionTypeName("none", parsed));
    EXPECT_FALSE(parsed.enabled());
    EXPECT_TRUE(parseCollisionTypeName("off", parsed));
    EXPECT_FALSE(parsed.enabled());

    CollisionVolume unchanged =
        makeVolume(CollisionType::Sphere, Vec3(2, 2, 2), Vec3(0), Axis::Z);
    EXPECT_FALSE(parseCollisionTypeName("bogus", unchanged));
    EXPECT_FALSE(parseCollisionTypeName("", unchanged));
    EXPECT_FALSE(parseCollisionTypeName("cylinderw", unchanged));
    EXPECT_EQ(unchanged.type, CollisionType::Sphere);
    EXPECT_EQ(unchanged.axis, Axis::Z);
    EXPECT_VEC3_NEAR(unchanged.scales, Vec3(2, 2, 2), 1e-6f);

    // Non-finite stored values are sanitized to defaults while parsing.
    CollisionVolume nanOut;
    nanOut.scales = Vec3(std::numeric_limits<float>::quiet_NaN(), 2, 2);
    nanOut.offsets = Vec3(std::numeric_limits<float>::infinity(), 0, 0);
    EXPECT_TRUE(parseCollisionTypeName("sphere", nanOut));
    EXPECT_TRUE(nanOut.isFinite());
    EXPECT_EQ(nanOut.type, CollisionType::Sphere);

    // Box display names never get an axis suffix; axis field stays unchanged by
    // wireframe/display (no implicit rotation behavior).
    CollisionVolume boxX = makeVolume(CollisionType::Box, Vec3(1), Vec3(0), Axis::X);
    EXPECT_EQ(collisionTypeDisplayName(boxX), "Box");
    EXPECT_EQ(collisionTypeBaseName(boxX), "Box");
}

} // namespace
} // namespace rme
