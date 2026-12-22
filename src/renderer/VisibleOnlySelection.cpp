#include "renderer/VisibleOnlySelection.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <unordered_set>
#include <vector>

namespace rme::renderer {

namespace {

constexpr size_t kMaxClipVertices = 16;
constexpr double kEdgeEps = 1e-7;

struct ScreenVertex {
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
};

bool isFiniteVec4(const Vec4& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z) && std::isfinite(v.w);
}

bool isFiniteDVec4(const glm::dvec4& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z) && std::isfinite(v.w);
}

bool isFiniteMat4(const Mat4& m) {
    for (int c = 0; c < 4; ++c) {
        for (int r = 0; r < 4; ++r) {
            if (!std::isfinite(m[c][r])) return false;
        }
    }
    return true;
}

// Signed distance to a clip-space frustum plane. Inside is >= 0.
// Planes: 0 near (z + w), 1 far (w - z), 2 left (x + w),
//         3 right (w - x), 4 bottom (y + w), 5 top (w - y).
double clipPlaneDistance(int plane, const glm::dvec4& v) {
    switch (plane) {
        case 0: return v.z + v.w;
        case 1: return v.w - v.z;
        case 2: return v.x + v.w;
        case 3: return v.w - v.x;
        case 4: return v.y + v.w;
        default: return v.w - v.y;
    }
}

size_t clipPolygonAgainstPlane(int plane, const std::array<glm::dvec4, kMaxClipVertices>& in,
                               size_t count, std::array<glm::dvec4, kMaxClipVertices>& out) {
    if (count == 0) return 0;
    size_t outCount = 0;
    glm::dvec4 prev = in[count - 1];
    double prevDist = clipPlaneDistance(plane, prev);
    bool prevInside = prevDist >= 0.0;

    for (size_t i = 0; i < count; ++i) {
        const glm::dvec4 cur = in[i];
        const double curDist = clipPlaneDistance(plane, cur);
        const bool curInside = curDist >= 0.0;

        if (curInside != prevInside) {
            const double denom = prevDist - curDist;
            if (std::isfinite(denom) && denom != 0.0) {
                const double t = prevDist / denom;
                const glm::dvec4 hit = prev + (cur - prev) * t;
                if (isFiniteDVec4(hit) && outCount < kMaxClipVertices) {
                    out[outCount++] = hit;
                }
            }
        }
        if (curInside && outCount < kMaxClipVertices) {
            out[outCount++] = cur;
        }
        prev = cur;
        prevDist = curDist;
        prevInside = curInside;
    }
    return outCount;
}

bool projectClipVertex(const glm::dvec4& clip, double viewportWidth, double viewportHeight,
                       ScreenVertex* out) {
    if (!isFiniteDVec4(clip)) return false;
    if (!(clip.w > 1e-9) || !std::isfinite(clip.w)) return false;
    const double invW = 1.0 / clip.w;
    const double ndcX = clip.x * invW;
    const double ndcY = clip.y * invW;
    const double ndcZ = clip.z * invW;
    if (!std::isfinite(ndcX) || !std::isfinite(ndcY) || !std::isfinite(ndcZ)) return false;
    if (ndcZ < -1.0001 || ndcZ > 1.0001) return false;
    out->x = (ndcX * 0.5 + 0.5) * viewportWidth;
    out->y = (0.5 - ndcY * 0.5) * viewportHeight;
    out->z = std::clamp(ndcZ, -1.0, 1.0);
    return true;
}

double edgeFunction(double ax, double ay, double bx, double by, double px, double py) {
    return (bx - ax) * (py - ay) - (by - ay) * (px - ax);
}

