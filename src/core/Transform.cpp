#include "core/Transform.h"

#include <cmath>
#include <limits>

namespace rme {

Mat4 transformMatrix(const Transform& t) {
    const Mat4 p = glm::translate(Mat4(1.0f), t.position);
    const Mat4 r = glm::mat4_cast(glm::normalize(t.rotation));
    const Mat4 s = glm::scale(Mat4(1.0f), t.scale);
    return p * r * s;
}

bool isFinite(const Vec3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

bool isFinite(const Quat& q) {
    return std::isfinite(q.w) && std::isfinite(q.x) && std::isfinite(q.y) && std::isfinite(q.z);
}

bool isFinite(const Transform& t) {
    return isFinite(t.position) && isFinite(t.rotation) && isFinite(t.scale);
}

bool isIdentityRotation(const Quat& q, float epsilon) {
    const float len = glm::length(q);
    if (len < 1e-8f) return false;
    const Quat n = q / len;
    return std::fabs(std::fabs(n.w) - 1.0f) <= epsilon;
}

bool isIdentityScale(const Vec3& s, float epsilon) {
    return std::fabs(s.x - 1.0f) <= epsilon && std::fabs(s.y - 1.0f) <= epsilon &&
           std::fabs(s.z - 1.0f) <= epsilon;
}

Quat fromEulerDegrees(const Vec3& degrees) {
    return glm::normalize(glm::quat(glm::radians(degrees)));
}

Vec3 toEulerDegrees(const Quat& q) {
    if (glm::length(q) < 1e-8f) return Vec3(0.0f);
    const Vec3 e = glm::eulerAngles(glm::normalize(q));
    return glm::degrees(e);
}

bool decomposeTransform(const Mat4& m, Transform& out) {
    out.position = Vec3(m[3]);
    Vec3 c0(m[0]);
    Vec3 c1(m[1]);
    Vec3 c2(m[2]);
    Vec3 scale(glm::length(c0), glm::length(c1), glm::length(c2));
    if (!isFinite(out.position) || !isFinite(scale)) return false;

    const float det = glm::determinant(Mat3(m));
    if (std::fabs(det) < 1e-12f) {
        out.rotation = Quat(1.0f, 0.0f, 0.0f, 0.0f);
        out.scale = Vec3(1.0f);
        return false;
    }
    if (det < 0.0f) scale.x = -scale.x;
    if (scale.x == 0.0f || scale.y == 0.0f || scale.z == 0.0f) return false;

    Mat3 rot(1.0f);
    rot[0] = c0 / scale.x;
    rot[1] = c1 / scale.y;
    rot[2] = c2 / scale.z;
    Quat q = glm::normalize(glm::quat_cast(rot));
    // Normalize -0 and tiny noise for nicer UI values.
    out.rotation = q;
    out.scale = scale;
    return true;
}

} // namespace rme
