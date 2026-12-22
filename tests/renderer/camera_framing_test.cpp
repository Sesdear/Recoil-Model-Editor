#include <gtest/gtest.h>

#include "TestUtils.h"
#include "renderer/Camera.h"

#include <cmath>
#include <limits>
#include <vector>

namespace rme::renderer {
namespace {

using namespace rme::test;

constexpr float kAspect = 4.0f / 3.0f;

BoundingBox makeBox(const Vec3& min, const Vec3& max) {
    BoundingBox b;
    b.expand(min);
    b.expand(max);
    return b;
}

std::vector<Vec3> corners(const BoundingBox& b) {
    std::vector<Vec3> out;
    out.reserve(8);
    for (int i = 0; i < 8; ++i) {
        out.emplace_back((i & 1) ? b.max.x : b.min.x,
                         (i & 2) ? b.max.y : b.min.y,
                         (i & 4) ? b.max.z : b.min.z);
    }
    return out;
}

bool finiteVec(const Vec3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

TEST(CameraFramingTest, NaturalThreeQuarterViewMatchesDefaultOrientation) {
    const Camera defaults;
    Camera camera;
    camera.setOrbit(Vec3(2.0f, -3.0f, 4.0f), 17.0f, -1.2f, -0.4f);
    camera.setOrthographic(true);

    const Vec3 target = camera.target();
    const float distance = camera.distance();
    camera.setNaturalThreeQuarterView();

    EXPECT_NEAR(camera.yaw(), defaults.yaw(), 1e-6f);
    EXPECT_NEAR(camera.pitch(), defaults.pitch(), 1e-6f);
    EXPECT_NEAR(defaults.yaw(), 0.6f, 1e-6f);
    EXPECT_NEAR(defaults.pitch(), 0.42f, 1e-6f);
    EXPECT_VEC3_NEAR(camera.target(), target, 1e-6f);
    EXPECT_NEAR(camera.distance(), distance, 1e-6f);
    EXPECT_TRUE(camera.orthographic());

    const Vec3 dir = glm::normalize(camera.eye() - camera.target());
    EXPECT_GT(dir.x, 0.0f);
    EXPECT_GT(dir.y, 0.0f);
    EXPECT_GT(dir.z, 0.0f);
    EXPECT_TRUE(finiteVec(camera.right()));
    EXPECT_TRUE(finiteVec(camera.up()));
    EXPECT_NEAR(glm::dot(camera.right(), camera.forward()), 0.0f, 1e-5f);
    EXPECT_NEAR(glm::dot(camera.up(), camera.forward()), 0.0f, 1e-5f);
}

TEST(CameraFramingTest, FovSanitizesClampsAndResetsWithoutMovingCamera) {
    Camera camera;
    EXPECT_NEAR(camera.fovYDegrees(), 45.0f, 1e-4f);

    camera.setOrbit(Vec3(1.0f, -2.0f, 3.0f), 9.0f, 0.7f, -0.25f);
    const Vec3 target = camera.target();
    const Vec3 eye = camera.eye();
    const Vec3 forward = camera.forward();
    const float distance = camera.distance();

    camera.setFovYDegrees(75.0f);
    EXPECT_NEAR(camera.fovYDegrees(), 75.0f, 1e-3f);
    EXPECT_NEAR(camera.fovYRadians(), glm::radians(75.0f), 1e-5f);
    EXPECT_VEC3_NEAR(camera.target(), target, 1e-6f);
    EXPECT_VEC3_NEAR(camera.eye(), eye, 1e-5f);
    EXPECT_VEC3_NEAR(camera.forward(), forward, 1e-6f);
    EXPECT_NEAR(camera.distance(), distance, 1e-6f);

    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    camera.setFovYDegrees(nan);
    EXPECT_NEAR(camera.fovYDegrees(), 45.0f, 1e-4f);
    camera.setFovYDegrees(inf);
    EXPECT_NEAR(camera.fovYDegrees(), 45.0f, 1e-4f);
    camera.setFovYDegrees(-10.0f);
    EXPECT_NEAR(camera.fovYDegrees(), 45.0f, 1e-4f);
    camera.setFovYDegrees(5.0f);
    EXPECT_NEAR(camera.fovYDegrees(), 10.0f, 1e-4f);
    camera.setFovYDegrees(1000.0f);
    EXPECT_NEAR(camera.fovYDegrees(), 120.0f, 1e-4f);

    camera.resetFov();
    EXPECT_NEAR(camera.fovYDegrees(), 45.0f, 1e-4f);
    EXPECT_NEAR(camera.fovYRadians(), glm::radians(45.0f), 1e-5f);
    EXPECT_VEC3_NEAR(camera.target(), target, 1e-6f);
    EXPECT_VEC3_NEAR(camera.eye(), eye, 1e-5f);
}

TEST(CameraFramingTest, FrameBoundsFitsAsymmetricHierarchyBoxAcrossAspectsAndProjection) {
    const BoundingBox box = makeBox(Vec3(-3.0f, 1.0f, 2.0f), Vec3(5.0f, 2.5f, 7.0f));
    const Vec3 expectedCenter = box.center();

    for (bool orthographic : {false, true}) {
        for (float aspect : {0.55f, 1.0f, 4.0f / 3.0f, 2.4f}) {
            for (float fovDegrees : {30.0f, 45.0f, 90.0f}) {
                SCOPED_TRACE(::testing::Message()
                             << (orthographic ? "ortho" : "persp") << " aspect=" << aspect
                             << " fov=" << fovDegrees);
                Camera camera;
                camera.setFovYDegrees(fovDegrees);
                camera.setOrbit(Vec3(40.0f, -20.0f, 10.0f), 3.0f, -1.0f, -0.3f);
                camera.setOrthographic(orthographic);
                camera.frameBounds(box, aspect);

                EXPECT_VEC3_NEAR(camera.target(), expectedCenter, 1e-4f);
                EXPECT_TRUE(std::isfinite(camera.distance()));
                EXPECT_GT(camera.distance(), 0.0f);

                const Mat4 vp = camera.viewProjection(aspect);
                float maxNdc = 0.0f;
                for (const Vec3& corner : corners(box)) {
                    const Vec4 clip = vp * Vec4(corner, 1.0f);
                    ASSERT_GT(clip.w, 1e-6f);
                    const float ndcX = clip.x / clip.w;
                    const float ndcY = clip.y / clip.w;
                    const float ndcZ = clip.z / clip.w;
                    ASSERT_TRUE(std::isfinite(ndcX));
                    ASSERT_TRUE(std::isfinite(ndcY));
                    ASSERT_TRUE(std::isfinite(ndcZ));
                    EXPECT_LE(std::fabs(ndcX), 0.95f);
                    EXPECT_LE(std::fabs(ndcY), 0.95f);
                    EXPECT_GE(ndcZ, -1.0f);
                    EXPECT_LE(ndcZ, 1.0f);
                    maxNdc = std::max(maxNdc, std::max(std::fabs(ndcX), std::fabs(ndcY)));
                }
                EXPECT_GT(maxNdc, 0.70f);
            }
        }
    }
}

TEST(CameraFramingTest, FrameBoundsKeepsBoxInFrontAndAvoidsNearPlaneClipping) {
    const BoundingBox deepLine = makeBox(Vec3(0.0f, 0.0f, 0.0f), Vec3(0.0f, 0.0f, 1000.0f));
    Camera camera;
    camera.setOrbit(Vec3(0.0f), 5.0f, 0.0f, 0.0f);
    camera.frameBounds(deepLine, kAspect);

    EXPECT_VEC3_NEAR(camera.target(), deepLine.center(), 1e-3f);
    const float depth = camera.distance() - 500.0f;
    EXPECT_GT(depth, camera.nearPlane());
    for (const Vec3& corner : corners(deepLine)) {
        const ScreenPoint sp = camera.project(corner, 800, 600);
        EXPECT_TRUE(sp.visible);
        EXPECT_TRUE(std::isfinite(sp.x) && std::isfinite(sp.y));
        EXPECT_GE(sp.ndcZ, -1.0f);
        EXPECT_LE(sp.ndcZ, 1.0f);
    }
}

TEST(CameraFramingTest, FrameBoundsDegenerateAndInvalidInputsStayFinite) {
    Camera camera;
    BoundingBox point;
    point.expand(Vec3(2.0f, -1.0f, 3.0f));
    camera.setOrbit(Vec3(0.0f), 100.0f, 0.0f, 0.0f);
    camera.frameBounds(point, kAspect);

    EXPECT_VEC3_NEAR(camera.target(), Vec3(2.0f, -1.0f, 3.0f), 1e-5f);
    EXPECT_GT(camera.distance(), camera.nearPlane());
    const ScreenPoint center = camera.project(point.center(), 800, 600);
    ASSERT_TRUE(center.visible);
    EXPECT_NEAR(center.x, 400.0f, 1e-3f);
    EXPECT_NEAR(center.y, 300.0f, 1e-3f);

    Camera invalidCamera;
    invalidCamera.setOrbit(Vec3(7.0f, 8.0f, 9.0f), 22.0f, 0.4f, 0.3f);
    BoundingBox invalid;
    const float nan = std::numeric_limits<float>::quiet_NaN();
    invalidCamera.frameBounds(invalid, nan);
    EXPECT_TRUE(finiteVec(invalidCamera.target()));
    EXPECT_TRUE(std::isfinite(invalidCamera.distance()));
    EXPECT_GT(invalidCamera.distance(), 0.0f);
    EXPECT_TRUE(finiteVec(invalidCamera.eye()));
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) {
            ASSERT_TRUE(std::isfinite(invalidCamera.projection(kAspect)[i][j]));
        }
    }
}

TEST(CameraFramingTest, FovNarrowerFramingIncreasesDistance) {
    const Vec3 center(1.0f, 2.0f, -3.0f);
    const float radius = 4.0f;
    Camera narrow;
    narrow.setFovYDegrees(30.0f);
    narrow.setNaturalThreeQuarterView();
    narrow.frameSphere(center, radius, kAspect);
    Camera wide;
    wide.setFovYDegrees(90.0f);
    wide.setNaturalThreeQuarterView();
    wide.frameSphere(center, radius, kAspect);

    EXPECT_GT(narrow.distance(), wide.distance());
    EXPECT_VEC3_NEAR(narrow.target(), center, 1e-5f);
    EXPECT_VEC3_NEAR(wide.target(), center, 1e-5f);
}

TEST(CameraFramingTest, OrthographicRayThroughPixelPointsForward) {
    Camera camera;
    camera.setOrbit(Vec3(1.0f, 2.0f, 3.0f), 12.0f, 0.6f, 0.42f);
    camera.setOrthographic(true);
    const Ray ray = camera.rayThroughPixel(400.0f, 300.0f, 800, 600);
    EXPECT_GT(glm::dot(ray.direction, camera.forward()), 0.999f);
    EXPECT_GT(glm::dot(ray.origin - camera.eye(), camera.forward()), -1e-4f);

    const ScreenPoint behind = camera.project(camera.eye() - camera.forward() * 2.0f, 800, 600);
    EXPECT_FALSE(behind.visible);
}

} // namespace
} // namespace rme::renderer