void rasterizeTriangle(const ScreenVertex& a, const ScreenVertex& b, const ScreenVertex& c,
                       int rectX0, int rectY0, int rectX1, int rectY1, int rectWidth,
                       std::vector<float>& depth, std::vector<uint32_t>& owner, uint32_t slot) {
    if (!std::isfinite(a.x) || !std::isfinite(a.y) || !std::isfinite(a.z) ||
        !std::isfinite(b.x) || !std::isfinite(b.y) || !std::isfinite(b.z) ||
        !std::isfinite(c.x) || !std::isfinite(c.y) || !std::isfinite(c.z)) {
        return;
    }

    const double area = edgeFunction(a.x, a.y, b.x, b.y, c.x, c.y);
    if (!std::isfinite(area) || std::fabs(area) < 1e-12) return;

    const double minX = std::min({a.x, b.x, c.x});
    const double maxX = std::max({a.x, b.x, c.x});
    const double minY = std::min({a.y, b.y, c.y});
    const double maxY = std::max({a.y, b.y, c.y});
    if (!std::isfinite(minX) || !std::isfinite(maxX) || !std::isfinite(minY) || !std::isfinite(maxY)) {
        return;
    }

    // Conservative pixel bounding box clamped to the rect pixel grid.
    const double loX = std::clamp(std::floor(minX), static_cast<double>(rectX0),
                                  static_cast<double>(rectX1));
    const double hiX = std::clamp(std::ceil(maxX), static_cast<double>(rectX0),
                                  static_cast<double>(rectX1));
    const double loY = std::clamp(std::floor(minY), static_cast<double>(rectY0),
                                  static_cast<double>(rectY1));
    const double hiY = std::clamp(std::ceil(maxY), static_cast<double>(rectY0),
                                  static_cast<double>(rectY1));
    if (hiX <= loX || hiY <= loY) return;

    const int pxBegin = static_cast<int>(loX);
    const int pxEnd = std::min(rectX1 - 1, static_cast<int>(hiX));
    const int pyBegin = static_cast<int>(loY);
    const int pyEnd = std::min(rectY1 - 1, static_cast<int>(hiY));
    if (pxEnd < pxBegin || pyEnd < pyBegin) return;

    for (int py = pyBegin; py <= pyEnd; ++py) {
        const double sampleY = static_cast<double>(py) + 0.5;
        for (int px = pxBegin; px <= pxEnd; ++px) {
            const double sampleX = static_cast<double>(px) + 0.5;
            const double l0 = edgeFunction(b.x, b.y, c.x, c.y, sampleX, sampleY) / area;
            const double l1 = edgeFunction(c.x, c.y, a.x, a.y, sampleX, sampleY) / area;
            const double l2 = 1.0 - l0 - l1;
            if (!std::isfinite(l0) || !std::isfinite(l1) || !std::isfinite(l2)) continue;
            if (l0 < -kEdgeEps || l1 < -kEdgeEps || l2 < -kEdgeEps) continue;

            const double z = l0 * a.z + l1 * b.z + l2 * c.z;
            if (!std::isfinite(z)) continue;
            const float zf = static_cast<float>(std::clamp(z, -1.0, 1.0));
            const size_t idx = static_cast<size_t>(py - rectY0) * static_cast<size_t>(rectWidth) +
                               static_cast<size_t>(px - rectX0);
            if (zf < depth[idx]) {
                depth[idx] = zf;
                owner[idx] = slot;
            }
        }
    }
}

} // namespace

VisibleBoxRect normalizedVisibleBoxRect(const Vec2& a, const Vec2& b) {
    VisibleBoxRect out;
    if (!std::isfinite(a.x) || !std::isfinite(a.y) || !std::isfinite(b.x) ||
        !std::isfinite(b.y)) {
        return out;
    }
    out.x0 = std::min(a.x, b.x);
    out.x1 = std::max(a.x, b.x);
    out.y0 = std::min(a.y, b.y);
    out.y1 = std::max(a.y, b.y);
    return out;
}

