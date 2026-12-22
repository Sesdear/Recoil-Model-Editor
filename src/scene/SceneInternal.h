#pragma once

#include "core/Geometry.h"
#include "core/Mesh.h"
#include "core/Model.h"
#include "core/Transform.h"

#include <cmath>
#include <cstdint>

namespace rme::detail {

inline bool isFiniteMat4(const Mat4& m) {
    for (int c = 0; c < 4; ++c) {
        for (int r = 0; r < 4; ++r) {
            if (!std::isfinite(m[c][r])) return false;
        }
    }
    return true;
}

inline bool isFiniteMat3(const Mat3& m) {
    for (int c = 0; c < 3; ++c) {
        for (int r = 0; r < 3; ++r) {
            if (!std::isfinite(m[c][r])) return false;
        }
    }
    return true;
}

inline bool safeInverse3(const Mat3& m, Mat3& out) {
    if (!isFiniteMat3(m)) return false;
    const float det = glm::determinant(m);
    if (!std::isfinite(det) || std::fabs(det) < 1e-12f) return false;
    out = glm::inverse(m);
    return isFiniteMat3(out);
}

inline bool safeInverse4(const Mat4& m, Mat4& out) {
    if (!isFiniteMat4(m)) return false;
    const float det = glm::determinant(m);
    if (!std::isfinite(det) || std::fabs(det) < 1e-12f) return false;
    out = glm::inverse(m);
    return isFiniteMat4(out);
}

/// Validates a transform (finite values, non-zero scale, non-zero rotation
/// quaternion) and normalizes its rotation quaternion in place.
inline bool normalizeTransform(Transform& t) {
    if (!isFinite(t)) return false;
    if (t.scale.x == 0.0f || t.scale.y == 0.0f || t.scale.z == 0.0f) return false;
    const float len = glm::length(t.rotation);
    if (!std::isfinite(len) || len < 1e-8f) return false;
    t.rotation /= len;
    return true;
}

/// Decomposes an affine matrix into TRS, rejecting singular matrices and
/// matrices containing shear (whose columns are not mutually orthogonal).
inline bool decomposeStrict(const Mat4& m, Transform& out) {
    if (!isFiniteMat4(m)) return false;
    const Vec3 c0(m[0]);
    const Vec3 c1(m[1]);
    const Vec3 c2(m[2]);
    const float l0 = glm::length(c0);
    const float l1 = glm::length(c1);
    const float l2 = glm::length(c2);
    if (!std::isfinite(l0) || !std::isfinite(l1) || !std::isfinite(l2)) return false;
    if (l0 < 1e-8f || l1 < 1e-8f || l2 < 1e-8f) return false;
    const float det = glm::determinant(Mat3(m));
    if (!std::isfinite(det) || std::fabs(det) < 1e-12f) return false;
    const Vec3 n0 = c0 / l0;
    const Vec3 n1 = c1 / l1;
    const Vec3 n2 = c2 / l2;
    constexpr float kShearTolerance = 1e-4f;
    if (std::fabs(glm::dot(n0, n1)) > kShearTolerance ||
        std::fabs(glm::dot(n0, n2)) > kShearTolerance ||
        std::fabs(glm::dot(n1, n2)) > kShearTolerance) {
        return false;
    }
    if (!decomposeTransform(m, out)) return false;
    return normalizeTransform(out);
}

/// Checks mesh data used by editing operations: full triangles, in-range
/// indices and finite vertex attributes.
inline bool isValidMesh(const Mesh& mesh) {
    if (mesh.indices.size() % 3 != 0) return false;
    for (const Vertex& v : mesh.vertices) {
        if (!isFinite(v.position) || !isFinite(v.normal)) return false;
        if (!std::isfinite(v.uv.x) || !std::isfinite(v.uv.y)) return false;
    }
    for (uint32_t idx : mesh.indices) {
        if (idx >= mesh.vertices.size()) return false;
    }
    return true;
}

} // namespace rme::detail
