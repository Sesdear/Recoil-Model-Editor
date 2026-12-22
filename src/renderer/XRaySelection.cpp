#include "renderer/XRaySelection.h"

#include <algorithm>
#include <cmath>
#include <unordered_set>
#include <vector>

namespace rme::renderer {

namespace {

constexpr double kClipWMin = 1e-6;
constexpr double kDegenerateCrossSq = 1e-24;
constexpr double kMinArea2 = 1e-12;

struct Point2 {
    double x = 0.0;
    double y = 0.0;
};

bool isFiniteVec3(const Vec3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

bool isFiniteMat4(const Mat4& m) {
    for (int c = 0; c < 4; ++c) {
        for (int r = 0; r < 4; ++r) {
            if (!std::isfinite(m[c][r])) return false;
        }
    }
    return true;
}

bool isFiniteClip(const glm::dvec4& p) {
    return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z) && std::isfinite(p.w);
}

double clipPlaneValue(const glm::dvec4& p, int plane) {
    switch (plane) {
        case 0: return p.w - kClipWMin; // w >= eps
        case 1: return p.x + p.w;       // left:   x >= -w
        case 2: return p.w - p.x;       // right:  x <= w
        case 3: return p.y + p.w;       // bottom: y >= -w
        case 4: return p.w - p.y;       // top:    y <= w
        case 5: return p.z + p.w;       // near:   z >= -w
        case 6: return p.w - p.z;       // far:    z <= w
        default: return -1.0;
    }
}

bool clipHomogeneousPolygon(std::vector<glm::dvec4>& polygon, int plane) {
    if (polygon.empty()) return false;
    std::vector<glm::dvec4> clipped;
    clipped.reserve(polygon.size() + 2);

    glm::dvec4 prev = polygon.back();
    double prevValue = clipPlaneValue(prev, plane);
    bool prevInside = prevValue >= 0.0;
    if (!std::isfinite(prevValue)) return false;

    for (const glm::dvec4& cur : polygon) {
        const double curValue = clipPlaneValue(cur, plane);
        if (!std::isfinite(curValue)) return false;
        const bool curInside = curValue >= 0.0;
        if (prevInside != curInside) {
            const double denom = prevValue - curValue;
            if (!std::isfinite(denom) || std::fabs(denom) <= 1e-30) return false;
            const double t = prevValue / denom;
            if (!std::isfinite(t)) return false;
            const glm::dvec4 hit = prev + (cur - prev) * t;
            if (!isFiniteClip(hit)) return false;
            clipped.push_back(hit);
        }
        if (curInside) {
            if (!isFiniteClip(cur)) return false;
            clipped.push_back(cur);
        }
        prev = cur;
        prevValue = curValue;
        prevInside = curInside;
    }

    polygon.swap(clipped);
    return polygon.size() >= 3;
}

double rectEdgeValue(const Point2& p, int edge, double x0, double y0, double x1, double y1) {
    switch (edge) {
        case 0: return p.x - x0;
        case 1: return x1 - p.x;
        case 2: return p.y - y0;
        case 3: return y1 - p.y;
        default: return -1.0;
    }
}

bool clipPolygonToRect(std::vector<Point2>& polygon, double x0, double y0, double x1, double y1) {
    for (int edge = 0; edge < 4; ++edge) {
        if (polygon.empty()) return false;
        std::vector<Point2> clipped;
        clipped.reserve(polygon.size() + 2);

        Point2 prev = polygon.back();
        double prevValue = rectEdgeValue(prev, edge, x0, y0, x1, y1);
        bool prevInside = prevValue >= 0.0;
        for (const Point2& cur : polygon) {
            const double curValue = rectEdgeValue(cur, edge, x0, y0, x1, y1);
            const bool curInside = curValue >= 0.0;
            if (prevInside != curInside) {
                const double denom = prevValue - curValue;
                if (!std::isfinite(denom) || std::fabs(denom) <= 1e-30) return false;
                const double t = prevValue / denom;
                if (!std::isfinite(t)) return false;
                clipped.push_back({prev.x + (cur.x - prev.x) * t, prev.y + (cur.y - prev.y) * t});
            }
            if (curInside) clipped.push_back(cur);
            prev = cur;
            prevValue = curValue;
            prevInside = curInside;
        }
        polygon.swap(clipped);
        if (polygon.size() < 3) return false;
    }
    return true;
}

bool polygonHasArea(const std::vector<Point2>& polygon) {
    if (polygon.size() < 3) return false;
    double area2 = 0.0;
    for (size_t i = 0; i < polygon.size(); ++i) {
        const Point2& a = polygon[i];
        const Point2& b = polygon[(i + 1) % polygon.size()];
        area2 += a.x * b.y - b.x * a.y;
    }
    return std::isfinite(area2) && std::fabs(area2) > kMinArea2;
}

bool triangleOverlapsRect(const glm::dvec3& a, const glm::dvec3& b, const glm::dvec3& c,
                          const glm::dmat4& clipFromLocal, double width, double height,
                          double rx0, double ry0, double rx1, double ry1) {
    std::vector<glm::dvec4> polygon{
        clipFromLocal * glm::dvec4(a, 1.0),
        clipFromLocal * glm::dvec4(b, 1.0),
        clipFromLocal * glm::dvec4(c, 1.0),
    };
    for (const glm::dvec4& p : polygon) {
        if (!isFiniteClip(p)) return false;
    }
    for (int plane = 0; plane <= 6; ++plane) {
        if (!clipHomogeneousPolygon(polygon, plane)) return false;
    }

    std::vector<Point2> screen;
    screen.reserve(polygon.size());
    for (const glm::dvec4& p : polygon) {
        if (!(p.w > 0.0)) return false;
        const double ndcX = p.x / p.w;
        const double ndcY = p.y / p.w;
        const double sx = (ndcX * 0.5 + 0.5) * width;
        const double sy = (0.5 - ndcY * 0.5) * height;
        if (!std::isfinite(sx) || !std::isfinite(sy)) return false;
        screen.push_back({sx, sy});
    }
    if (!clipPolygonToRect(screen, rx0, ry0, rx1, ry1)) return false;
    return polygonHasArea(screen);
}

} // namespace

ScreenRect normalizedScreenRect(const Vec2& a, const Vec2& b) {
    const float ax = std::isfinite(a.x) ? a.x : 0.0f;
    const float ay = std::isfinite(a.y) ? a.y : 0.0f;
    const float bx = std::isfinite(b.x) ? b.x : 0.0f;
    const float by = std::isfinite(b.y) ? b.y : 0.0f;
    ScreenRect rect;
    rect.x0 = std::min(ax, bx);
    rect.y0 = std::min(ay, by);
    rect.x1 = std::max(ax, bx);
    rect.y1 = std::max(ay, by);
    return rect;
}

std::vector<PieceId> selectPiecesXRay(const SceneEval& eval, const Camera& camera, const ScreenRect& rect,
                                      int viewportWidth, int viewportHeight, bool includeMarkers) {
    std::vector<PieceId> selected;
    if (!std::isfinite(rect.x0) || !std::isfinite(rect.y0) || !std::isfinite(rect.x1) ||
        !std::isfinite(rect.y1)) {
        return selected;
    }
    const double width = static_cast<double>(std::max(1, viewportWidth));
    const double height = static_cast<double>(std::max(1, viewportHeight));
    // Clamp the selection rectangle to the viewport so markers projected
    // outside the widget cannot be selected by a drag extending past an edge.
    const double rawX0 = static_cast<double>(std::min(rect.x0, rect.x1));
    const double rawY0 = static_cast<double>(std::min(rect.y0, rect.y1));
    const double rawX1 = static_cast<double>(std::max(rect.x0, rect.x1));
    const double rawY1 = static_cast<double>(std::max(rect.y0, rect.y1));
    const double rx0 = std::clamp(rawX0, 0.0, width);
    const double ry0 = std::clamp(rawY0, 0.0, height);
    const double rx1 = std::clamp(rawX1, 0.0, width);
    const double ry1 = std::clamp(rawY1, 0.0, height);
    if (!(rx0 < rx1) || !(ry0 < ry1)) return selected;

    const float aspect = static_cast<float>(width / height);
    const Mat4 viewProj = camera.viewProjection(aspect);
    if (!isFiniteMat4(viewProj)) return selected;
    const glm::dmat4 viewProjD(viewProj);

    std::unordered_set<PieceId> added;
    for (const EvaluatedPiece& ep : eval.pieces) {
        if (!ep.visible) continue;

        if (ep.isEmptyMarker) {
            if (!includeMarkers) continue;
            const Vec3 pivot = Vec3(ep.worldMatrix[3]);
            if (!isFiniteVec3(pivot)) continue;
            const ScreenPoint sp = camera.project(pivot, viewportWidth, viewportHeight);
            if (!sp.visible || !std::isfinite(sp.x) || !std::isfinite(sp.y)) continue;
            if (sp.x < rx0 || sp.x > rx1 || sp.y < ry0 || sp.y > ry1) continue;
            if (added.insert(ep.id).second) selected.push_back(ep.id);
            continue;
        }

        if (!ep.piece) continue;
        const Mesh& mesh = ep.piece->mesh;
        if (mesh.vertices.empty() || mesh.indices.size() < 3) continue;
        if (!isFiniteMat4(ep.worldMatrix)) continue;
        const Mat3 linear(ep.worldMatrix);
        const float determinant = glm::determinant(linear);
        if (!std::isfinite(determinant) || std::fabs(determinant) < 1e-20f) continue;

        const glm::dmat4 clipFromLocal = viewProjD * glm::dmat4(ep.worldMatrix);
        bool hit = false;
        const size_t vertexCount = mesh.vertices.size();
        for (size_t t = 0; t + 2 < mesh.indices.size(); t += 3) {
            const uint32_t i0 = mesh.indices[t];
            const uint32_t i1 = mesh.indices[t + 1];
            const uint32_t i2 = mesh.indices[t + 2];
            if (i0 >= vertexCount || i1 >= vertexCount || i2 >= vertexCount) continue;
            const Vec3 p0 = mesh.vertices[i0].position;
            const Vec3 p1 = mesh.vertices[i1].position;
            const Vec3 p2 = mesh.vertices[i2].position;
            if (!isFiniteVec3(p0) || !isFiniteVec3(p1) || !isFiniteVec3(p2)) continue;

            const glm::dvec3 a(p0.x, p0.y, p0.z);
            const glm::dvec3 b(p1.x, p1.y, p1.z);
            const glm::dvec3 c(p2.x, p2.y, p2.z);
            const glm::dvec3 cross = glm::cross(b - a, c - a);
            if (!(glm::dot(cross, cross) > kDegenerateCrossSq)) continue;

            if (triangleOverlapsRect(a, b, c, clipFromLocal, width, height, rx0, ry0, rx1, ry1)) {
                hit = true;
                break;
            }
        }
        if (hit && added.insert(ep.id).second) selected.push_back(ep.id);
    }
    return selected;
}

} // namespace rme::renderer