std::vector<PieceId> selectPiecesVisibleOnly(const SceneEval& eval, const Camera& camera,
                                             const VisibleBoxRect& rect, int viewportWidth,
                                             int viewportHeight, bool includeMarkers) {
    std::vector<PieceId> result;
    if (viewportWidth <= 0 || viewportHeight <= 0) return result;
    if (!std::isfinite(rect.x0) || !std::isfinite(rect.y0) || !std::isfinite(rect.x1) ||
        !std::isfinite(rect.y1)) {
        return result;
    }
    if (!(rect.x1 > rect.x0) || !(rect.y1 > rect.y0)) return result;

    const double vw = static_cast<double>(viewportWidth);
    const double vh = static_cast<double>(viewportHeight);
    const double cx0 = std::clamp(static_cast<double>(rect.x0), 0.0, vw);
    const double cy0 = std::clamp(static_cast<double>(rect.y0), 0.0, vh);
    const double cx1 = std::clamp(static_cast<double>(rect.x1), 0.0, vw);
    const double cy1 = std::clamp(static_cast<double>(rect.y1), 0.0, vh);
    if (!(cx1 > cx0) || !(cy1 > cy0)) return result;

    // Pixel grid: pixel (px, py) covers [px, px+1) x [py, py+1) and is
    // sampled at its center (px+0.5, py+0.5). Include pixels whose centers lie
    // inside the clamped logical rectangle.
    const int ix0 = std::clamp(static_cast<int>(std::ceil(cx0 - 0.5)), 0, viewportWidth);
    const int ix1 = std::clamp(static_cast<int>(std::floor(cx1 - 0.5)) + 1, 0, viewportWidth);
    const int iy0 = std::clamp(static_cast<int>(std::ceil(cy0 - 0.5)), 0, viewportHeight);
    const int iy1 = std::clamp(static_cast<int>(std::floor(cy1 - 0.5)) + 1, 0, viewportHeight);

    std::vector<bool> selected(eval.pieces.size(), false);

    if (ix1 > ix0 && iy1 > iy0) {
        const int rectW = ix1 - ix0;
        const int rectH = iy1 - iy0;
        const size_t pixelCount = static_cast<size_t>(rectW) * static_cast<size_t>(rectH);
        std::vector<float> depth(pixelCount, std::numeric_limits<float>::infinity());
        std::vector<uint32_t> owner(pixelCount, 0u);

        const float aspect = static_cast<float>(viewportWidth) / static_cast<float>(viewportHeight);
        const Mat4 viewProj = camera.viewProjection(aspect);
        const bool validViewProj = isFiniteMat4(viewProj);

        if (validViewProj) {
            for (size_t pieceIndex = 0; pieceIndex < eval.pieces.size(); ++pieceIndex) {
                const EvaluatedPiece& ep = eval.pieces[pieceIndex];
                if (!ep.visible || ep.isEmptyMarker || !ep.piece) continue;
                const Mesh& mesh = ep.piece->mesh;
                if (mesh.vertices.empty() || mesh.indices.size() < 3) continue;
                if (!isFiniteMat4(ep.worldMatrix)) continue;

                const Mat3 linear(ep.worldMatrix);
                const float det = glm::determinant(linear);
                if (!std::isfinite(det) || std::fabs(det) < 1e-20f) continue;

                const Mat4 mvp = viewProj * ep.worldMatrix;
                if (!isFiniteMat4(mvp)) continue;

                const size_t vertexCount = mesh.vertices.size();
                const uint32_t slot = static_cast<uint32_t>(pieceIndex + 1);
                const size_t indexCount = mesh.indices.size();

                for (size_t t = 0; t + 2 < indexCount; t += 3) {
                    const uint32_t indices[3] = {mesh.indices[t], mesh.indices[t + 1],
                                                 mesh.indices[t + 2]};
                    if (indices[0] >= vertexCount || indices[1] >= vertexCount ||
                        indices[2] >= vertexCount) {
                        continue;
                    }

                    std::array<glm::dvec4, kMaxClipVertices> polyA{};
                    std::array<glm::dvec4, kMaxClipVertices> polyB{};
                    bool validTriangle = true;
                    for (int k = 0; k < 3; ++k) {
                        const Vec3& pos = mesh.vertices[indices[k]].position;
                        if (!std::isfinite(pos.x) || !std::isfinite(pos.y) ||
                            !std::isfinite(pos.z)) {
                            validTriangle = false;
                            break;
                        }
                        const Vec4 clip = mvp * Vec4(pos, 1.0f);
                        if (!isFiniteVec4(clip)) {
                            validTriangle = false;
                            break;
                        }
                        polyA[static_cast<size_t>(k)] = glm::dvec4(clip);
                    }
                    if (!validTriangle) continue;

                    size_t polyCount = 3;
                    for (int plane = 0; plane < 6 && polyCount >= 3; ++plane) {
                        polyCount = clipPolygonAgainstPlane(plane, polyA, polyCount, polyB);
                        polyA.swap(polyB);
                    }
                    if (polyCount < 3) continue;

                    std::array<ScreenVertex, kMaxClipVertices> screen{};
                    bool projected = true;
                    for (size_t i = 0; i < polyCount; ++i) {
                        if (!projectClipVertex(polyA[i], vw, vh, &screen[i])) {
                            projected = false;
                            break;
                        }
                    }
                    if (!projected) continue;

                    for (size_t i = 1; i + 1 < polyCount; ++i) {
                        rasterizeTriangle(screen[0], screen[i], screen[i + 1], ix0, iy0, ix1, iy1,
                                          rectW, depth, owner, slot);
                    }
                }
            }
        }

        for (uint32_t slot : owner) {
            if (slot != 0 && static_cast<size_t>(slot) <= selected.size()) {
                selected[static_cast<size_t>(slot - 1)] = true;
            }
        }
    }

    if (includeMarkers) {
        for (size_t i = 0; i < eval.pieces.size(); ++i) {
            const EvaluatedPiece& ep = eval.pieces[i];
            if (!ep.visible || !ep.isEmptyMarker) continue;
            const Vec3 pivot(ep.worldMatrix[3]);
            if (!std::isfinite(pivot.x) || !std::isfinite(pivot.y) || !std::isfinite(pivot.z)) {
                continue;
            }
            const ScreenPoint sp = camera.project(pivot, viewportWidth, viewportHeight);
            if (!sp.visible || !std::isfinite(sp.x) || !std::isfinite(sp.y)) continue;
            if (sp.x >= cx0 && sp.x <= cx1 && sp.y >= cy0 && sp.y <= cy1) {
                selected[i] = true;
            }
        }
    }

    std::unordered_set<PieceId> seen;
    seen.reserve(eval.pieces.size() * 2 + 1);
    for (size_t i = 0; i < eval.pieces.size(); ++i) {
        if (!selected[i]) continue;
        const PieceId id = eval.pieces[i].id;
        if (id == kInvalidPiece) continue;
        if (seen.insert(id).second) result.push_back(id);
    }
    return result;
}

} // namespace rme::renderer
