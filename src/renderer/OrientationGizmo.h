#pragma once

#include "core/Types.h"
#include "renderer/Camera.h"

#include <array>

namespace rme::renderer {

/// One clickable endpoint of the interactive XYZ orientation indicator.
struct OrientationGizmoAxis {
    FixedView view = FixedView::PosX;
    int axis = 0;      // 0 = X, 1 = Y, 2 = Z
    int sign = 1;      // +1 or -1
    Vec2 dir{1.0f, 0.0f}; // unit direction from widget centre to endpoint
    Vec2 end{0.0f, 0.0f}; // endpoint in logical widget pixels
    bool outOfPlane = false; // axis nearly parallel to view direction
    float depth = 0.0f;      // view-space depth for draw ordering
};

/// Deterministic layout of the top-right orientation indicator for a camera
/// and viewport size (logical pixels). All six signed axes have distinct
/// clickable endpoints; `visible` is false for tiny viewports.
struct OrientationGizmoLayout {
    bool visible = false;
    Vec2 center{0.0f, 0.0f};
    float radius = 46.0f;
    float armLength = 30.0f;
    /// Ordered PosX, NegX, PosY, NegY, PosZ, NegZ.
    std::array<OrientationGizmoAxis, 6> axes{};
};

OrientationGizmoLayout computeOrientationGizmoLayout(const Camera& camera, int viewportWidth,
                                                     int viewportHeight);

/// Hit test in logical widget pixels against the six axis endpoints (within
/// hitRadiusPx, default 11 px). Returns false when the layout is hidden or
/// nothing was hit. Ties resolve to the closest endpoint.
bool hitTestOrientationGizmo(const OrientationGizmoLayout& layout, const Vec2& mouse,
                             FixedView* outView, float hitRadiusPx = 11.0f);

/// Index in OrientationGizmoLayout::axes for a FixedView (0..5).
int orientationGizmoAxisIndex(FixedView view);

} // namespace rme::renderer
