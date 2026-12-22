#include "renderer/SceneEval.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <unordered_set>

namespace rme::renderer {

namespace {

bool isFiniteVec(const Vec3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

bool isFiniteQuat(const Quat& q) {
    return std::isfinite(q.w) && std::isfinite(q.x) && std::isfinite(q.y) && std::isfinite(q.z);
}

bool isFiniteMat4(const Mat4& m) {
    for (int c = 0; c < 4; ++c) {
        for (int r = 0; r < 4; ++r) {
            if (!std::isfinite(m[c][r])) return false;
        }
    }
    return true;
}

bool ownVisibility(const Piece& piece, const AnimationPose* pose) {
    if (!piece.visible) return false;
    if (!pose) return true;
    const auto it = pose->pieces.find(piece.id);
    if (it != pose->pieces.end() && it->second.hasVisibility) return it->second.visible;
    return true;
}

} // namespace

Quat normalizeQuatSafe(const Quat& q) {
    if (!isFiniteQuat(q)) return Quat(1.0f, 0.0f, 0.0f, 0.0f);
    const float len = glm::length(q);
    if (!(len > 1e-8f)) return Quat(1.0f, 0.0f, 0.0f, 0.0f);
    return q / len;
}

Transform sanitizeTransform(const Transform& t) {
    Transform out = t;
    if (!isFiniteVec(out.position)) out.position = Vec3(0.0f);
    out.rotation = normalizeQuatSafe(out.rotation);
    if (!std::isfinite(out.scale.x)) out.scale.x = 1.0f;
    if (!std::isfinite(out.scale.y)) out.scale.y = 1.0f;
    if (!std::isfinite(out.scale.z)) out.scale.z = 1.0f;
    return out;
}

Mat4 localMatrixFromTransform(const Transform& t) {
    const Vec3 pos = isFiniteVec(t.position) ? t.position : Vec3(0.0f);
    Vec3 s = t.scale;
    if (!std::isfinite(s.x)) s.x = 1.0f;
    if (!std::isfinite(s.y)) s.y = 1.0f;
    if (!std::isfinite(s.z)) s.z = 1.0f;
    const Quat r = normalizeQuatSafe(t.rotation);
    return glm::translate(Mat4(1.0f), pos) * glm::mat4_cast(r) * glm::scale(Mat4(1.0f), s);
}

Quat rotationFromMatrix(const Mat4& m) {
    const Mat3 a = glm::mat3(m);
    Vec3 c0 = a[0];
    Vec3 c1 = a[1];
    const Vec3 c2 = a[2];
    const float l0 = glm::length(c0);
    if (!(l0 > 1e-8f) || !std::isfinite(l0)) return Quat(1.0f, 0.0f, 0.0f, 0.0f);
    c0 /= l0;
    c1 -= c0 * glm::dot(c0, c1);
    float l1 = glm::length(c1);
    if (!(l1 > 1e-8f) || !std::isfinite(l1)) {
        const Vec3 tmp = std::fabs(c0.y) < 0.9f ? Vec3(0.0f, 1.0f, 0.0f) : Vec3(1.0f, 0.0f, 0.0f);
        c1 = glm::cross(c0, tmp);
        l1 = glm::length(c1);
        if (!(l1 > 1e-8f)) return Quat(1.0f, 0.0f, 0.0f, 0.0f);
    }
    c1 /= l1;
    const Vec3 c2Ortho = glm::cross(c0, c1);
    (void)c2;
    Mat3 rot(1.0f);
    rot[0] = c0;
    rot[1] = c1;
    rot[2] = c2Ortho;
    return normalizeQuatSafe(glm::normalize(glm::quat_cast(rot)));
}

Mat3 normalMatrixFor(const Mat4& world) {
    const Mat3 m = glm::mat3(world);
    const float det = glm::determinant(m);
    if (!std::isfinite(det) || std::fabs(det) < 1e-20f) return Mat3(1.0f);
    return glm::transpose(glm::inverse(m));
}

Mat3 basisFromMatrixColumns(const Mat4& world, bool* ok) {
    const Mat3 m = glm::mat3(world);
    Mat3 out(1.0f);
    bool allOk = true;
    for (int i = 0; i < 3; ++i) {
        const Vec3 c = m[i];
        const float len = glm::length(c);
        if (len > 1e-8f && std::isfinite(len)) {
            out[i] = c / len;
        } else {
            out[i] = Vec3(0.0f);
            out[i][i] = 1.0f;
            allOk = false;
        }
    }
    if (ok) *ok = allOk;
    return out;
}

Transform effectiveLocalTransform(const Piece& piece, const AnimationPose* pose, const PoseOverrides& overrides) {
    Transform t = piece.transform;
    const auto overrideIt = overrides.transformOverrides.find(piece.id);
    if (overrideIt != overrides.transformOverrides.end()) {
        t = overrideIt->second;
    } else if (overrides.hasTransform && overrides.transformPiece == piece.id) {
        t = overrides.transform;
    }
    t = sanitizeTransform(t);

    if (pose) {
        const auto it = pose->pieces.find(piece.id);
        if (it != pose->pieces.end()) {
            const PiecePose& pp = it->second;
            if (pp.hasPosition && isFiniteVec(pp.positionDelta)) {
                const Vec3 p = t.position + pp.positionDelta;
                if (isFiniteVec(p)) t.position = p;
            }
            if (pp.hasRotation && isFiniteVec(pp.rotationDeltaDegrees)) {
                const Quat delta = normalizeQuatSafe(fromEulerDegrees(pp.rotationDeltaDegrees));
                t.rotation = normalizeQuatSafe(delta * t.rotation);
            }
            if (pp.hasScale && isFiniteVec(pp.scaleMultiplier)) {
                const Vec3 s = t.scale * pp.scaleMultiplier;
                if (isFiniteVec(s)) t.scale = s;
            }
        }
    }
    return t;
}

const EvaluatedPiece* SceneEval::find(PieceId id) const {
    const auto it = indexById.find(id);
    if (it == indexById.end() || it->second >= pieces.size()) return nullptr;
    return &pieces[it->second];
}

EvaluatedPiece* SceneEval::find(PieceId id) {
    const auto it = indexById.find(id);
    if (it == indexById.end() || it->second >= pieces.size()) return nullptr;
    return &pieces[it->second];
}

SceneEval evaluateScene(const Model& model, const AnimationPose* pose, const PoseOverrides& overrides) {
    SceneEval eval;
    const size_t n = model.pieces.size();
    eval.pieces.resize(n);
    eval.indexById.reserve(n * 2 + 1);

    std::vector<Mat4> localMatrices(n, Mat4(1.0f));
    std::vector<bool> ownVis(n, false);
    for (size_t i = 0; i < n; ++i) {
        const Piece& p = model.pieces[i];
        EvaluatedPiece& ep = eval.pieces[i];
        ep.piece = &p;
        ep.id = p.id;
        ep.transform = effectiveLocalTransform(p, pose, overrides);
        ep.localMatrix = localMatrixFromTransform(ep.transform);
        localMatrices[i] = ep.localMatrix;
        ep.isEmptyMarker = p.marker || p.mesh.vertices.empty() || p.mesh.indices.size() < 3;
        ownVis[i] = ownVisibility(p, pose);
        if (eval.indexById.find(p.id) == eval.indexById.end()) eval.indexById.emplace(p.id, i);
    }

    // Resolve world matrices iteratively (chain walk, memoised) so even deep
    // hierarchies and accidental parent cycles stay safe.
    std::vector<uint8_t> state(n, 0); // 0 = unvisited, 1 = in current chain, 2 = done
    std::vector<Mat4> worlds(n, Mat4(1.0f));
    std::vector<bool> vis(n, false);
    std::vector<size_t> chain;
    chain.reserve(64);

    for (size_t start = 0; start < n; ++start) {
        if (state[start] == 2) continue;
        chain.clear();
        size_t cur = start;
        while (state[cur] != 2 && state[cur] != 1) {
            state[cur] = 1;
            chain.push_back(cur);
            const PieceId parentId = model.pieces[cur].parent;
            if (parentId == kInvalidPiece || parentId == model.pieces[cur].id) break;
            const auto pit = eval.indexById.find(parentId);
            if (pit == eval.indexById.end()) break;
            cur = pit->second;
        }
        // Determine the already-resolved parent (if any) of the chain's top node.
        size_t baseParent = n; // npos
        {
            const size_t top = chain.back();
            const PieceId parentId = model.pieces[top].parent;
            if (parentId != kInvalidPiece && parentId != model.pieces[top].id) {
                const auto pit = eval.indexById.find(parentId);
                if (pit != eval.indexById.end() && state[pit->second] == 2) baseParent = pit->second;
            }
        }
        for (size_t k = chain.size(); k-- > 0;) {
            const size_t idx = chain[k];
            Mat4 parentWorld(1.0f);
            bool parentVisible = true;
            if (k + 1 < chain.size()) {
                parentWorld = worlds[chain[k + 1]];
                parentVisible = vis[chain[k + 1]];
            } else if (baseParent < n) {
                parentWorld = worlds[baseParent];
                parentVisible = vis[baseParent];
            }
            Mat4 w = parentWorld * localMatrices[idx];
            if (!isFiniteMat4(w)) w = Mat4(1.0f);
            worlds[idx] = w;
            vis[idx] = parentVisible && ownVis[idx];
            state[idx] = 2;
        }
    }

    for (size_t i = 0; i < n; ++i) {
        EvaluatedPiece& ep = eval.pieces[i];
        ep.worldMatrix = worlds[i];
        ep.normalMatrix = normalMatrixFor(worlds[i]);
        ep.visible = vis[i];
    }
    return eval;
}

Vec3 evaluatedPiecePivotWorld(const SceneEval& eval, const PoseOverrides& overrides, PieceId piece) {
    const auto overrideIt = overrides.pivotOverrides.find(piece);
    if (overrideIt != overrides.pivotOverrides.end()) return overrideIt->second;
    if (overrides.hasPivot && overrides.pivotPiece == piece) return overrides.pivotWorld;
    if (const EvaluatedPiece* ep = eval.find(piece)) return Vec3(ep->worldMatrix[3]);
    return Vec3(0.0f);
}

Mat4 effectiveWorldMatrix(const Model& model, PieceId id, const AnimationPose* pose, const PoseOverrides& overrides) {
    const SceneEval eval = evaluateScene(model, pose, overrides);
    if (const EvaluatedPiece* ep = eval.find(id)) return ep->worldMatrix;
    return Mat4(1.0f);
}

Mat4 effectiveParentWorldMatrix(const Model& model, PieceId id, const AnimationPose* pose, const PoseOverrides& overrides) {
    const Piece* piece = model.findPiece(id);
    if (!piece || piece->parent == kInvalidPiece) return Mat4(1.0f);
    return effectiveWorldMatrix(model, piece->parent, pose, overrides);
}

std::optional<BoundingBox> evaluatedOwnBounds(const EvaluatedPiece& ep) {
    if (!ep.piece || ep.piece->mesh.vertices.empty()) return std::nullopt;
    BoundingBox b;
    bool any = false;
    const Mat4& m = ep.worldMatrix;
    for (const Vertex& v : ep.piece->mesh.vertices) {
        const Vec3 p = Vec3(m * Vec4(v.position, 1.0f));
        if (!isFiniteVec(p)) continue;
        b.expand(p);
        any = true;
    }
    if (!any) return std::nullopt;
    return b;
}

BoundingBox evaluatedSubtreeBounds(const SceneEval& eval, PieceId root, bool onlyVisible) {
    BoundingBox result;
    std::unordered_set<PieceId> visited;
    std::vector<PieceId> stack{root};
    while (!stack.empty()) {
        const PieceId id = stack.back();
        stack.pop_back();
        if (!visited.insert(id).second) continue;
        const EvaluatedPiece* ep = eval.find(id);
        if (!ep || !ep->piece) continue;
        if (!onlyVisible || ep->visible) {
            if (const auto b = evaluatedOwnBounds(*ep)) result.expand(*b);
        }
        for (const PieceId child : ep->piece->children) stack.push_back(child);
    }
    return result;
}

BoundingBox evaluatedModelBounds(const SceneEval& eval, bool onlyVisible) {
    BoundingBox result;
    for (const EvaluatedPiece& ep : eval.pieces) {
        if (onlyVisible && !ep.visible) continue;
        if (const auto b = evaluatedOwnBounds(ep)) result.expand(*b);
    }
    return result;
}

PickResult pickInScene(const SceneEval& eval, const Camera& camera, float mouseX, float mouseY,
                       int viewportWidth, int viewportHeight, bool pickMarkers) {
    PickResult result;

    // Markers / empty pieces: nearest projected pivot within 10 px.
    if (pickMarkers) {
        float bestDist = 10.0f;
        PieceId bestMarker = kInvalidPiece;
        for (const EvaluatedPiece& ep : eval.pieces) {
            if (!ep.visible || !ep.isEmptyMarker) continue;
            const Vec3 pivot = Vec3(ep.worldMatrix[3]);
            const ScreenPoint sp = camera.project(pivot, viewportWidth, viewportHeight);
            if (!sp.visible) continue;
            const float dx = sp.x - mouseX;
            const float dy = sp.y - mouseY;
            const float dist = std::sqrt(dx * dx + dy * dy);
            if (dist <= bestDist) {
                bestDist = dist;
                bestMarker = ep.id;
            }
        }
        if (bestMarker != kInvalidPiece) {
            result.piece = bestMarker;
            result.hit = true;
            result.isMarker = true;
            return result;
        }
    }

    const Ray ray = camera.rayThroughPixel(mouseX, mouseY, viewportWidth, viewportHeight);
    const glm::dvec3 rayOrigin(ray.origin);
    const glm::dvec3 rayDir(ray.direction);
    float bestT = std::numeric_limits<float>::max();
    PieceId bestPiece = kInvalidPiece;

    for (const EvaluatedPiece& ep : eval.pieces) {
        if (!ep.visible || ep.isEmptyMarker || !ep.piece) continue;
        const Mesh& mesh = ep.piece->mesh;
        if (mesh.vertices.empty() || mesh.indices.size() < 3) continue;
        const Mat4& world = ep.worldMatrix;
        if (!isFiniteMat4(world)) continue;
        const Mat3 linear(world);
        const float det = glm::determinant(linear);
        if (!std::isfinite(det) || std::fabs(det) < 1e-20f) continue;
        const Mat4 inv = glm::inverse(world);
        const glm::dvec3 localOrigin(inv * Vec4(ray.origin, 1.0f));
        const Vec3 localDirF = Mat3(inv) * ray.direction;
        const glm::dvec3 localDir(localDirF);
        if (glm::dot(localDir, localDir) < 1e-30) continue;

        const size_t vertexCount = mesh.vertices.size();
        const size_t indexCount = mesh.indices.size();
        const uint32_t* indices = mesh.indices.data();
        const Vertex* vertices = mesh.vertices.data();
        for (size_t t = 0; t + 2 < indexCount; t += 3) {
            const uint32_t i0 = indices[t];
            const uint32_t i1 = indices[t + 1];
            const uint32_t i2 = indices[t + 2];
            if (i0 >= vertexCount || i1 >= vertexCount || i2 >= vertexCount) continue;
            const glm::dvec3 a(vertices[i0].position);
            const glm::dvec3 b(vertices[i1].position);
            const glm::dvec3 c(vertices[i2].position);
            const glm::dvec3 e1 = b - a;
            const glm::dvec3 e2 = c - a;
            const glm::dvec3 pvec = glm::cross(localDir, e2);
            const double detM = glm::dot(e1, pvec);
            if (std::fabs(detM) < 1e-14) continue; // two-sided: no backface cull
            const double invDet = 1.0 / detM;
            const glm::dvec3 tvec = localOrigin - a;
            const double u = glm::dot(tvec, pvec) * invDet;
            if (u < -1e-7 || u > 1.0 + 1e-7) continue;
            const glm::dvec3 qvec = glm::cross(tvec, e1);
            const double v = glm::dot(localDir, qvec) * invDet;
            if (v < -1e-7 || u + v > 1.0 + 1e-7) continue;
            const double tt = glm::dot(e2, qvec) * invDet;
            if (tt > 1e-6 && tt < static_cast<double>(bestT)) {
                bestT = static_cast<float>(tt);
                bestPiece = ep.id;
            }
        }
    }

    if (bestPiece != kInvalidPiece) {
        result.piece = bestPiece;
        result.hit = true;
        result.isMarker = false;
        result.t = bestT;
    }
    return result;
}

} // namespace rme::renderer
