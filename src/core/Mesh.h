#pragma once

#include "core/Types.h"
#include <cstdint>
#include <limits>
#include <vector>

namespace rme {

struct Vertex {
    Vec3 position{0.0f, 0.0f, 0.0f};
    Vec3 normal{0.0f, 1.0f, 0.0f};
    Vec2 uv{0.0f, 0.0f};
};

struct Mesh {
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices; // triangle list

    bool empty() const noexcept { return vertices.empty() || indices.empty(); }
    size_t triangleCount() const noexcept { return indices.size() / 3; }
    void clear() { vertices.clear(); indices.clear(); }
};

struct BoundingBox {
    Vec3 min{std::numeric_limits<float>::max()};
    Vec3 max{std::numeric_limits<float>::lowest()};
    bool valid = false;

    void expand(const Vec3& p);
    void expand(const BoundingBox& b);
    Vec3 center() const { return valid ? (min + max) * 0.5f : Vec3(0.0f); }
    Vec3 size() const { return valid ? (max - min) : Vec3(0.0f); }
    bool contains(const Vec3& p) const;
    float radiusFrom(const Vec3& origin) const;
};

} // namespace rme
