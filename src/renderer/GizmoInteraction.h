#pragma once

#include "core/Model.h"
#include "core/Types.h"
#include "renderer/Camera.h"
#include "renderer/SceneEval.h"

#include <array>
#include <cstdint>

namespace rme::renderer {

/// Screen-space gizmo handles. Plane handles correspond to the three axis
/// pairs: XY (0,1), XZ (0,2), YZ (1,2).
enum class GizmoHandle {
    None,
    X,
    Y,
    Z,
    Center,
    PlaneXY,
    PlaneXZ,
    PlaneYZ,
};

/// Axis index (0/1/2) for single-axis handles, -1 otherwise.
int axisIndexForHandle(GizmoHandle handle);

/// First / second plane axis index (0/1/2) for plane handles, -1 otherwise.
int planeAxisA(GizmoHandle handle);
int planeAxisB(GizmoHandle handle);

/// Plane handle for an unordered pair of distinct valid axis indices, else None.
GizmoHandle planeHandleForAxes(int a, int b);
bool isPlaneHandle(GizmoHandle handle);

/// Projected parallelogram of a plane handle. Corners in cyclic order:
/// p[0] = origin, p[1] = origin + a*off, p[2] = origin + (a+b)*off,
/// p[3] = origin + b*off. ok is true iff all four corners are finite and
/// in front of the camera.
struct PlaneHandleQuad {
    Vec2 p[4];
    bool ok = false;
};

/// Projects the three plane handles. Index 0 = XY, 1 = XZ, 2 = YZ.
std::array<PlaneHandleQuad, 3> projectPlaneHandles(const Camera& camera, const Vec3& origin,
                                                   const Mat3& basis, float axisLenWorld,
                                                   int viewportWidth, int viewportHeight,
                                                   float offsetFactor = 0.38f);

/// Convex quad containment including edges. False for !ok or degenerate quads.
bool pointInQuad2D(const PlaneHandleQuad& quad, const Vec2& point);

/// Returns the smallest-area plane handle containing the point (inflation of
/// the quad edges by extraPixels is supported). None if no handle matches.
GizmoHandle hitTestPlaneHandles(const std::array<PlaneHandleQuad, 3>& quads, const Vec2& mouse,
                                float extraPixels = 0.0f);

/// World-space movement along an axis line between two rays, matching the
/// viewport's axisDragDistance semantics: uses the closest ray/line parameter
/// when valid, otherwise falls back to projecting onto the camera-facing plane.
bool computeAxisDragDelta(const Ray& currentRay, const Ray& pressRay, const Vec3& origin,
                          const Vec3& axis, bool axisParamValid, float axisParam0,
                          bool pressPlaneHitValid, const Vec3& pressPlaneHit,
                          const Vec3& cameraPlaneNormal, Vec3* outWorldDelta);

/// World-space movement constrained to a plane through `origin` with `normal`.
/// With snap enabled the delta is projected onto axisA/axisB, snapped to
/// snapStep and reconstructed from those axes.
bool computePlaneDragDelta(const Ray& currentRay, const Ray& pressRay, const Vec3& origin,
                           const Vec3& normal, const Vec3& axisA, const Vec3& axisB,
                           float snapStep, bool snap, Vec3* outWorldDelta);

struct VertexSnapResult {
    bool found = false;
    PieceId piece = kInvalidPiece;
    uint32_t vertex = kInvalidPiece;
    Vec3 world{0.0f};
    float distancePx = 0.0f;
};

/// Finds the nearest projected mesh vertex of a visible, non-marker,
/// non-singular piece within maxPixelRadius. Ties keep the first encountered
/// vertex (piece order, then vertex index order).
VertexSnapResult findNearestVertex(const SceneEval& eval, const Camera& camera, const Vec2& mouse,
                                   int viewportWidth, int viewportHeight, float maxPixelRadius);

/// Delta from startPivot to the snapped vertex, or zero when no snap is active.
Vec3 snapDeltaToVertex(const Vec3& startPivot, const VertexSnapResult& snap);

/// Basis columns for a gizmo: piece local rotation when localAxis or
/// forceLocalAxes is set, otherwise world identity. Invalid matrices yield
/// identity.
Mat3 gizmoBasisForMode(const Mat4& worldMatrix, bool localAxis, bool forceLocalAxes);

} // namespace rme::renderer
