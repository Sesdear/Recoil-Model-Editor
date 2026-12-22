#pragma once

#include "core/Types.h"
#include <string>

namespace rme {

/// Editor transform of a piece relative to its parent.
/// Position is the piece origin (pivot) in parent space. Rotation and scale
/// are editor-side transforms: S3O stores only the translation, therefore
/// rotation/scale are baked into geometry on export.
struct Transform {
    Vec3 position{0.0f, 0.0f, 0.0f};
    Quat rotation{1.0f, 0.0f, 0.0f, 0.0f}; // w, x, y, z
    Vec3 scale{1.0f, 1.0f, 1.0f};
};

Mat4 transformMatrix(const Transform& t);
Vec3 toEulerDegrees(const Quat& q);
Quat fromEulerDegrees(const Vec3& degrees);
bool isFinite(const Transform& t);
bool isFinite(const Vec3& v);
bool isFinite(const Quat& q);
bool isIdentityRotation(const Quat& q, float epsilon = 1e-5f);
bool isIdentityScale(const Vec3& s, float epsilon = 1e-5f);

/// Decompose an affine matrix into TRS. Returns false for singular matrices
/// or matrices with shear (the closest rotation/scale is returned anyway).
bool decomposeTransform(const Mat4& m, Transform& out);

} // namespace rme
