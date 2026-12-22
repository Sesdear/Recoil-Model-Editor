#include "renderer/OrientationGizmo.h"

#include <cmath>

namespace rme::renderer {

namespace {

constexpr float kOutOfPlaneThreshold = 0.16f;
constexpr float kOutOfPlaneArmFactor = 0.6f;
constexpr float kInvSqrt2 = 0.70710678f;

Vec2 fallbackDirection(int axis, int sign) {
    // Diagonal directions keep out-of-plane endpoints clear of the horizontal
    // and vertical in-plane endpoints in all six axis-aligned fixed views.
    // Positive and negative signs map to opposite directions.
    Vec2 base(1.0f, 1.0f);
    if (axis == 0) {
        base = Vec2(1.0f, -1.0f);
    } else if (axis == 1) {
        base = Vec2(-1.0f, -1.0f);
    }
    return base * (sign >= 0 ? kInvSqrt2 : -kInvSqrt2);
}

} // namespace

OrientationGizmoLayout computeOrientationGizmoLayout(const Camera& camera, int viewportWidth,
                                                     int viewportHeight) {
    OrientationGizmoLayout layout;
    layout.radius = 46.0f;
    layout.armLength = 30.0f;
    layout.center = Vec2(static_cast<float>(viewportWidth) - 62.0f, 60.0f);
    layout.visible = viewportWidth >= 140 && viewportHeight >= 120;

    const Mat3 viewRot = glm::mat3(camera.view());
    const float armLength = layout.armLength;
    for (int i = 0; i < 6; ++i) {
        const int axis = i / 2;
        const int sign = (i % 2 == 0) ? 1 : -1;
        OrientationGizmoAxis entry;
        entry.view = static_cast<FixedView>(i);
        entry.axis = axis;
        entry.sign = sign;

        Vec3 worldDir(0.0f);
        worldDir[axis] = static_cast<float>(sign);
        const Vec3 v = viewRot * worldDir;

        Vec2 d(v.x, -v.y);
        const float len = std::sqrt(d.x * d.x + d.y * d.y);
        entry.outOfPlane = !std::isfinite(len) || len < kOutOfPlaneThreshold;
        if (entry.outOfPlane) {
            entry.dir = fallbackDirection(axis, sign);
        } else {
            entry.dir = d / len;
        }
        entry.end = layout.center + entry.dir * (entry.outOfPlane ? armLength * kOutOfPlaneArmFactor : armLength);
        entry.depth = v.z;
        layout.axes[static_cast<size_t>(i)] = entry;
    }
    return layout;
}

bool hitTestOrientationGizmo(const OrientationGizmoLayout& layout, const Vec2& mouse, FixedView* outView,
                             float hitRadiusPx) {
    if (!layout.visible) return false;
    if (!std::isfinite(mouse.x) || !std::isfinite(mouse.y)) return false;

    float bestDist = 0.0f;
    bool hit = false;
    FixedView bestView = FixedView::PosX;
    for (const OrientationGizmoAxis& a : layout.axes) {
        const float dx = mouse.x - a.end.x;
        const float dy = mouse.y - a.end.y;
        const float dist = std::sqrt(dx * dx + dy * dy);
        if (!(dist <= hitRadiusPx)) continue;
        if (!hit || dist < bestDist) {
            hit = true;
            bestDist = dist;
            bestView = a.view;
        }
    }
    if (!hit) return false;
    if (outView) *outView = bestView;
    return true;
}

int orientationGizmoAxisIndex(FixedView view) {
    switch (view) {
    case FixedView::PosX: return 0;
    case FixedView::NegX: return 1;
    case FixedView::PosY: return 2;
    case FixedView::NegY: return 3;
    case FixedView::PosZ: return 4;
    case FixedView::NegZ: return 5;
    }
    return -1;
}

} // namespace rme::renderer
