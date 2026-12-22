#include <gtest/gtest.h>

#include "TestUtils.h"
#include "renderer/Camera.h"
#include "renderer/OrientationGizmo.h"

#include <cmath>
#include <utility>

namespace rme::renderer {
namespace {

using namespace rme::test;

constexpr FixedView kViewOrder[6] = {
    FixedView::PosX, FixedView::NegX, FixedView::PosY,
    FixedView::NegY, FixedView::PosZ, FixedView::NegZ,
};

OrientationGizmoLayout makeSyntheticLayout() {
    OrientationGizmoLayout layout;
    layout.visible = true;
    layout.center = Vec2(100.0f, 100.0f);
    layout.radius = 50.0f;
    layout.armLength = 30.0f;
    for (int i = 0; i < 6; ++i) {
        const float angle = static_cast<float>(i) * (2.0f * kPi / 6.0f);
        const Vec2 dir(std::cos(angle), std::sin(angle));
        layout.axes[static_cast<size_t>(i)].view = kViewOrder[i];
        layout.axes[static_cast<size_t>(i)].axis = i / 2;
        layout.axes[static_cast<size_t>(i)].sign = (i % 2 == 0) ? 1 : -1;
        layout.axes[static_cast<size_t>(i)].dir = dir;
        layout.axes[static_cast<size_t>(i)].end = layout.center + dir * layout.armLength;
    }
    return layout;
}

TEST(OrientationGizmoTest, LayoutHiddenForTinyViewports) {
    Camera camera;
    camera.setFixedView(FixedView::PosZ);
    const std::pair<int, int> sizes[] = {{0, 0}, {1, 1}, {32, 32}, {40, 20}};
    for (const auto& [width, height] : sizes) {
        SCOPED_TRACE(std::to_string(width) + "x" + std::to_string(height));
        const OrientationGizmoLayout layout = computeOrientationGizmoLayout(camera, width, height);
        EXPECT_FALSE(layout.visible);
        FixedView hit = FixedView::PosX;
        EXPECT_FALSE(hitTestOrientationGizmo(layout, layout.center, &hit));
    }
    // Non-positive dimensions are never visible.
    EXPECT_FALSE(computeOrientationGizmoLayout(camera, -100, -100).visible);
}

TEST(OrientationGizmoTest, LayoutVisibleAndSensibleAt400x300) {
    Camera camera;
    camera.setOrbit(Vec3(0.0f), 10.0f, 0.7f, 0.3f);
    const OrientationGizmoLayout layout = computeOrientationGizmoLayout(camera, 400, 300);
    ASSERT_TRUE(layout.visible);

    EXPECT_TRUE(std::isfinite(layout.center.x) && std::isfinite(layout.center.y));
    EXPECT_TRUE(std::isfinite(layout.radius));
    EXPECT_TRUE(std::isfinite(layout.armLength));
    EXPECT_GT(layout.radius, 0.0f);
    EXPECT_GT(layout.armLength, 0.0f);
    EXPECT_LE(layout.armLength, layout.radius + 1.0f);

    // Top-right corner indicator, fully inside the viewport.
    EXPECT_GT(layout.center.x, 200.0f);
    EXPECT_LT(layout.center.y, 150.0f);
    EXPECT_GE(layout.center.x - layout.radius, -0.01f);
    EXPECT_LE(layout.center.x + layout.radius, 400.0f + 0.01f);
    EXPECT_GE(layout.center.y - layout.radius, -0.01f);
    EXPECT_LE(layout.center.y + layout.radius, 300.0f + 0.01f);
}

TEST(OrientationGizmoTest, SixAxesFollowOrderAndSeparateEndpointsInAllFixedViews) {
    for (FixedView view : kViewOrder) {
        SCOPED_TRACE(fixedViewName(view));
        Camera camera;
        camera.setOrbit(Vec3(0.0f), 10.0f, 0.4f, 0.3f);
        camera.setFixedView(view);
        const OrientationGizmoLayout layout = computeOrientationGizmoLayout(camera, 400, 300);
        ASSERT_TRUE(layout.visible);

        for (int i = 0; i < 6; ++i) {
            SCOPED_TRACE("axis " + std::to_string(i));
            const OrientationGizmoAxis& axis = layout.axes[static_cast<size_t>(i)];
            EXPECT_EQ(static_cast<int>(axis.view), static_cast<int>(kViewOrder[i]));
            EXPECT_EQ(axis.axis, i / 2);
            EXPECT_EQ(axis.sign, (i % 2 == 0) ? 1 : -1);
            EXPECT_TRUE(std::isfinite(axis.dir.x) && std::isfinite(axis.dir.y));
            EXPECT_TRUE(std::isfinite(axis.end.x) && std::isfinite(axis.end.y));
            EXPECT_TRUE(std::isfinite(axis.depth));
            EXPECT_NEAR(glm::length(axis.dir), 1.0f, 1e-3f);

            const Vec2 offset = axis.end - layout.center;
            const float length = glm::length(offset);
            ASSERT_GT(length, 1e-3f);
            const Vec2 offsetDir = offset / length;
            EXPECT_NEAR(offsetDir.x, axis.dir.x, 1e-3f);
            EXPECT_NEAR(offsetDir.y, axis.dir.y, 1e-3f);
        }

        for (int i = 0; i < 6; ++i) {
            for (int j = i + 1; j < 6; ++j) {
                const Vec2 delta = layout.axes[static_cast<size_t>(i)].end -
                                   layout.axes[static_cast<size_t>(j)].end;
                EXPECT_GT(glm::length(delta), 1.0f)
                    << "endpoints " << i << " and " << j << " overlap";
            }
        }

        for (int i = 0; i < 6; ++i) {
            FixedView hit = kViewOrder[(static_cast<size_t>(i) + 1) % 6];
            const bool ok =
                hitTestOrientationGizmo(layout, layout.axes[static_cast<size_t>(i)].end, &hit);
            EXPECT_TRUE(ok) << "axis " << i;
            EXPECT_EQ(static_cast<int>(hit), static_cast<int>(kViewOrder[i]));
        }

        const int parallelAxis =
            (view == FixedView::PosX || view == FixedView::NegX)
                ? 0
                : ((view == FixedView::PosY || view == FixedView::NegY) ? 1 : 2);
        for (int i = 0; i < 6; ++i) {
            EXPECT_EQ(layout.axes[static_cast<size_t>(i)].outOfPlane, (i / 2) == parallelAxis)
                << "axis " << i;
        }
    }
}

TEST(OrientationGizmoTest, HitTestEndpointsMissesAndRadius) {
    OrientationGizmoLayout layout = makeSyntheticLayout();
    for (int i = 0; i < 6; ++i) {
        const OrientationGizmoAxis& axis = layout.axes[static_cast<size_t>(i)];
        SCOPED_TRACE("axis " + std::to_string(i));
        FixedView hit = FixedView::PosX;
        EXPECT_TRUE(hitTestOrientationGizmo(layout, axis.end, &hit));
        EXPECT_EQ(static_cast<int>(hit), static_cast<int>(axis.view));

        FixedView nearHit = FixedView::PosX;
        EXPECT_TRUE(hitTestOrientationGizmo(layout, axis.end + axis.dir * 5.0f, &nearHit));
        EXPECT_EQ(static_cast<int>(nearHit), static_cast<int>(axis.view));

        FixedView miss = FixedView::PosX;
        EXPECT_FALSE(hitTestOrientationGizmo(layout, axis.end + axis.dir * 12.0f, &miss));
    }

    FixedView outside = FixedView::PosX;
    EXPECT_FALSE(hitTestOrientationGizmo(layout, Vec2(-500.0f, -500.0f), &outside));
    EXPECT_FALSE(hitTestOrientationGizmo(layout, layout.center, &outside));

    // Custom hit radius.
    const OrientationGizmoAxis& first = layout.axes[0];
    FixedView hit = FixedView::NegX;
    EXPECT_TRUE(hitTestOrientationGizmo(layout, first.end + first.dir * 4.0f, &hit, 5.0f));
    EXPECT_EQ(static_cast<int>(hit), static_cast<int>(first.view));
    hit = FixedView::NegX;
    EXPECT_FALSE(hitTestOrientationGizmo(layout, first.end + first.dir * 6.0f, &hit, 5.0f));
}

TEST(OrientationGizmoTest, HitTestChoosesClosestEndpoint) {
    OrientationGizmoLayout layout;
    layout.visible = true;
    layout.center = Vec2(200.0f, 200.0f);
    layout.radius = 50.0f;
    layout.armLength = 40.0f;
    for (int i = 0; i < 6; ++i) {
        layout.axes[static_cast<size_t>(i)] = OrientationGizmoAxis{};
        layout.axes[static_cast<size_t>(i)].view = kViewOrder[i];
        layout.axes[static_cast<size_t>(i)].end =
            Vec2(1000.0f + static_cast<float>(i) * 100.0f, 1000.0f);
    }
    layout.axes[0].view = FixedView::PosX;
    layout.axes[0].end = Vec2(100.0f, 100.0f);
    layout.axes[1].view = FixedView::NegX;
    layout.axes[1].end = Vec2(118.0f, 100.0f);

    FixedView hit = FixedView::PosY;
    EXPECT_TRUE(hitTestOrientationGizmo(layout, Vec2(112.0f, 100.0f), &hit, 20.0f));
    EXPECT_EQ(static_cast<int>(hit), static_cast<int>(FixedView::NegX));

    hit = FixedView::PosY;
    EXPECT_TRUE(hitTestOrientationGizmo(layout, Vec2(104.0f, 100.0f), &hit, 20.0f));
    EXPECT_EQ(static_cast<int>(hit), static_cast<int>(FixedView::PosX));
}

TEST(OrientationGizmoTest, AxisIndexMappingMatchesLayoutOrder) {
    Camera camera;
    camera.setOrbit(Vec3(0.0f), 10.0f, 0.3f, 0.2f);
    const OrientationGizmoLayout layout = computeOrientationGizmoLayout(camera, 400, 300);
    ASSERT_TRUE(layout.visible);
    for (int i = 0; i < 6; ++i) {
        SCOPED_TRACE(fixedViewName(kViewOrder[i]));
        const int index = orientationGizmoAxisIndex(kViewOrder[i]);
        EXPECT_EQ(index, i);
        ASSERT_GE(index, 0);
        ASSERT_LT(index, 6);
        EXPECT_EQ(static_cast<int>(layout.axes[static_cast<size_t>(index)].view),
                  static_cast<int>(kViewOrder[i]));
    }
}

} // namespace
} // namespace rme::renderer
