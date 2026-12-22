#include <gtest/gtest.h>

#include "TestUtils.h"
#include "renderer/Camera.h"

#include <cmath>

namespace rme::renderer {
namespace {

using namespace rme::test;

constexpr FixedView kAllViews[] = {
    FixedView::PosX, FixedView::NegX, FixedView::PosY,
    FixedView::NegY, FixedView::PosZ, FixedView::NegZ,
};

bool isFiniteVector(const Vec3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

bool isFiniteMatrix(const Mat4& m) {
    for (int c = 0; c < 4; ++c) {
        for (int r = 0; r < 4; ++r) {
            if (!std::isfinite(m[c][r])) return false;
        }
    }
    return true;
}

TEST(CameraFixedViewTest, FixedViewNamesAndDirections) {
    struct Entry {
        FixedView view;
        const char* name;
        Vec3 direction;
    };
    const Entry entries[] = {
        {FixedView::PosX, "+X", Vec3(1.0f, 0.0f, 0.0f)},
        {FixedView::NegX, "-X", Vec3(-1.0f, 0.0f, 0.0f)},
        {FixedView::PosY, "+Y", Vec3(0.0f, 1.0f, 0.0f)},
        {FixedView::NegY, "-Y", Vec3(0.0f, -1.0f, 0.0f)},
        {FixedView::PosZ, "+Z", Vec3(0.0f, 0.0f, 1.0f)},
        {FixedView::NegZ, "-Z", Vec3(0.0f, 0.0f, -1.0f)},
    };
    for (const Entry& entry : entries) {
        SCOPED_TRACE(entry.name);
        EXPECT_STREQ(fixedViewName(entry.view), entry.name);
        const Vec3 direction = fixedViewDirection(entry.view);
        EXPECT_VEC3_NEAR(direction, entry.direction, 1e-6f);
        EXPECT_NEAR(glm::length(direction), 1.0f, 1e-6f);
    }
}

TEST(CameraFixedViewTest, SetFixedViewOrientsCameraWithoutChangingFraming) {
    for (FixedView view : kAllViews) {
        SCOPED_TRACE(fixedViewName(view));
        for (bool orthographic : {false, true}) {
            SCOPED_TRACE(orthographic ? "orthographic" : "perspective");
            Camera camera;
            camera.setOrbit(Vec3(1.5f, -2.0f, 3.0f), 7.5f, 0.9f, -0.3f);
            camera.setOrthographic(orthographic);

            const Vec3 beforeTarget = camera.target();
            const float beforeDistance = camera.distance();
            camera.setFixedView(view);

            EXPECT_VEC3_NEAR(camera.target(), beforeTarget, 1e-5f);
            EXPECT_NEAR(camera.distance(), beforeDistance, 1e-5f);
            EXPECT_EQ(camera.orthographic(), orthographic);

            const Vec3 direction = fixedViewDirection(view);
            const Vec3 eyeOffset = camera.eye() - camera.target();
            ASSERT_GT(glm::length(eyeOffset), 1e-3f);
            EXPECT_VEC3_NEAR(glm::normalize(eyeOffset), direction, 1e-4f);
            EXPECT_VEC3_NEAR(camera.forward(), -direction, 1e-4f);

            const Vec3 right = camera.right();
            const Vec3 up = camera.up();
            EXPECT_TRUE(isFiniteVector(right));
            EXPECT_TRUE(isFiniteVector(up));
            EXPECT_NEAR(glm::length(right), 1.0f, 1e-4f);
            EXPECT_NEAR(glm::length(up), 1.0f, 1e-4f);
            EXPECT_NEAR(glm::dot(right, camera.forward()), 0.0f, 1e-4f);
            EXPECT_NEAR(glm::dot(up, camera.forward()), 0.0f, 1e-4f);
            EXPECT_NEAR(glm::dot(right, up), 0.0f, 1e-4f);

            if (orthographic) {
                const Mat4 projection = camera.projection(4.0f / 3.0f);
                EXPECT_TRUE(isFiniteMatrix(projection));
                const Mat4 viewProjection = projection * camera.view();
                EXPECT_TRUE(isFiniteMatrix(viewProjection));
                const Vec4 clip = viewProjection * Vec4(camera.target(), 1.0f);
                ASSERT_GT(std::fabs(clip.w), 1e-6f);
                EXPECT_NEAR(clip.x / clip.w, 0.0f, 1e-4f);
                EXPECT_NEAR(clip.y / clip.w, 0.0f, 1e-4f);
                const float ndcZ = clip.z / clip.w;
                EXPECT_GE(ndcZ, -1.0f);
                EXPECT_LE(ndcZ, 1.0f);
            }
        }
    }
}

TEST(CameraFixedViewTest, PosZAndNegZLookAlongZAxis) {
    Camera camera;
    camera.setTarget(Vec3(0.0f));
    camera.setDistance(5.0f);

    camera.setFixedView(FixedView::PosZ);
    EXPECT_VEC3_NEAR(camera.forward(), Vec3(0.0f, 0.0f, -1.0f), 1e-5f);
    EXPECT_VEC3_NEAR(glm::normalize(camera.eye() - camera.target()), Vec3(0.0f, 0.0f, 1.0f),
                     1e-5f);
    EXPECT_VEC3_NEAR(camera.right(), Vec3(1.0f, 0.0f, 0.0f), 1e-4f);
    EXPECT_VEC3_NEAR(camera.up(), Vec3(0.0f, 1.0f, 0.0f), 1e-4f);
    EXPECT_GT(camera.eye().z, camera.target().z);

    camera.setFixedView(FixedView::NegZ);
    EXPECT_VEC3_NEAR(camera.forward(), Vec3(0.0f, 0.0f, 1.0f), 1e-5f);
    EXPECT_VEC3_NEAR(glm::normalize(camera.eye() - camera.target()), Vec3(0.0f, 0.0f, -1.0f),
                     1e-5f);
    EXPECT_LT(camera.eye().z, camera.target().z);
}

TEST(CameraFixedViewTest, TopAndBottomViewsHaveFiniteNonParallelUp) {
    for (FixedView view : {FixedView::PosY, FixedView::NegY}) {
        SCOPED_TRACE(fixedViewName(view));
        Camera camera;
        camera.setTarget(Vec3(2.0f, -1.0f, 0.5f));
        camera.setDistance(9.0f);
        camera.setFixedView(view);

        const Vec3 direction = fixedViewDirection(view);
        EXPECT_VEC3_NEAR(camera.forward(), -direction, 1e-4f);
        EXPECT_VEC3_NEAR(glm::normalize(camera.eye() - camera.target()), direction, 1e-4f);

        const Vec3 up = camera.up();
        const Vec3 right = camera.right();
        ASSERT_TRUE(isFiniteVector(up));
        ASSERT_TRUE(isFiniteVector(right));
        EXPECT_NEAR(glm::length(up), 1.0f, 1e-4f);
        EXPECT_NEAR(glm::length(right), 1.0f, 1e-4f);
        EXPECT_LT(std::fabs(glm::dot(up, camera.forward())), 1e-3f);
        EXPECT_LT(std::fabs(glm::dot(right, camera.forward())), 1e-3f);
        EXPECT_GT(glm::length(glm::cross(up, camera.forward())), 0.5f);
    }
}

TEST(CameraFixedViewTest, AllFixedViewsHaveDistinctOrientations) {
    for (size_t i = 0; i < 6; ++i) {
        for (size_t j = i + 1; j < 6; ++j) {
            SCOPED_TRACE(std::string(fixedViewName(kAllViews[i])) + " vs " +
                         fixedViewName(kAllViews[j]));
            const Vec3 a = fixedViewDirection(kAllViews[i]);
            const Vec3 b = fixedViewDirection(kAllViews[j]);
            EXPECT_LT(glm::dot(a, b), 0.999f);
            EXPECT_GT(glm::length(a - b), 0.5f);

            Camera cameraA;
            cameraA.setFixedView(kAllViews[i]);
            Camera cameraB;
            cameraB.setFixedView(kAllViews[j]);
            EXPECT_LT(glm::dot(cameraA.forward(), cameraB.forward()), 0.999f);
            EXPECT_GT(glm::length(cameraA.forward() - cameraB.forward()), 0.5f);
        }
    }
}

} // namespace
} // namespace rme::renderer
