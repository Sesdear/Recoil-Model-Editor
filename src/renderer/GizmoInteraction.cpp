#include "renderer/GizmoInteraction.h"

#include <algorithm>
#include <cmath>

namespace rme::renderer {

namespace {

bool finiteVec2(const Vec2& v) {
    return std::isfinite(v.x) && std::isfinite(v.y);
}

bool finiteVec3(const Vec3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

bool finiteMat4(const Mat4& m) {
    for (int c = 0; c < 4; ++c) {
        for (int r = 0; r < 4; ++r) {
            if (!std::isfinite(m[c][r])) return false;
        }
    }
    return true;
}

bool validRay(const Ray& ray) {
    if (!finiteVec3(ray.origin) || !finiteVec3(ray.direction)) return false;
    const float len = glm::length(ray.direction);
    return std::isfinite(len) && len > 1e-8f;
}

float dot2(const Vec2& a, const Vec2& b) {
    return a.x * b.x + a.y * b.y;
}

float cross2(const Vec2& a, const Vec2& b) {
    return a.x * b.y - a.y * b.x;
}

float quadSignedArea2(const PlaneHandleQuad& quad) {
    // Fan triangulation relative to p[0] avoids catastrophic cancellation for
    // projected quads far from the screen origin.
    const Vec2 a = quad.p[1] - quad.p[0];
    const Vec2 b = quad.p[2] - quad.p[0];
    const Vec2 c = quad.p[3] - quad.p[0];
    return cross2(a, b) + cross2(b, c);
}

bool quadIsDegenerate(const PlaneHandleQuad& quad) {
    float maxEdge2 = 0.0f;
    for (int i = 0; i < 4; ++i) {
        const Vec2 edge = quad.p[(i + 1) % 4] - quad.p[i];
        maxEdge2 = std::max(maxEdge2, dot2(edge, edge));
    }
    if (!std::isfinite(maxEdge2) || maxEdge2 < 1e-12f) return true;
    const float area2 = quadSignedArea2(quad);
    // Reject collinear / edge-on projections whose area is numerical noise.
    return !std::isfinite(area2) || std::fabs(area2) <= 1e-5f * maxEdge2;
}

bool pointInQuadExpanded(const PlaneHandleQuad& quad, const Vec2& point, float extraPixels) {
    if (!quad.ok || !finiteVec2(point)) return false;
    for (const Vec2& p : quad.p) {
        if (!finiteVec2(p)) return false;
    }
    if (quadIsDegenerate(quad)) return false;
    const float area2 = quadSignedArea2(quad);
    const float winding = area2 > 0.0f ? 1.0f : -1.0f;
    const float tolerance = 1e-4f;
    for (int i = 0; i < 4; ++i) {
        const Vec2& a = quad.p[i];
        const Vec2& b = quad.p[(i + 1) % 4];
        const Vec2 edge = b - a;
        const float len = glm::length(edge);
        if (!std::isfinite(len)) return false;
        if (len < 1e-8f) continue;
        // Positive inside distance for a consistently wound convex polygon.
        const float signedDist = winding * cross2(edge, point - a) / len;
        if (!std::isfinite(signedDist)) return false;
        if (signedDist < -extraPixels - tolerance) return false;
    }
    return true;
}

float quadArea(const PlaneHandleQuad& quad) {
    if (quadIsDegenerate(quad)) return 0.0f;
    return std::fabs(quadSignedArea2(quad)) * 0.5f;
}

} // namespace

int axisIndexForHandle(GizmoHandle handle) {
    switch (handle) {
        case GizmoHandle::X: return 0;
        case GizmoHandle::Y: return 1;
        case GizmoHandle::Z: return 2;
        default: return -1;
    }
}

int planeAxisA(GizmoHandle handle) {
    switch (handle) {
        case GizmoHandle::PlaneXY: return 0;
        case GizmoHandle::PlaneXZ: return 0;
        case GizmoHandle::PlaneYZ: return 1;
        default: return -1;
    }
}

int planeAxisB(GizmoHandle handle) {
    switch (handle) {
        case GizmoHandle::PlaneXY: return 1;
        case GizmoHandle::PlaneXZ: return 2;
        case GizmoHandle::PlaneYZ: return 2;
        default: return -1;
    }
}

GizmoHandle planeHandleForAxes(int a, int b) {
    if (a == b || a < 0 || a > 2 || b < 0 || b > 2) return GizmoHandle::None;
    if (a > b) std::swap(a, b);
    if (a == 0 && b == 1) return GizmoHandle::PlaneXY;
    if (a == 0 && b == 2) return GizmoHandle::PlaneXZ;
    return GizmoHandle::PlaneYZ;
}

bool isPlaneHandle(GizmoHandle handle) {
    return handle == GizmoHandle::PlaneXY || handle == GizmoHandle::PlaneXZ ||
           handle == GizmoHandle::PlaneYZ;
}

std::array<PlaneHandleQuad, 3> projectPlaneHandles(const Camera& camera, const Vec3& origin,
                                                   const Mat3& basis, float axisLenWorld,
                                                   int viewportWidth, int viewportHeight,
                                                   float offsetFactor) {
    std::array<PlaneHandleQuad, 3> result{};
    if (!finiteVec3(origin) || !std::isfinite(axisLenWorld) || !(axisLenWorld > 0.0f) ||
        !std::isfinite(offsetFactor)) {
        return result;
    }
    const float offset = axisLenWorld * offsetFactor;
    if (!std::isfinite(offset)) return result;

    static constexpr int kPairs[3][2] = {{0, 1}, {0, 2}, {1, 2}};
    for (int i = 0; i < 3; ++i) {
        PlaneHandleQuad& quad = result[static_cast<size_t>(i)];
        const int a = kPairs[i][0];
        const int b = kPairs[i][1];
        const Vec3 axisA = basis[a];
        const Vec3 axisB = basis[b];
        if (!finiteVec3(axisA) || !finiteVec3(axisB)) continue;
        const Vec3 corners[4] = {
            origin,
            origin + axisA * offset,
            origin + (axisA + axisB) * offset,
            origin + axisB * offset,
        };
        bool ok = true;
        for (int c = 0; c < 4; ++c) {
            if (!finiteVec3(corners[c])) {
                ok = false;
                break;
            }
            const ScreenPoint sp = camera.project(corners[c], viewportWidth, viewportHeight);
            if (!sp.visible || !std::isfinite(sp.x) || !std::isfinite(sp.y)) {
                ok = false;
                break;
            }
            quad.p[c] = Vec2(sp.x, sp.y);
        }
        quad.ok = ok;
    }
    return result;
}

bool pointInQuad2D(const PlaneHandleQuad& quad, const Vec2& point) {
    return pointInQuadExpanded(quad, point, 0.0f);
}

GizmoHandle hitTestPlaneHandles(const std::array<PlaneHandleQuad, 3>& quads, const Vec2& mouse,
                                float extraPixels) {
    if (!finiteVec2(mouse)) return GizmoHandle::None;
    const float extra = (std::isfinite(extraPixels) && extraPixels > 0.0f) ? extraPixels : 0.0f;
    static constexpr GizmoHandle kHandles[3] = {GizmoHandle::PlaneXY, GizmoHandle::PlaneXZ,
                                                GizmoHandle::PlaneYZ};
    GizmoHandle best = GizmoHandle::None;
    float bestArea = 0.0f;
    for (int i = 0; i < 3; ++i) {
        const PlaneHandleQuad& quad = quads[static_cast<size_t>(i)];
        if (!pointInQuadExpanded(quad, mouse, extra)) continue;
        const float area = quadArea(quad);
        if (!std::isfinite(area) || !(area > 0.0f)) continue;
        if (best == GizmoHandle::None || area < bestArea) {
            best = kHandles[i];
            bestArea = area;
        }
    }
    return best;
}

bool computeAxisDragDelta(const Ray& currentRay, const Ray& pressRay, const Vec3& origin,
                          const Vec3& axis, bool axisParamValid, float axisParam0,
                          bool pressPlaneHitValid, const Vec3& pressPlaneHit,
                          const Vec3& cameraPlaneNormal, Vec3* outWorldDelta) {
    (void)pressRay;
    if (!outWorldDelta) return false;
    if (!finiteVec3(origin) || !finiteVec3(axis)) return false;
    const float axisLen = glm::length(axis);
    if (!std::isfinite(axisLen) || !(axisLen > 1e-8f)) return false;
    const Vec3 axisDir = axis / axisLen;
    if (!validRay(currentRay)) return false;

    if (axisParamValid && std::isfinite(axisParam0)) {
        float t = 0.0f;
        if (closestRayLineParam(currentRay, origin, axisDir, &t)) {
            const float d = t - axisParam0;
            if (std::isfinite(d)) {
                const Vec3 delta = axisDir * d;
                if (finiteVec3(delta)) {
                    *outWorldDelta = delta;
                    return true;
                }
            }
        }
    }

    if (pressPlaneHitValid && finiteVec3(pressPlaneHit) && finiteVec3(cameraPlaneNormal)) {
        const float normalLen = glm::length(cameraPlaneNormal);
        if (std::isfinite(normalLen) && normalLen > 1e-8f) {
            Vec3 hit;
            if (intersectRayPlane(currentRay, origin, cameraPlaneNormal, &hit)) {
                const float d = glm::dot(hit - pressPlaneHit, axisDir);
                if (std::isfinite(d)) {
                    const Vec3 delta = axisDir * d;
                    if (finiteVec3(delta)) {
                        *outWorldDelta = delta;
                        return true;
                    }
                }
            }
        }
    }
    return false;
}

bool computePlaneDragDelta(const Ray& currentRay, const Ray& pressRay, const Vec3& origin,
                           const Vec3& normal, const Vec3& axisA, const Vec3& axisB,
                           float snapStep, bool snap, Vec3* outWorldDelta) {
    if (!outWorldDelta) return false;
    if (!finiteVec3(origin) || !finiteVec3(normal)) return false;
    const float normalLen = glm::length(normal);
    if (!std::isfinite(normalLen) || !(normalLen > 1e-8f)) return false;
    if (!validRay(currentRay) || !validRay(pressRay)) return false;

    Vec3 a(1.0f, 0.0f, 0.0f);
    Vec3 b(0.0f, 1.0f, 0.0f);
    if (snap) {
        if (!std::isfinite(snapStep) || !(snapStep > 1e-6f)) return false;
        if (!finiteVec3(axisA) || !finiteVec3(axisB)) return false;
        const float lenA = glm::length(axisA);
        const float lenB = glm::length(axisB);
        if (!std::isfinite(lenA) || !std::isfinite(lenB) || !(lenA > 1e-8f) || !(lenB > 1e-8f)) {
            return false;
        }
        a = axisA / lenA;
        b = axisB / lenB;
    }

    Vec3 pressHit;
    Vec3 currentHit;
    if (!intersectRayPlane(pressRay, origin, normal, &pressHit)) return false;
    if (!intersectRayPlane(currentRay, origin, normal, &currentHit)) return false;
    if (!finiteVec3(pressHit) || !finiteVec3(currentHit)) return false;

    Vec3 delta = currentHit - pressHit;
    if (!finiteVec3(delta)) return false;
    if (snap) {
        const float projA = glm::dot(delta, a);
        const float projB = glm::dot(delta, b);
        if (!std::isfinite(projA) || !std::isfinite(projB)) return false;
        const float snappedA = std::round(projA / snapStep) * snapStep;
        const float snappedB = std::round(projB / snapStep) * snapStep;
        if (!std::isfinite(snappedA) || !std::isfinite(snappedB)) return false;
        delta = a * snappedA + b * snappedB;
        if (!finiteVec3(delta)) return false;
    }
    *outWorldDelta = delta;
    return true;
}

VertexSnapResult findNearestVertex(const SceneEval& eval, const Camera& camera, const Vec2& mouse,
                                   int viewportWidth, int viewportHeight, float maxPixelRadius) {
    VertexSnapResult best;
    if (!std::isfinite(maxPixelRadius) || maxPixelRadius < 0.0f) return best;
    if (!finiteVec2(mouse)) return best;

    for (const EvaluatedPiece& ep : eval.pieces) {
        if (!ep.visible || ep.isEmptyMarker || !ep.piece) continue;
        if (ep.piece->marker) continue;
        const Mesh& mesh = ep.piece->mesh;
        if (mesh.vertices.empty() || mesh.indices.size() < 3) continue;
        if (!finiteMat4(ep.worldMatrix)) continue;
        const Mat3 linear(ep.worldMatrix);
        const float det = glm::determinant(linear);
        if (!std::isfinite(det) || std::fabs(det) < 1e-20f) continue;

        for (size_t i = 0; i < mesh.vertices.size(); ++i) {
            const Vec3 world = Vec3(ep.worldMatrix * Vec4(mesh.vertices[i].position, 1.0f));
            if (!finiteVec3(world)) continue;
            const ScreenPoint sp = camera.project(world, viewportWidth, viewportHeight);
            if (!sp.visible || !std::isfinite(sp.x) || !std::isfinite(sp.y)) continue;
            const float dx = sp.x - mouse.x;
            const float dy = sp.y - mouse.y;
            const float dist = std::sqrt(dx * dx + dy * dy);
            if (!std::isfinite(dist)) continue;
            if (best.found) {
                if (!(dist < best.distancePx)) continue;
            } else {
                if (dist > maxPixelRadius) continue;
            }
            best.found = true;
            best.piece = ep.id;
            best.vertex = static_cast<uint32_t>(i);
            best.world = world;
            best.distancePx = dist;
        }
    }
    return best;
}

Vec3 snapDeltaToVertex(const Vec3& startPivot, const VertexSnapResult& snap) {
    if (!snap.found) return Vec3(0.0f);
    return snap.world - startPivot;
}

Mat3 gizmoBasisForMode(const Mat4& worldMatrix, bool localAxis, bool forceLocalAxes) {
    if (!forceLocalAxes && !localAxis) return Mat3(1.0f);
    const Quat q = rotationFromMatrix(worldMatrix);
    if (!std::isfinite(q.w) || !std::isfinite(q.x) || !std::isfinite(q.y) || !std::isfinite(q.z)) {
        return Mat3(1.0f);
    }
    const float qLen = glm::length(q);
    if (!std::isfinite(qLen) || !(qLen > 1e-8f)) return Mat3(1.0f);
    const Mat3 basis = glm::mat3_cast(q / qLen);
    for (int c = 0; c < 3; ++c) {
        for (int r = 0; r < 3; ++r) {
            if (!std::isfinite(basis[c][r])) return Mat3(1.0f);
        }
    }
    return basis;
}

} // namespace rme::renderer
