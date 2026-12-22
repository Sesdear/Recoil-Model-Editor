#include "core/Mesh.h"

#include <algorithm>

namespace rme {

void BoundingBox::expand(const Vec3& p) {
    if (!valid) {
        min = max = p;
        valid = true;
        return;
    }
    min = glm::min(min, p);
    max = glm::max(max, p);
}

void BoundingBox::expand(const BoundingBox& b) {
    if (!b.valid) return;
    expand(b.min);
    expand(b.max);
}

bool BoundingBox::contains(const Vec3& p) const {
    return valid && p.x >= min.x && p.y >= min.y && p.z >= min.z && p.x <= max.x &&
           p.y <= max.y && p.z <= max.z;
}

float BoundingBox::radiusFrom(const Vec3& origin) const {
    if (!valid) return 0.0f;
    float r2 = 0.0f;
    for (int i = 0; i < 8; ++i) {
        const Vec3 c((i & 1) ? max.x : min.x, (i & 2) ? max.y : min.y, (i & 4) ? max.z : min.z);
        const Vec3 d = c - origin;
        r2 = std::max(r2, glm::dot(d, d));
    }
    return std::sqrt(r2);
}

} // namespace rme
