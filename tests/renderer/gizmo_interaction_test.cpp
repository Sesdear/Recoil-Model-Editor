#include <gtest/gtest.h>

#include "TestUtils.h"
#include "renderer/Camera.h"
#include "renderer/GizmoInteraction.h"
#include "renderer/SceneEval.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

namespace rme::renderer {
namespace {

using namespace rme::test;

constexpr int kWidth = 800;
constexpr int kHeight = 600;

Camera frontCamera(float distance = 10.0f) {
    Camera camera;
    camera.setOrbit(Vec3(0.0f), distance, 0.0f, 0.0f); // eye on +Z looking along -Z
    return camera;
}

Vec2 projectOrFail(const Camera& camera, const Vec3& p) {
    const ScreenPoint sp = camera.project(p, kWidth, kHeight);
    EXPECT_TRUE(sp.visible);
    return Vec2(sp.x, sp.y);
}

PlaneHandleQuad makeRectQuad(float x0, float y0, float x1, float y1, bool ok = true) {
    PlaneHandleQuad quad;
    quad.ok = ok;
    quad.p[0] = Vec2(x0, y0);
    quad.p[1] = Vec2(x1, y0);
    quad.p[2] = Vec2(x1, y1);
    quad.p[3] = Vec2(x0, y1);
    return quad;
}

// Ray passing exactly through `point` at t = 4 along a fixed slanted direction.
Ray rayThroughPoint(const Vec3& point) {
    Ray ray;
    const Vec3 dir = glm::normalize(Vec3(0.3f, -0.2f, -1.0f));
    ray.direction = dir;
    ray.origin = point - dir * 4.0f;
    return ray;
}

Mesh makeTriMesh(const std::vector<Vec3>& positions) {
    Mesh mesh;
    for (const Vec3& p : positions) {
        Vertex v;
        v.position = p;
        mesh.vertices.push_back(v);
    }
    if (mesh.vertices.size() >= 3) mesh.indices = {0, 1, 2};
    return mesh;
}

Piece makePiece(PieceId id, PieceId parent, const Vec3& translation,
                const std::vector<Vec3>& vertices, bool marker = false, bool visible = true,
                const Vec3& scale = Vec3(1.0f)) {
    Piece piece;
    piece.id = id;
    piece.parent = parent;
    piece.transform.position = translation;
    piece.transform.scale = scale;
    piece.marker = marker;
    piece.visible = visible;
    piece.mesh = makeTriMesh(vertices);
    return piece;
}

Model makeModel(std::vector<Piece> pieces) {
    Model model;
    model.nextPieceId = 1;
    for (const Piece& p : pieces) {
        model.nextPieceId = std::max(model.nextPieceId, p.id + 1);
    }
    model.pieces = std::move(pieces);
    return model;
}

// ---------------------------------------------------------------------------
// Handle mapping
// ---------------------------------------------------------------------------

TEST(GizmoInteractionMappingTest, AxisHandles) {
    EXPECT_EQ(axisIndexForHandle(GizmoHandle::X), 0);
    EXPECT_EQ(axisIndexForHandle(GizmoHandle::Y), 1);
    EXPECT_EQ(axisIndexForHandle(GizmoHandle::Z), 2);
    EXPECT_EQ(axisIndexForHandle(GizmoHandle::None), -1);
    EXPECT_EQ(axisIndexForHandle(GizmoHandle::Center), -1);
    EXPECT_EQ(axisIndexForHandle(GizmoHandle::PlaneXY), -1);
    EXPECT_EQ(axisIndexForHandle(GizmoHandle::PlaneXZ), -1);
    EXPECT_EQ(axisIndexForHandle(GizmoHandle::PlaneYZ), -1);
}

TEST(GizmoInteractionMappingTest, PlaneHandles) {
    EXPECT_FALSE(isPlaneHandle(GizmoHandle::None));
    EXPECT_FALSE(isPlaneHandle(GizmoHandle::X));
    EXPECT_FALSE(isPlaneHandle(GizmoHandle::Y));
    EXPECT_FALSE(isPlaneHandle(GizmoHandle::Z));
    EXPECT_FALSE(isPlaneHandle(GizmoHandle::Center));
    EXPECT_TRUE(isPlaneHandle(GizmoHandle::PlaneXY));
    EXPECT_TRUE(isPlaneHandle(GizmoHandle::PlaneXZ));
    EXPECT_TRUE(isPlaneHandle(GizmoHandle::PlaneYZ));

    EXPECT_EQ(planeAxisA(GizmoHandle::PlaneXY), 0);
    EXPECT_EQ(planeAxisB(GizmoHandle::PlaneXY), 1);
    EXPECT_EQ(planeAxisA(GizmoHandle::PlaneXZ), 0);
    EXPECT_EQ(planeAxisB(GizmoHandle::PlaneXZ), 2);
    EXPECT_EQ(planeAxisA(GizmoHandle::PlaneYZ), 1);
    EXPECT_EQ(planeAxisB(GizmoHandle::PlaneYZ), 2);
    for (GizmoHandle h : {GizmoHandle::None, GizmoHandle::X, GizmoHandle::Y, GizmoHandle::Z,
                          GizmoHandle::Center}) {
        EXPECT_EQ(planeAxisA(h), -1);
        EXPECT_EQ(planeAxisB(h), -1);
    }

    EXPECT_EQ(planeHandleForAxes(0, 1), GizmoHandle::PlaneXY);
    EXPECT_EQ(planeHandleForAxes(1, 0), GizmoHandle::PlaneXY);
    EXPECT_EQ(planeHandleForAxes(0, 2), GizmoHandle::PlaneXZ);
    EXPECT_EQ(planeHandleForAxes(2, 0), GizmoHandle::PlaneXZ);
    EXPECT_EQ(planeHandleForAxes(1, 2), GizmoHandle::PlaneYZ);
    EXPECT_EQ(planeHandleForAxes(2, 1), GizmoHandle::PlaneYZ);
    EXPECT_EQ(planeHandleForAxes(0, 0), GizmoHandle::None);
    EXPECT_EQ(planeHandleForAxes(1, 1), GizmoHandle::None);
    EXPECT_EQ(planeHandleForAxes(-1, 0), GizmoHandle::None);
    EXPECT_EQ(planeHandleForAxes(0, 3), GizmoHandle::None);
    EXPECT_EQ(planeHandleForAxes(3, 2), GizmoHandle::None);
}

// ---------------------------------------------------------------------------
// Plane handle projection & hit testing
// ---------------------------------------------------------------------------

TEST(GizmoInteractionPlaneTest, ProjectsCornersInAxisPairOrder) {
    const Camera camera = frontCamera();
    // Y matches the camera height so the XZ plane is exactly edge-on.
    const Vec3 origin(0.5f, 0.0f, 0.0f);
    const Mat3 basis(1.0f);
    const float axisLen = 5.0f;
    const float offsetFactor = 0.4f;
    const float offset = axisLen * offsetFactor;

    const auto quads = projectPlaneHandles(camera, origin, basis, axisLen, kWidth, kHeight, offsetFactor);
    static constexpr int kPairs[3][2] = {{0, 1}, {0, 2}, {1, 2}};
    for (int i = 0; i < 3; ++i) {
        const PlaneHandleQuad& quad = quads[static_cast<size_t>(i)];
        ASSERT_TRUE(quad.ok) << "quad " << i;
        const int a = kPairs[i][0];
        const int b = kPairs[i][1];
        const Vec3 aVec = basis[a];
        const Vec3 bVec = basis[b];
        const Vec3 corners[4] = {
            origin,
            origin + aVec * offset,
            origin + (aVec + bVec) * offset,
            origin + bVec * offset,
        };
        for (int c = 0; c < 4; ++c) {
            const Vec2 expected = projectOrFail(camera, corners[c]);
            EXPECT_NEAR(quad.p[c].x, expected.x, 1e-3f) << "quad " << i << " corner " << c;
            EXPECT_NEAR(quad.p[c].y, expected.y, 1e-3f) << "quad " << i << " corner " << c;
        }
    }

    // XY and YZ are non-degenerate from the front; XZ is edge-on (degenerate).
    EXPECT_TRUE(pointInQuad2D(quads[0], projectOrFail(camera, origin + Vec3(0.5f, 0.5f, 0.0f) * offset)));
    EXPECT_FALSE(pointInQuad2D(quads[1], projectOrFail(camera, origin + Vec3(0.5f, 0.0f, 0.5f) * offset)));
    EXPECT_TRUE(pointInQuad2D(quads[2], projectOrFail(camera, origin + Vec3(0.0f, 0.5f, 0.5f) * offset)));

    const GizmoHandle hitXY = hitTestPlaneHandles(
        quads, projectOrFail(camera, origin + Vec3(0.5f, 0.5f, 0.0f) * offset));
    EXPECT_EQ(hitXY, GizmoHandle::PlaneXY);
    const GizmoHandle hitYZ = hitTestPlaneHandles(
        quads, projectOrFail(camera, origin + Vec3(0.0f, 0.5f, 0.5f) * offset));
    EXPECT_EQ(hitYZ, GizmoHandle::PlaneYZ);
}

TEST(GizmoInteractionPlaneTest, InvalidProjectionInputsYieldNotOk) {
    const Camera camera = frontCamera();

    const auto behind = projectPlaneHandles(camera, Vec3(0.0f, 0.0f, 20.0f), Mat3(1.0f), 5.0f, kWidth,
                                            kHeight);
    for (const PlaneHandleQuad& quad : behind) EXPECT_FALSE(quad.ok);

    // Origin near the camera plane: some corners fall behind the eye.
    const auto partial = projectPlaneHandles(camera, Vec3(0.0f, 0.0f, 9.5f), Mat3(1.0f), 5.0f, kWidth,
                                             kHeight, 0.4f);
    EXPECT_TRUE(partial[0].ok);
    EXPECT_FALSE(partial[1].ok);
    EXPECT_FALSE(partial[2].ok);

    const float nan = std::numeric_limits<float>::quiet_NaN();
    for (const auto& bad : {
             projectPlaneHandles(camera, Vec3(0.0f), Mat3(1.0f), 0.0f, kWidth, kHeight),
             projectPlaneHandles(camera, Vec3(0.0f), Mat3(1.0f), -2.0f, kWidth, kHeight),
             projectPlaneHandles(camera, Vec3(0.0f), Mat3(1.0f), nan, kWidth, kHeight),
             projectPlaneHandles(camera, Vec3(0.0f), Mat3(1.0f), 5.0f, kWidth, kHeight, nan),
             projectPlaneHandles(camera, Vec3(nan, 0.0f, 0.0f), Mat3(1.0f), 5.0f, kWidth, kHeight),
         }) {
        for (const PlaneHandleQuad& quad : bad) EXPECT_FALSE(quad.ok);
    }

    Mat3 badBasis(1.0f);
    badBasis[0] = Vec3(0.0f);
    const auto zeroAxis = projectPlaneHandles(camera, Vec3(0.0f), badBasis, 5.0f, kWidth, kHeight);
    // The quad uses axis 0 in XY and XZ: columns collapse to the origin (still
    // projectable), while YZ keeps both valid axes.
    EXPECT_FALSE(pointInQuad2D(zeroAxis[0], Vec2(400.0f, 300.0f)));
}

TEST(GizmoInteractionPlaneTest, PointInQuadContainment) {
    const PlaneHandleQuad rect = makeRectQuad(0.0f, 0.0f, 10.0f, 10.0f);
    EXPECT_TRUE(pointInQuad2D(rect, Vec2(5.0f, 5.0f)));
    EXPECT_TRUE(pointInQuad2D(rect, Vec2(0.0f, 5.0f)));
    EXPECT_TRUE(pointInQuad2D(rect, Vec2(10.0f, 10.0f)));
    EXPECT_TRUE(pointInQuad2D(rect, Vec2(5.0f, 0.0f)));
    EXPECT_FALSE(pointInQuad2D(rect, Vec2(-0.01f, 5.0f)));
    EXPECT_FALSE(pointInQuad2D(rect, Vec2(10.01f, 5.0f)));
    EXPECT_FALSE(pointInQuad2D(rect, Vec2(5.0f, -0.5f)));
    EXPECT_FALSE(pointInQuad2D(rect, Vec2(5.0f, 10.5f)));

    // Clockwise winding is handled identically.
    PlaneHandleQuad clockwise = rect;
    std::swap(clockwise.p[1], clockwise.p[3]);
    EXPECT_TRUE(pointInQuad2D(clockwise, Vec2(5.0f, 5.0f)));
    EXPECT_FALSE(pointInQuad2D(clockwise, Vec2(-1.0f, 5.0f)));

    PlaneHandleQuad notOk = rect;
    notOk.ok = false;
    EXPECT_FALSE(pointInQuad2D(notOk, Vec2(5.0f, 5.0f)));

    const float nan = std::numeric_limits<float>::quiet_NaN();
    EXPECT_FALSE(pointInQuad2D(rect, Vec2(nan, 5.0f)));

    PlaneHandleQuad degenerate;
    degenerate.ok = true;
    degenerate.p[0] = Vec2(0.0f, 0.0f);
    degenerate.p[1] = Vec2(1.0f, 1.0f);
    degenerate.p[2] = Vec2(2.0f, 2.0f);
    degenerate.p[3] = Vec2(3.0f, 3.0f);
    EXPECT_FALSE(pointInQuad2D(degenerate, Vec2(1.5f, 1.5f)));

    PlaneHandleQuad collapsed;
    collapsed.ok = true;
    for (Vec2& p : collapsed.p) p = Vec2(4.0f, 5.0f);
    EXPECT_FALSE(pointInQuad2D(collapsed, Vec2(4.0f, 5.0f)));
}

TEST(GizmoInteractionPlaneTest, HitTestChoosesSmallestAreaAndSupportsInflation) {
    std::array<PlaneHandleQuad, 3> quads{};
    EXPECT_EQ(hitTestPlaneHandles(quads, Vec2(5.0f, 5.0f)), GizmoHandle::None);

    quads[0] = makeRectQuad(0.0f, 0.0f, 10.0f, 10.0f);  // XY, area 100
    quads[1] = makeRectQuad(4.0f, 4.0f, 6.0f, 6.0f);    // XZ, area 4
    quads[2] = makeRectQuad(20.0f, 20.0f, 30.0f, 30.0f); // YZ, area 100
    EXPECT_EQ(hitTestPlaneHandles(quads, Vec2(5.0f, 5.0f)), GizmoHandle::PlaneXZ);
    EXPECT_EQ(hitTestPlaneHandles(quads, Vec2(4.0f, 4.0f)), GizmoHandle::PlaneXZ);
    EXPECT_EQ(hitTestPlaneHandles(quads, Vec2(1.0f, 1.0f)), GizmoHandle::PlaneXY);
    EXPECT_EQ(hitTestPlaneHandles(quads, Vec2(25.0f, 25.0f)), GizmoHandle::PlaneYZ);
    EXPECT_EQ(hitTestPlaneHandles(quads, Vec2(15.0f, 15.0f)), GizmoHandle::None);

    // Equal areas: first matching handle in XY/XZ/YZ order wins.
    quads[1] = makeRectQuad(0.0f, 0.0f, 10.0f, 10.0f);
    EXPECT_EQ(hitTestPlaneHandles(quads, Vec2(5.0f, 5.0f)), GizmoHandle::PlaneXY);

    // Inflation tolerance.
    std::array<PlaneHandleQuad, 3> single{};
    single[0] = makeRectQuad(0.0f, 0.0f, 10.0f, 10.0f);
    EXPECT_EQ(hitTestPlaneHandles(single, Vec2(-1.5f, 5.0f)), GizmoHandle::None);
    EXPECT_EQ(hitTestPlaneHandles(single, Vec2(-1.5f, 5.0f), 2.0f), GizmoHandle::PlaneXY);
    EXPECT_EQ(hitTestPlaneHandles(single, Vec2(-2.5f, 5.0f), 2.0f), GizmoHandle::None);
    EXPECT_EQ(hitTestPlaneHandles(single, Vec2(11.5f, 5.0f), 2.0f), GizmoHandle::PlaneXY);

    // Invalid / degenerate quads never match.
    single[0] = makeRectQuad(0.0f, 0.0f, 10.0f, 10.0f, false);
    EXPECT_EQ(hitTestPlaneHandles(single, Vec2(5.0f, 5.0f)), GizmoHandle::None);
    PlaneHandleQuad degenerate;
    degenerate.ok = true;
    degenerate.p[0] = Vec2(0.0f, 0.0f);
    degenerate.p[1] = Vec2(1.0f, 1.0f);
    degenerate.p[2] = Vec2(2.0f, 2.0f);
    degenerate.p[3] = Vec2(3.0f, 3.0f);
    single[0] = degenerate;
    EXPECT_EQ(hitTestPlaneHandles(single, Vec2(1.5f, 1.5f)), GizmoHandle::None);

    const float nan = std::numeric_limits<float>::quiet_NaN();
    EXPECT_EQ(hitTestPlaneHandles(quads, Vec2(nan, 5.0f)), GizmoHandle::None);
}

// ---------------------------------------------------------------------------
// Plane drag math
// ---------------------------------------------------------------------------

TEST(GizmoInteractionDragTest, PlaneDragOnAllThreePlanes) {
    const Ray pressRay = rayThroughPoint(Vec3(0.0f));
    Vec3 delta(0.0f);

    // XY plane (normal Z).
    ASSERT_TRUE(computePlaneDragDelta(rayThroughPoint(Vec3(1.5f, -0.25f, 0.0f)), pressRay, Vec3(0.0f),
                                      Vec3(0.0f, 0.0f, 1.0f), Vec3(1.0f, 0.0f, 0.0f),
                                      Vec3(0.0f, 1.0f, 0.0f), 1.0f, false, &delta));
    EXPECT_VEC3_NEAR(delta, Vec3(1.5f, -0.25f, 0.0f), 1e-4f);

    // XZ plane (normal Y).
    ASSERT_TRUE(computePlaneDragDelta(rayThroughPoint(Vec3(1.0f, 0.0f, -2.0f)), pressRay, Vec3(0.0f),
                                      Vec3(0.0f, 1.0f, 0.0f), Vec3(1.0f, 0.0f, 0.0f),
                                      Vec3(0.0f, 0.0f, 1.0f), 1.0f, false, &delta));
    EXPECT_VEC3_NEAR(delta, Vec3(1.0f, 0.0f, -2.0f), 1e-4f);

    // YZ plane (normal X).
    ASSERT_TRUE(computePlaneDragDelta(rayThroughPoint(Vec3(0.0f, 2.0f, 3.0f)), pressRay, Vec3(0.0f),
                                      Vec3(1.0f, 0.0f, 0.0f), Vec3(0.0f, 1.0f, 0.0f),
                                      Vec3(0.0f, 0.0f, 1.0f), 1.0f, false, &delta));
    EXPECT_VEC3_NEAR(delta, Vec3(0.0f, 2.0f, 3.0f), 1e-4f);

    // Non-zero origin: plane through z=1, both rays hit that plane.
    ASSERT_TRUE(computePlaneDragDelta(rayThroughPoint(Vec3(2.0f, 3.0f, 1.0f)),
                                      rayThroughPoint(Vec3(0.0f, 0.0f, 1.0f)), Vec3(1.0f, 0.0f, 1.0f),
                                      Vec3(0.0f, 0.0f, 1.0f), Vec3(1.0f, 0.0f, 0.0f),
                                      Vec3(0.0f, 1.0f, 0.0f), 1.0f, false, &delta));
    EXPECT_VEC3_NEAR(delta, Vec3(2.0f, 3.0f, 0.0f), 1e-4f);
}

TEST(GizmoInteractionDragTest, PlaneDragSnapProjectsAndReconstructs) {
    const Ray pressRay = rayThroughPoint(Vec3(0.0f));
    Vec3 delta(0.0f);

    ASSERT_TRUE(computePlaneDragDelta(rayThroughPoint(Vec3(1.4f, -0.8f, 0.0f)), pressRay, Vec3(0.0f),
                                      Vec3(0.0f, 0.0f, 1.0f), Vec3(1.0f, 0.0f, 0.0f),
                                      Vec3(0.0f, 1.0f, 0.0f), 0.5f, true, &delta));
    EXPECT_VEC3_NEAR(delta, Vec3(1.5f, -1.0f, 0.0f), 1e-4f);

    // Rotated local axes: world delta reconstructed from snapped axis projections.
    ASSERT_TRUE(computePlaneDragDelta(rayThroughPoint(Vec3(1.2f, 0.4f, 0.0f)), pressRay, Vec3(0.0f),
                                      Vec3(0.0f, 0.0f, 1.0f), Vec3(0.0f, 1.0f, 0.0f),
                                      Vec3(-1.0f, 0.0f, 0.0f), 1.0f, true, &delta));
    EXPECT_VEC3_NEAR(delta, Vec3(1.0f, 0.0f, 0.0f), 1e-4f);

    // Non-unit axis inputs are normalized before projection/snapping.
    ASSERT_TRUE(computePlaneDragDelta(rayThroughPoint(Vec3(1.2f, 0.4f, 0.0f)), pressRay, Vec3(0.0f),
                                      Vec3(0.0f, 0.0f, 1.0f), Vec3(2.0f, 0.0f, 0.0f),
                                      Vec3(0.0f, 3.0f, 0.0f), 1.0f, true, &delta));
    EXPECT_VEC3_NEAR(delta, Vec3(1.0f, 0.0f, 0.0f), 1e-4f);
}

TEST(GizmoInteractionDragTest, PlaneDragInvalidInputsFail) {
    const Ray good = rayThroughPoint(Vec3(1.0f, 0.0f, 0.0f));
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const Vec3 sentinel(7.0f, 8.0f, 9.0f);
    Vec3 delta = sentinel;

    // Ray parallel to the plane.
    Ray parallel;
    parallel.origin = Vec3(0.0f, 0.0f, 1.0f);
    parallel.direction = Vec3(1.0f, 0.0f, 0.0f);
    EXPECT_FALSE(computePlaneDragDelta(parallel, good, Vec3(0.0f), Vec3(0.0f, 0.0f, 1.0f),
                                       Vec3(1.0f, 0.0f, 0.0f), Vec3(0.0f, 1.0f, 0.0f), 1.0f, false,
                                       &delta));
    EXPECT_FALSE(computePlaneDragDelta(good, parallel, Vec3(0.0f), Vec3(0.0f, 0.0f, 1.0f),
                                       Vec3(1.0f, 0.0f, 0.0f), Vec3(0.0f, 1.0f, 0.0f), 1.0f, false,
                                       &delta));

    // Zero / non-finite inputs.
    EXPECT_FALSE(computePlaneDragDelta(good, good, Vec3(0.0f), Vec3(0.0f), Vec3(1.0f, 0.0f, 0.0f),
                                       Vec3(0.0f, 1.0f, 0.0f), 1.0f, false, &delta));
    EXPECT_FALSE(computePlaneDragDelta(good, good, Vec3(nan, 0.0f, 0.0f), Vec3(0.0f, 0.0f, 1.0f),
                                       Vec3(1.0f, 0.0f, 0.0f), Vec3(0.0f, 1.0f, 0.0f), 1.0f, false,
                                       &delta));
    Ray zeroDir;
    zeroDir.origin = Vec3(0.0f);
    zeroDir.direction = Vec3(0.0f);
    EXPECT_FALSE(computePlaneDragDelta(zeroDir, good, Vec3(0.0f), Vec3(0.0f, 0.0f, 1.0f),
                                       Vec3(1.0f, 0.0f, 0.0f), Vec3(0.0f, 1.0f, 0.0f), 1.0f, false,
                                       &delta));

    // Snap requires a valid positive step and valid axes.
    for (float step : {0.0f, -0.5f, nan}) {
        EXPECT_FALSE(computePlaneDragDelta(good, good, Vec3(0.0f), Vec3(0.0f, 0.0f, 1.0f),
                                           Vec3(1.0f, 0.0f, 0.0f), Vec3(0.0f, 1.0f, 0.0f), step, true,
                                           &delta));
    }
    EXPECT_FALSE(computePlaneDragDelta(good, good, Vec3(0.0f), Vec3(0.0f, 0.0f, 1.0f), Vec3(0.0f),
                                       Vec3(0.0f, 1.0f, 0.0f), 1.0f, true, &delta));
    EXPECT_FALSE(computePlaneDragDelta(good, good, Vec3(0.0f), Vec3(0.0f, 0.0f, 1.0f),
                                       Vec3(1.0f, 0.0f, 0.0f), Vec3(nan, 1.0f, 0.0f), 1.0f, true,
                                       &delta));

    EXPECT_EQ(delta, sentinel);
}

// ---------------------------------------------------------------------------
// Axis drag math
// ---------------------------------------------------------------------------

TEST(GizmoInteractionDragTest, AxisDragUsesClosestLineParameter) {
    // Ray crosses the X axis at (2, 0, 0), giving t = 2.
    Ray current;
    current.origin = Vec3(2.0f, 1.0f, 0.0f);
    current.direction = Vec3(0.0f, -1.0f, 0.0f);
    Ray press;
    press.origin = Vec3(0.0f, 0.0f, 5.0f);
    press.direction = Vec3(0.0f, 0.0f, -1.0f);
    Vec3 delta(0.0f);

    ASSERT_TRUE(computeAxisDragDelta(current, press, Vec3(0.0f), Vec3(1.0f, 0.0f, 0.0f), true, 0.5f,
                                     false, Vec3(0.0f), Vec3(0.0f, 0.0f, 1.0f), &delta));
    EXPECT_VEC3_NEAR(delta, Vec3(1.5f, 0.0f, 0.0f), 1e-4f);

    // Non-unit axis is normalized; t remains a world distance along the line.
    ASSERT_TRUE(computeAxisDragDelta(current, press, Vec3(0.0f), Vec3(2.0f, 0.0f, 0.0f), true, 0.5f,
                                     false, Vec3(0.0f), Vec3(0.0f, 0.0f, 1.0f), &delta));
    EXPECT_VEC3_NEAR(delta, Vec3(1.5f, 0.0f, 0.0f), 1e-4f);

    // Negative axis direction: t is measured along the normalized direction,
    // so the crossing at x=2 is t=-2 and axisParam0=-5 gives a +3 step -> -3 X.
    ASSERT_TRUE(computeAxisDragDelta(current, press, Vec3(0.0f), Vec3(-1.0f, 0.0f, 0.0f), true, -5.0f,
                                     false, Vec3(0.0f), Vec3(0.0f, 0.0f, 1.0f), &delta));
    EXPECT_VEC3_NEAR(delta, Vec3(-3.0f, 0.0f, 0.0f), 1e-4f);
}

TEST(GizmoInteractionDragTest, AxisDragFallsBackToCameraPlane) {
    const Vec3 origin(0.0f, 0.0f, 0.0f);
    const Vec3 axis(0.0f, 1.0f, 0.0f);
    const Vec3 planeNormal(0.0f, 0.0f, 1.0f);
    const Vec3 pressPlaneHit(0.0f, 0.0f, 0.0f);
    Ray press;
    press.origin = Vec3(0.0f, 0.0f, 5.0f);
    press.direction = Vec3(0.0f, 0.0f, -1.0f);
    Vec3 delta(0.0f);

    // Ray hits camera plane at (1.5, 2.5, 0): axis delta is the Y projection.
    ASSERT_TRUE(computeAxisDragDelta(rayThroughPoint(Vec3(1.5f, 2.5f, 0.0f)), press, origin, axis, false,
                                     0.0f, true, pressPlaneHit, planeNormal, &delta));
    EXPECT_VEC3_NEAR(delta, Vec3(0.0f, 2.5f, 0.0f), 1e-4f);

    // Press plane hit offset subtraction.
    ASSERT_TRUE(computeAxisDragDelta(rayThroughPoint(Vec3(1.5f, 2.5f, 0.0f)), press, origin, axis, false,
                                     0.0f, true, Vec3(0.0f, 1.0f, 0.0f), planeNormal, &delta));
    EXPECT_VEC3_NEAR(delta, Vec3(0.0f, 1.5f, 0.0f), 1e-4f);
}

TEST(GizmoInteractionDragTest, AxisDragInvalidInputsFail) {
    Ray current = rayThroughPoint(Vec3(1.0f, 2.0f, 0.0f));
    Ray press;
    press.origin = Vec3(0.0f, 0.0f, 5.0f);
    press.direction = Vec3(0.0f, 0.0f, -1.0f);
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const Vec3 sentinel(1.0f, 2.0f, 3.0f);
    Vec3 delta = sentinel;

    // Neither axis param valid nor plane fallback available.
    EXPECT_FALSE(computeAxisDragDelta(current, press, Vec3(0.0f), Vec3(1.0f, 0.0f, 0.0f), false, 0.0f,
                                      false, Vec3(0.0f), Vec3(0.0f, 0.0f, 1.0f), &delta));

    // Zero / non-finite axis or origin.
    EXPECT_FALSE(computeAxisDragDelta(current, press, Vec3(0.0f), Vec3(0.0f), true, 0.0f, false,
                                      Vec3(0.0f), Vec3(0.0f, 0.0f, 1.0f), &delta));
    EXPECT_FALSE(computeAxisDragDelta(current, press, Vec3(nan, 0.0f, 0.0f), Vec3(1.0f, 0.0f, 0.0f),
                                      true, 0.0f, false, Vec3(0.0f), Vec3(0.0f, 0.0f, 1.0f), &delta));
    EXPECT_FALSE(computeAxisDragDelta(current, press, Vec3(0.0f), Vec3(1.0f, 0.0f, 0.0f), true, nan,
                                      false, Vec3(0.0f), Vec3(0.0f, 0.0f, 1.0f), &delta));

    // Ray parallel to axis cannot use the line parameter; fallback also fails
    // when the camera plane normal is zero.
    Ray parallel;
    parallel.origin = Vec3(0.0f, 1.0f, 1.0f);
    parallel.direction = Vec3(1.0f, 0.0f, 0.0f);
    EXPECT_FALSE(computeAxisDragDelta(parallel, press, Vec3(0.0f), Vec3(1.0f, 0.0f, 0.0f), true, 0.0f,
                                      true, Vec3(0.0f), Vec3(0.0f), &delta));

    // Zero-direction ray.
    Ray zeroDir;
    zeroDir.origin = Vec3(0.0f);
    zeroDir.direction = Vec3(0.0f);
    EXPECT_FALSE(computeAxisDragDelta(zeroDir, press, Vec3(0.0f), Vec3(1.0f, 0.0f, 0.0f), true, 0.0f,
                                      false, Vec3(0.0f), Vec3(0.0f, 0.0f, 1.0f), &delta));

    EXPECT_EQ(delta, sentinel);
}

// ---------------------------------------------------------------------------
// Vertex snapping
// ---------------------------------------------------------------------------

TEST(GizmoInteractionVertexSnapTest, SkipsHiddenMarkersSingularAndEmptyPieces) {
    const Camera camera = frontCamera();
    const Vec3 tri[] = {Vec3(0.0f, 0.0f, 0.0f), Vec3(0.1f, 0.0f, 0.0f), Vec3(0.0f, 0.1f, 0.0f)};

    Piece hidden = makePiece(1, kInvalidPiece, Vec3(0.0f), {tri[0], tri[1], tri[2]}, false, false);
    Piece marker = makePiece(2, kInvalidPiece, Vec3(0.0f), {tri[0], tri[1], tri[2]}, true, true);
    Piece empty = makePiece(3, kInvalidPiece, Vec3(0.0f), {}); // no mesh
    Piece singular = makePiece(4, kInvalidPiece, Vec3(0.0f), {tri[0], tri[1], tri[2]}, false, true,
                               Vec3(0.0f, 1.0f, 1.0f));
    Piece hiddenParent = makePiece(5, kInvalidPiece, Vec3(10.0f), {tri[0], tri[1], tri[2]}, false, false);
    Piece childOfHidden = makePiece(6, 5, Vec3(0.0f), {tri[0], tri[1], tri[2]}, false, true);
    Piece behind = makePiece(7, kInvalidPiece, Vec3(0.0f, 0.0f, 20.0f), {tri[0], tri[1], tri[2]});

    const Model skippedOnly =
        makeModel({hidden, marker, empty, singular, hiddenParent, childOfHidden, behind});
    const SceneEval eval = evaluateScene(skippedOnly);
    const Vec2 center = projectOrFail(camera, Vec3(0.0f));
    const VertexSnapResult result = findNearestVertex(eval, camera, center, kWidth, kHeight, 10.0f);
    EXPECT_FALSE(result.found);
    EXPECT_EQ(result.piece, kInvalidPiece);
    EXPECT_EQ(result.vertex, kInvalidPiece);

    // A visible piece now wins, with the closest vertex index reported.
    Piece visible = makePiece(8, kInvalidPiece, Vec3(0.0f),
                              {Vec3(0.5f, 0.0f, 0.0f), Vec3(0.0f, 0.0f, 0.0f), Vec3(0.2f, 0.2f, 0.0f)});
    const Model withVisible = makeModel({hidden, marker, empty, singular, visible});
    const VertexSnapResult found =
        findNearestVertex(evaluateScene(withVisible), camera, center, kWidth, kHeight, 10.0f);
    ASSERT_TRUE(found.found);
    EXPECT_EQ(found.piece, 8u);
    EXPECT_EQ(found.vertex, 1u);
    EXPECT_VEC3_NEAR(found.world, Vec3(0.0f), 1e-5f);
    EXPECT_NEAR(found.distancePx, 0.0f, 1e-4f);
}

TEST(GizmoInteractionVertexSnapTest, RespectsPixelRadiusAndFiniteInputs) {
    const Camera camera = frontCamera();
    const Vec3 vertexWorld(0.2f, 0.0f, 0.0f);
    Piece piece = makePiece(10, kInvalidPiece, Vec3(0.0f),
                            {vertexWorld, Vec3(1.0f, 0.0f, 0.0f), Vec3(0.0f, 1.0f, 0.0f)});
    const Model model = makeModel({piece});
    const SceneEval eval = evaluateScene(model);
    const Vec2 projected = projectOrFail(camera, vertexWorld);
    const float offsetPx = 4.0f;
    const Vec2 mouse(projected.x + offsetPx, projected.y);

    const VertexSnapResult atRadius = findNearestVertex(eval, camera, mouse, kWidth, kHeight, 4.0f);
    ASSERT_TRUE(atRadius.found);
    EXPECT_EQ(atRadius.piece, 10u);
    EXPECT_EQ(atRadius.vertex, 0u);
    EXPECT_VEC3_NEAR(atRadius.world, vertexWorld, 1e-5f);
    EXPECT_NEAR(atRadius.distancePx, 4.0f, 1e-3f);

    EXPECT_FALSE(findNearestVertex(eval, camera, mouse, kWidth, kHeight, 3.99f).found);
    EXPECT_FALSE(findNearestVertex(eval, camera, mouse, kWidth, kHeight, 0.0f).found);
    EXPECT_FALSE(findNearestVertex(eval, camera, mouse, kWidth, kHeight, -1.0f).found);
    const float nan = std::numeric_limits<float>::quiet_NaN();
    EXPECT_FALSE(findNearestVertex(eval, camera, mouse, kWidth, kHeight, nan).found);
    EXPECT_FALSE(findNearestVertex(eval, camera, Vec2(nan, 3.0f), kWidth, kHeight, 10.0f).found);
}

TEST(GizmoInteractionVertexSnapTest, NearestWinsAndTiesKeepFirst) {
    const Camera camera = frontCamera();
    // Model order: farA first, nearB second. nearB is closer to the mouse.
    Piece farA = makePiece(11, kInvalidPiece, Vec3(0.6f, 0.0f, 0.0f),
                           {Vec3(0.0f), Vec3(1.0f), Vec3(0.0f, 1.0f, 0.0f)});
    Piece nearB = makePiece(12, kInvalidPiece, Vec3(0.1f, 0.0f, 0.0f),
                            {Vec3(0.0f), Vec3(1.0f), Vec3(0.0f, 1.0f, 0.0f)});
    const Model model = makeModel({farA, nearB});
    const SceneEval eval = evaluateScene(model);
    const Vec2 mouse = projectOrFail(camera, Vec3(0.1f, 0.0f, 0.0f));
    const VertexSnapResult near = findNearestVertex(eval, camera, mouse, kWidth, kHeight, 100.0f);
    ASSERT_TRUE(near.found);
    EXPECT_EQ(near.piece, 12u);
    EXPECT_EQ(near.vertex, 0u);
    EXPECT_NEAR(near.distancePx, 0.0f, 1e-3f);

    // Exact tie at the same screen position: first piece in model order wins.
    Piece tieFirst = makePiece(21, kInvalidPiece, Vec3(0.0f),
                               {Vec3(0.0f), Vec3(1.0f), Vec3(0.0f, 1.0f, 0.0f)});
    Piece tieSecond = makePiece(22, kInvalidPiece, Vec3(0.0f),
                                {Vec3(0.0f), Vec3(1.0f), Vec3(0.0f, 1.0f, 0.0f)});
    const Model tieModel = makeModel({tieFirst, tieSecond});
    const VertexSnapResult tie =
        findNearestVertex(evaluateScene(tieModel), camera, mouse, kWidth, kHeight, 100.0f);
    ASSERT_TRUE(tie.found);
    EXPECT_EQ(tie.piece, 21u);

    // A tie inside one piece keeps the lower vertex index.
    Piece twinVerts = makePiece(23, kInvalidPiece, Vec3(0.0f),
                                {Vec3(0.0f), Vec3(0.0f), Vec3(1.0f, 0.0f, 0.0f)});
    const Model twinModel = makeModel({twinVerts});
    const VertexSnapResult twin =
        findNearestVertex(evaluateScene(twinModel), camera, mouse, kWidth, kHeight, 100.0f);
    ASSERT_TRUE(twin.found);
    EXPECT_EQ(twin.vertex, 0u);
}

TEST(GizmoInteractionVertexSnapTest, AppliesWorldTransformAndComputesDelta) {
    const Camera camera = frontCamera();
    // Local vertex (0.5, 0, 0) + translation (1, 0, 0) => world (1.5, 0, 0).
    Piece piece = makePiece(30, kInvalidPiece, Vec3(1.0f, 0.0f, 0.0f),
                            {Vec3(0.5f, 0.0f, 0.0f), Vec3(2.0f, 0.0f, 0.0f),
                             Vec3(0.5f, 1.0f, 0.0f)});
    const Model model = makeModel({piece});
    const SceneEval eval = evaluateScene(model);
    const Vec2 mouse = projectOrFail(camera, Vec3(1.5f, 0.0f, 0.0f));
    const VertexSnapResult snap = findNearestVertex(eval, camera, mouse, kWidth, kHeight, 6.0f);
    ASSERT_TRUE(snap.found);
    EXPECT_EQ(snap.piece, 30u);
    EXPECT_EQ(snap.vertex, 0u);
    EXPECT_VEC3_NEAR(snap.world, Vec3(1.5f, 0.0f, 0.0f), 1e-5f);

    const Vec3 delta = snapDeltaToVertex(Vec3(1.0f, 0.0f, 0.0f), snap);
    EXPECT_VEC3_NEAR(delta, Vec3(0.5f, 0.0f, 0.0f), 1e-5f);
    const VertexSnapResult none;
    EXPECT_VEC3_NEAR(snapDeltaToVertex(Vec3(4.0f, 5.0f, 6.0f), none), Vec3(0.0f), 0.0f);
}

TEST(GizmoInteractionVertexSnapTest, SkipsInvalidWorldVertices) {
    const Camera camera = frontCamera();
    const float nan = std::numeric_limits<float>::quiet_NaN();
    Piece piece = makePiece(31, kInvalidPiece, Vec3(0.0f),
                            {Vec3(nan, 0.0f, 0.0f), Vec3(0.0f, 0.0f, 0.0f),
                             Vec3(1.0f, 0.0f, 0.0f)});
    const Model model = makeModel({piece});
    const SceneEval eval = evaluateScene(model);
    const Vec2 mouse = projectOrFail(camera, Vec3(0.0f));
    const VertexSnapResult snap = findNearestVertex(eval, camera, mouse, kWidth, kHeight, 5.0f);
    ASSERT_TRUE(snap.found);
    EXPECT_EQ(snap.piece, 31u);
    EXPECT_EQ(snap.vertex, 1u);
    EXPECT_VEC3_NEAR(snap.world, Vec3(0.0f), 1e-5f);
}

// ---------------------------------------------------------------------------
// Gizmo basis selection
// ---------------------------------------------------------------------------

TEST(GizmoInteractionBasisTest, WorldAndLocalBasis) {
    const Mat4 world = glm::translate(Mat4(1.0f), Vec3(5.0f, 2.0f, -1.0f)) *
                       glm::rotate(Mat4(1.0f), kPi * 0.5f, Vec3(0.0f, 1.0f, 0.0f)) *
                       glm::scale(Mat4(1.0f), Vec3(2.0f, 3.0f, 4.0f));

    const Mat3 worldBasis = gizmoBasisForMode(world, false, false);
    EXPECT_VEC3_NEAR(worldBasis[0], Vec3(1.0f, 0.0f, 0.0f), 1e-5f);
    EXPECT_VEC3_NEAR(worldBasis[1], Vec3(0.0f, 1.0f, 0.0f), 1e-5f);
    EXPECT_VEC3_NEAR(worldBasis[2], Vec3(0.0f, 0.0f, 1.0f), 1e-5f);

    const Mat3 localBasis = gizmoBasisForMode(world, true, false);
    EXPECT_VEC3_NEAR(localBasis[0], Vec3(0.0f, 0.0f, -1.0f), 1e-4f);
    EXPECT_VEC3_NEAR(localBasis[1], Vec3(0.0f, 1.0f, 0.0f), 1e-4f);
    EXPECT_VEC3_NEAR(localBasis[2], Vec3(1.0f, 0.0f, 0.0f), 1e-4f);
    for (int c = 0; c < 3; ++c) {
        EXPECT_NEAR(glm::length(localBasis[c]), 1.0f, 1e-4f);
    }
    EXPECT_TRUE(nearVec3(localBasis[0], glm::cross(localBasis[1], localBasis[2]), 1e-4f));

    // forceLocalAxes overrides localAxis == false.
    const Mat3 forced = gizmoBasisForMode(world, false, true);
    EXPECT_VEC3_NEAR(forced[0], Vec3(0.0f, 0.0f, -1.0f), 1e-4f);
    EXPECT_VEC3_NEAR(forced[2], Vec3(1.0f, 0.0f, 0.0f), 1e-4f);
}

TEST(GizmoInteractionBasisTest, InvalidMatricesYieldIdentity) {
    const Mat3 identity(1.0f);
    const float nan = std::numeric_limits<float>::quiet_NaN();

    Mat4 nanMatrix(1.0f);
    nanMatrix[0][0] = nan;
    Mat4 zeroMatrix(0.0f);

    for (const Mat4& bad : {nanMatrix, zeroMatrix}) {
        for (bool local : {false, true}) {
            for (bool force : {false, true}) {
                const Mat3 basis = gizmoBasisForMode(bad, local, force);
                EXPECT_VEC3_NEAR(basis[0], identity[0], 0.0f);
                EXPECT_VEC3_NEAR(basis[1], identity[1], 0.0f);
                EXPECT_VEC3_NEAR(basis[2], identity[2], 0.0f);
            }
        }
    }

    const Mat3 translationOnly = gizmoBasisForMode(glm::translate(Mat4(1.0f), Vec3(7.0f, -3.0f, 2.0f)),
                                                   true, false);
    EXPECT_VEC3_NEAR(translationOnly[0], identity[0], 1e-6f);
    EXPECT_VEC3_NEAR(translationOnly[1], identity[1], 1e-6f);
    EXPECT_VEC3_NEAR(translationOnly[2], identity[2], 1e-6f);

    const Mat3 identityWorld = gizmoBasisForMode(Mat4(1.0f), false, false);
    EXPECT_VEC3_NEAR(identityWorld[0], identity[0], 0.0f);
    EXPECT_VEC3_NEAR(identityWorld[1], identity[1], 0.0f);
    EXPECT_VEC3_NEAR(identityWorld[2], identity[2], 0.0f);
}

} // namespace
} // namespace rme::renderer
