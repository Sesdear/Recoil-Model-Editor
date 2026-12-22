#include <gtest/gtest.h>

#include "TestUtils.h"
#include "renderer/Camera.h"

#include <cmath>
#include <limits>

namespace rme::renderer {
namespace {

using namespace rme::test;

glm::vec4 clipPoint(const Camera& camera, float aspect, const Vec3& world) {
    const Mat4 vp = camera.viewProjection(aspect);
    return vp * glm::vec4(world, 1.0f);
}

TEST(ProjectionRegressionTest, AspectRatioPreservesVerticalProjectionAndFov) {
    Camera camera;
    camera.setOrbit(Vec3(0.0f), 8.0f, 0.0f, 0.0f);
    const float defaultFov = camera.fovYRadians();
    EXPECT_NEAR(defaultFov, glm::radians(45.0f), 1e-5f);

    const float aspects[] = {0.5f, 0.8f, 1.0f, 4.0f / 3.0f, 16.0f / 9.0f, 3.0f};
    const Vec3 probe(0.0f, 1.0f, 0.0f);
    float expectedNdcY = 0.0f;
    for (float aspect : aspects) {
        SCOPED_TRACE(aspect);
        const glm::vec4 clip = clipPoint(camera, aspect, probe);
        ASSERT_GT(clip.w, 1e-6f);
        const float ndcY = clip.y / clip.w;
        if (expectedNdcY == 0.0f) expectedNdcY = ndcY;
        EXPECT_NEAR(ndcY, expectedNdcY, 1e-5f);
        EXPECT_NEAR(camera.fovYRadians(), defaultFov, 1e-6f);
        const Mat4 projection = camera.projection(aspect);
        // y scale depends only on vertical FOV, x scale additionally on aspect.
        EXPECT_NEAR(projection[1][1], 1.0f / std::tan(defaultFov * 0.5f), 1e-4f);
        EXPECT_NEAR(projection[0][0], projection[1][1] / aspect, 1e-4f);
    }
}

TEST(ProjectionRegressionTest, OrthographicKeepsParallelEdgesAndFixedViewIsFinite) {
    Camera camera;
    camera.setOrbit(Vec3(0.0f), 10.0f, 0.0f, 0.0f);
    camera.setOrthographic(true);

    const ScreenPoint nearPoint = camera.project(Vec3(1.0f, 1.0f, 2.0f), 800, 600);
    const ScreenPoint farPoint = camera.project(Vec3(1.0f, 1.0f, -2.0f), 800, 600);
    ASSERT_TRUE(nearPoint.visible);
    ASSERT_TRUE(farPoint.visible);
    EXPECT_NEAR(nearPoint.x, farPoint.x, 1e-4f);
    EXPECT_NEAR(nearPoint.y, farPoint.y, 1e-4f);

    for (FixedView view : {FixedView::PosX, FixedView::NegX, FixedView::PosY,
                           FixedView::NegY, FixedView::PosZ, FixedView::NegZ}) {
        SCOPED_TRACE(fixedViewName(view));
        camera.setOrbit(Vec3(1.0f, 2.0f, 3.0f), 9.0f, 0.3f, -0.2f);
        camera.setOrthographic(true);
        camera.setFixedView(view);
        const ScreenPoint center = camera.project(camera.target(), 800, 600);
        ASSERT_TRUE(center.visible);
        EXPECT_NEAR(center.x, 400.0f, 1e-3f);
        EXPECT_NEAR(center.y, 300.0f, 1e-3f);
        const Vec3 alongView = camera.forward();
        const ScreenPoint shifted = camera.project(camera.target() + alongView * 2.0f, 800, 600);
        ASSERT_TRUE(shifted.visible);
        EXPECT_NEAR(shifted.x, center.x, 1e-3f);
        EXPECT_NEAR(shifted.y, center.y, 1e-3f);
    }
}

TEST(ProjectionRegressionTest, DefaultFovIs45AndConfigurableWithReset) {
    Camera camera;
    EXPECT_NEAR(camera.fovYRadians(), glm::radians(45.0f), 1e-5f);
    EXPECT_NEAR(camera.fovYDegrees(), 45.0f, 1e-4f);

    camera.setOrbit(Vec3(1.0f, 2.0f, 3.0f), 7.0f, 0.5f, 0.2f);
    const Vec3 target = camera.target();
    const Vec3 eye = camera.eye();
    const Vec3 forward = camera.forward();

    camera.setFovYDegrees(90.0f);
    EXPECT_NEAR(camera.fovYDegrees(), 90.0f, 1e-3f);
    EXPECT_VEC3_NEAR(camera.target(), target, 1e-6f);
    EXPECT_VEC3_NEAR(camera.eye(), eye, 1e-5f);
    EXPECT_VEC3_NEAR(camera.forward(), forward, 1e-6f);

    // Invalid values must not poison the projection or camera state.
    camera.setFovYDegrees(std::numeric_limits<float>::quiet_NaN());
    EXPECT_TRUE(std::isfinite(camera.fovYRadians()));
    EXPECT_GT(camera.fovYDegrees(), 0.0f);
    camera.setFovYDegrees(1000.0f);
    EXPECT_LE(camera.fovYDegrees(), 120.0f);
    camera.setFovYDegrees(-10.0f);
    EXPECT_GE(camera.fovYDegrees(), 10.0f);

    camera.resetFov();
    EXPECT_NEAR(camera.fovYDegrees(), 45.0f, 1e-4f);
    EXPECT_NEAR(camera.fovYRadians(), glm::radians(45.0f), 1e-5f);
    EXPECT_VEC3_NEAR(camera.target(), target, 1e-6f);
    EXPECT_VEC3_NEAR(camera.eye(), eye, 1e-5f);
}

TEST(ProjectionRegressionTest, OrthographicClipsBehindCameraAndKeepsFrontDepthRange) {
    Camera camera;
    camera.setOrbit(Vec3(0.0f), 12.0f, 0.0f, 0.0f);
    camera.setOrthographic(true);

    const ScreenPoint front = camera.project(Vec3(0.0f, 0.0f, -1.0f), 800, 600);
    ASSERT_TRUE(front.visible);
    EXPECT_GE(front.ndcZ, -1.0f);
    EXPECT_LE(front.ndcZ, 1.0f);

    const glm::vec4 targetClip = clipPoint(camera, 4.0f / 3.0f, Vec3(0.0f));
    ASSERT_GT(targetClip.w, 1e-6f);
    const float targetNdcZ = targetClip.z / targetClip.w;
    EXPECT_GE(targetNdcZ, -1.0f);
    EXPECT_LE(targetNdcZ, 1.0f);

    // A point behind the camera eye must not be treated as visible or inside
    // the depth range (otherwise it renders/selects on top of front geometry).
    const ScreenPoint behind = camera.project(Vec3(0.0f, 0.0f, 20.0f), 800, 600);
    EXPECT_FALSE(behind.visible);
    const glm::vec4 behindClip = clipPoint(camera, 4.0f / 3.0f, Vec3(0.0f, 0.0f, 20.0f));
    ASSERT_GT(behindClip.w, 1e-6f);
    const float behindNdcZ = behindClip.z / behindClip.w;
    EXPECT_LT(behindNdcZ, -1.0f);
}

TEST(ProjectionRegressionTest, OrthographicScaleDoesNotDependOnPerspectiveFov) {
    Camera camera;
    camera.setOrbit(Vec3(0.0f), 10.0f, 0.0f, 0.0f);
    camera.setOrthographic(true);
    camera.setFovYDegrees(45.0f);
    const ScreenPoint baseline = camera.project(Vec3(1.0f, 1.0f, 0.0f), 800, 600);
    ASSERT_TRUE(baseline.visible);
    const float baselineWpp = camera.worldPerPixel(Vec3(0.0f), 600);

    camera.setFovYDegrees(100.0f);
    const ScreenPoint wideFov = camera.project(Vec3(1.0f, 1.0f, 0.0f), 800, 600);
    ASSERT_TRUE(wideFov.visible);
    EXPECT_NEAR(wideFov.x, baseline.x, 1e-3f);
    EXPECT_NEAR(wideFov.y, baseline.y, 1e-3f);
    EXPECT_NEAR(camera.worldPerPixel(Vec3(0.0f), 600), baselineWpp, 1e-5f);

    camera.setFovYDegrees(10.0f);
    const ScreenPoint narrowFov = camera.project(Vec3(1.0f, 1.0f, 0.0f), 800, 600);
    ASSERT_TRUE(narrowFov.visible);
    EXPECT_NEAR(narrowFov.x, baseline.x, 1e-3f);
    EXPECT_NEAR(narrowFov.y, baseline.y, 1e-3f);
    EXPECT_NEAR(camera.worldPerPixel(Vec3(0.0f), 600), baselineWpp, 1e-5f);
}

TEST(ProjectionRegressionTest, NearPlaneStaysInFrontOfTargetAtMinimumZoom) {
    Camera camera;
    camera.setOrbit(Vec3(0.0f), 0.005f, 0.0f, 0.0f);
    const Mat4 projection = camera.projection(4.0f / 3.0f);
    const glm::vec4 targetClip =
        projection * camera.view() * glm::vec4(camera.target(), 1.0f);
    ASSERT_GT(targetClip.w, 1e-6f);
    const float ndcZ = targetClip.z / targetClip.w;
    EXPECT_GE(ndcZ, -1.0f);
    EXPECT_LE(ndcZ, 1.0f);
    EXPECT_LT(camera.nearPlane(), camera.distance());
    const ScreenPoint target = camera.project(camera.target(), 800, 600);
    EXPECT_TRUE(target.visible);
    EXPECT_GE(target.ndcZ, -1.0f);
    EXPECT_LE(target.ndcZ, 1.0f);
}

TEST(ProjectionRegressionTest, WiderFovShowsMoreSceneAtSameDistance) {
    Camera camera;
    camera.setOrbit(Vec3(0.0f), 8.0f, 0.0f, 0.0f);
    const Vec3 probe(0.0f, 1.0f, 0.0f);

    camera.setFovYDegrees(30.0f);
    const ScreenPoint narrow = camera.project(probe, 800, 600);
    camera.setFovYDegrees(90.0f);
    const ScreenPoint wide = camera.project(probe, 800, 600);
    ASSERT_TRUE(narrow.visible);
    ASSERT_TRUE(wide.visible);
    const float narrowOffset = std::fabs(narrow.y - 300.0f);
    const float wideOffset = std::fabs(wide.y - 300.0f);
    EXPECT_GT(narrowOffset, wideOffset * 2.0f);
}

TEST(ProjectionRegressionTest, FrameSphereFitsCornersAcrossAspects) {
    const Vec3 center(3.0f, -2.0f, 1.5f);
    const float radius = 4.0f;
    const Vec3 directions[] = {
        Vec3(1, 0, 0),  Vec3(-1, 0, 0), Vec3(0, 1, 0),
        Vec3(0, -1, 0), Vec3(0, 0, 1),  Vec3(0, 0, -1),
    };
    for (float aspect : {0.15f, 0.2f, 0.5f, 0.6f, 1.0f, 4.0f / 3.0f, 16.0f / 9.0f, 2.4f}) {
        for (float fovDegrees : {10.0f, 15.0f, 30.0f, 45.0f, 90.0f, 120.0f}) {
            SCOPED_TRACE(::testing::Message() << "aspect=" << aspect << " fov=" << fovDegrees);
            Camera camera;
            camera.setFovYDegrees(fovDegrees);
            camera.setOrbit(Vec3(0.0f), 5.0f, 0.6f, 0.4f);
            camera.frameSphere(center, radius, aspect);

            EXPECT_VEC3_NEAR(camera.target(), center, 1e-4f);
            const float clipW = clipPoint(camera, aspect, camera.target()).w;
            EXPECT_GT(clipW, 0.0f);
            for (const Vec3& dir : directions) {
                const glm::vec4 clip = clipPoint(camera, aspect, center + dir * radius);
                ASSERT_GT(clip.w, 1e-6f);
                const float ndcX = clip.x / clip.w;
                const float ndcY = clip.y / clip.w;
                EXPECT_LE(std::fabs(ndcX), 1.0f + 1e-4f);
                EXPECT_LE(std::fabs(ndcY), 1.0f + 1e-4f);
            }
        }
    }
}

} // namespace
} // namespace rme::renderer
