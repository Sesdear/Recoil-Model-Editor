#include "core/Primitives.h"

#include "core/Geometry.h"
#include "scene/SceneOps.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <exception>
#include <string>
#include <utility>
#include <vector>

namespace rme {

namespace {

constexpr float kMinPrimitiveSize = 1e-4f;
constexpr float kMaxPrimitiveSize = 1e6f;
constexpr int kMinSegments = 3;
constexpr int kMaxSegments = 256;
constexpr int kMinPolygons = 2;
constexpr int kMaxPolygons = 128;

bool isValidPrimitiveType(PrimitiveType type) noexcept {
    switch (type) {
        case PrimitiveType::Cube:
        case PrimitiveType::Sphere:
        case PrimitiveType::Cylinder:
        case PrimitiveType::Cone:
        case PrimitiveType::Plane:
        case PrimitiveType::Capsule:
        case PrimitiveType::Torus:
        case PrimitiveType::Empty:
            return true;
    }
    return false;
}

bool isFiniteVec3(const Vec3& v) noexcept {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

Vec3 normalizedOr(const Vec3& v, const Vec3& fallback) {
    const float len = glm::length(v);
    if (!std::isfinite(len) || len <= 1e-12f) return fallback;
    return v / len;
}

void addVertex(Mesh& mesh, const Vec3& position, const Vec3& normal, float u, float v) {
    Vertex vertex;
    vertex.position = position;
    vertex.normal = normalizedOr(normal, Vec3(0.0f, 1.0f, 0.0f));
    vertex.uv = Vec2(u, v);
    mesh.vertices.push_back(vertex);
}

void addTriangle(Mesh& mesh, uint32_t a, uint32_t b, uint32_t c) {
    mesh.indices.push_back(a);
    mesh.indices.push_back(b);
    mesh.indices.push_back(c);
}

Mesh makeCubeMesh(float size) {
    Mesh mesh;
    mesh.vertices.reserve(24);
    mesh.indices.reserve(36);
    const float half = size * 0.5f;
    const Vec3 xAxis(1.0f, 0.0f, 0.0f);
    const Vec3 yAxis(0.0f, 1.0f, 0.0f);
    const Vec3 zAxis(0.0f, 0.0f, 1.0f);

    struct Face {
        Vec3 normal;
        Vec3 right;
        Vec3 up;
    };
    const Face faces[6] = {
        {xAxis, -zAxis, yAxis},
        {-xAxis, zAxis, yAxis},
        {yAxis, xAxis, -zAxis},
        {-yAxis, xAxis, zAxis},
        {zAxis, xAxis, yAxis},
        {-zAxis, -xAxis, yAxis},
    };

    for (const Face& face : faces) {
        const Vec3 center = face.normal * half;
        const uint32_t base = static_cast<uint32_t>(mesh.vertices.size());
        addVertex(mesh, center - face.right * half - face.up * half, face.normal, 0.0f, 0.0f);
        addVertex(mesh, center + face.right * half - face.up * half, face.normal, 1.0f, 0.0f);
        addVertex(mesh, center + face.right * half + face.up * half, face.normal, 1.0f, 1.0f);
        addVertex(mesh, center - face.right * half + face.up * half, face.normal, 0.0f, 1.0f);
        addTriangle(mesh, base, base + 1, base + 2);
        addTriangle(mesh, base, base + 2, base + 3);
    }
    return mesh;
}

Mesh makePlaneMesh(float size) {
    Mesh mesh;
    mesh.vertices.reserve(4);
    mesh.indices.reserve(6);
    const float half = size * 0.5f;
    const Vec3 normal(0.0f, 1.0f, 0.0f);
    addVertex(mesh, Vec3(-half, 0.0f, half), normal, 0.0f, 0.0f);
    addVertex(mesh, Vec3(half, 0.0f, half), normal, 1.0f, 0.0f);
    addVertex(mesh, Vec3(half, 0.0f, -half), normal, 1.0f, 1.0f);
    addVertex(mesh, Vec3(-half, 0.0f, -half), normal, 0.0f, 1.0f);
    addTriangle(mesh, 0, 1, 2);
    addTriangle(mesh, 0, 2, 3);
    return mesh;
}

Mesh makeSphereMesh(int segments, int polygons, float radius) {
    Mesh mesh;
    const int cols = segments + 1;
    mesh.vertices.reserve(static_cast<size_t>(polygons + 1) * static_cast<size_t>(cols));
    mesh.indices.reserve(static_cast<size_t>(polygons) * static_cast<size_t>(segments) * 6);

    auto indexOf = [cols](int stack, int column) -> uint32_t {
        return static_cast<uint32_t>(stack * cols + column);
    };

    for (int i = 0; i <= polygons; ++i) {
        float sinTheta = 0.0f;
        float cosTheta = 1.0f;
        if (i == polygons) {
            cosTheta = -1.0f;
        } else if (i != 0) {
            const float theta = kPi * static_cast<float>(i) / static_cast<float>(polygons);
            sinTheta = std::sin(theta);
            cosTheta = std::cos(theta);
        }
        const float v = static_cast<float>(i) / static_cast<float>(polygons);
        for (int j = 0; j <= segments; ++j) {
            float cosPhi = 1.0f;
            float sinPhi = 0.0f;
            if (j != segments) {
                const float phi = 2.0f * kPi * static_cast<float>(j) /
                                  static_cast<float>(segments);
                cosPhi = std::cos(phi);
                sinPhi = std::sin(phi);
            }
            const Vec3 normal(sinTheta * cosPhi, cosTheta, sinTheta * sinPhi);
            addVertex(mesh, normal * radius, normal, static_cast<float>(j) /
                                                        static_cast<float>(segments),
                      v);
        }
    }

    for (int i = 0; i < polygons; ++i) {
        for (int j = 0; j < segments; ++j) {
            const uint32_t a = indexOf(i, j);
            const uint32_t b = indexOf(i, j + 1);
            const uint32_t c = indexOf(i + 1, j);
            const uint32_t d = indexOf(i + 1, j + 1);
            if (i != 0) addTriangle(mesh, a, b, c);
            if (i + 1 != polygons) addTriangle(mesh, b, d, c);
        }
    }
    return mesh;
}

Mesh makeCylinderMesh(int segments, int polygons, float radius, float height) {
    Mesh mesh;
    const int cols = segments + 1;
    const int rows = polygons + 1;
    const float half = height * 0.5f;
    mesh.vertices.reserve(static_cast<size_t>(rows) * static_cast<size_t>(cols) +
                          2 * static_cast<size_t>(cols));
    mesh.indices.reserve((static_cast<size_t>(polygons) * static_cast<size_t>(segments) * 6) +
                         2 * static_cast<size_t>(segments) * 3);

    auto indexOf = [cols](int row, int column) -> uint32_t {
        return static_cast<uint32_t>(row * cols + column);
    };

    for (int k = 0; k <= polygons; ++k) {
        const float t = static_cast<float>(k) / static_cast<float>(polygons);
        const float y = -half + height * t;
        for (int j = 0; j <= segments; ++j) {
            float cosPhi = 1.0f;
            float sinPhi = 0.0f;
            if (j != segments) {
                const float phi = 2.0f * kPi * static_cast<float>(j) /
                                  static_cast<float>(segments);
                cosPhi = std::cos(phi);
                sinPhi = std::sin(phi);
            }
            const Vec3 normal(cosPhi, 0.0f, sinPhi);
            addVertex(mesh, Vec3(radius * cosPhi, y, radius * sinPhi), normal,
                      static_cast<float>(j) / static_cast<float>(segments), t);
        }
    }

    for (int k = 0; k < polygons; ++k) {
        for (int j = 0; j < segments; ++j) {
            const uint32_t a = indexOf(k, j);
            const uint32_t b = indexOf(k, j + 1);
            const uint32_t c = indexOf(k + 1, j);
            const uint32_t d = indexOf(k + 1, j + 1);
            addTriangle(mesh, a, c, b);
            addTriangle(mesh, b, c, d);
        }
    }

    auto addCap = [&](float y, const Vec3& normal, bool flip) {
        const uint32_t center = static_cast<uint32_t>(mesh.vertices.size());
        addVertex(mesh, Vec3(0.0f, y, 0.0f), normal, 0.5f, 0.5f);
        for (int j = 0; j <= segments; ++j) {
            float cosPhi = 1.0f;
            float sinPhi = 0.0f;
            if (j != segments) {
                const float phi = 2.0f * kPi * static_cast<float>(j) /
                                  static_cast<float>(segments);
                cosPhi = std::cos(phi);
                sinPhi = std::sin(phi);
            }
            addVertex(mesh, Vec3(radius * cosPhi, y, radius * sinPhi), normal,
                      0.5f + 0.5f * cosPhi, 0.5f + 0.5f * sinPhi);
        }
        for (int j = 0; j < segments; ++j) {
            const uint32_t p0 = center + 1 + static_cast<uint32_t>(j);
            const uint32_t p1 = p0 + 1;
            if (flip) {
                addTriangle(mesh, center, p1, p0);
            } else {
                addTriangle(mesh, center, p0, p1);
            }
        }
    };
    addCap(half, Vec3(0.0f, 1.0f, 0.0f), true);
    addCap(-half, Vec3(0.0f, -1.0f, 0.0f), false);
    return mesh;
}

Mesh makeConeMesh(int segments, int polygons, float radius, float height) {
    Mesh mesh;
    const int cols = segments + 1;
    const int rows = polygons + 1;
    const float half = height * 0.5f;
    mesh.vertices.reserve(static_cast<size_t>(rows) * static_cast<size_t>(cols) +
                          static_cast<size_t>(cols) + 1);
    mesh.indices.reserve(static_cast<size_t>(2 * polygons - 1) *
                             static_cast<size_t>(segments) * 3 +
                         static_cast<size_t>(segments) * 3);

    auto indexOf = [cols](int row, int column) -> uint32_t {
        return static_cast<uint32_t>(row * cols + column);
    };

    for (int k = 0; k <= polygons; ++k) {
        const float t = static_cast<float>(k) / static_cast<float>(polygons);
        const float y = -half + height * t;
        const float ringRadius =
            (k == polygons) ? 0.0f : radius * (1.0f - t);
        for (int j = 0; j <= segments; ++j) {
            float cosPhi = 1.0f;
            float sinPhi = 0.0f;
            if (j != segments) {
                const float phi = 2.0f * kPi * static_cast<float>(j) /
                                  static_cast<float>(segments);
                cosPhi = std::cos(phi);
                sinPhi = std::sin(phi);
            }
            const Vec3 normal(height * cosPhi, radius, height * sinPhi);
            addVertex(mesh, Vec3(ringRadius * cosPhi, y, ringRadius * sinPhi), normal,
                      static_cast<float>(j) / static_cast<float>(segments), t);
        }
    }

    for (int k = 0; k < polygons; ++k) {
        for (int j = 0; j < segments; ++j) {
            const uint32_t a = indexOf(k, j);
            const uint32_t b = indexOf(k, j + 1);
            const uint32_t c = indexOf(k + 1, j);
            const uint32_t d = indexOf(k + 1, j + 1);
            addTriangle(mesh, a, c, b);
            if (k + 1 < polygons) addTriangle(mesh, b, c, d);
        }
    }

    const Vec3 baseNormal(0.0f, -1.0f, 0.0f);
    const uint32_t center = static_cast<uint32_t>(mesh.vertices.size());
    addVertex(mesh, Vec3(0.0f, -half, 0.0f), baseNormal, 0.5f, 0.5f);
    for (int j = 0; j <= segments; ++j) {
        float cosPhi = 1.0f;
        float sinPhi = 0.0f;
        if (j != segments) {
            const float phi =
                2.0f * kPi * static_cast<float>(j) / static_cast<float>(segments);
            cosPhi = std::cos(phi);
            sinPhi = std::sin(phi);
        }
        addVertex(mesh, Vec3(radius * cosPhi, -half, radius * sinPhi), baseNormal,
                  0.5f + 0.5f * cosPhi, 0.5f + 0.5f * sinPhi);
    }
    for (int j = 0; j < segments; ++j) {
        const uint32_t p0 = center + 1 + static_cast<uint32_t>(j);
        const uint32_t p1 = p0 + 1;
        addTriangle(mesh, center, p0, p1);
    }
    return mesh;
}

Mesh makeCapsuleMesh(int segments, int polygons, float totalHeight) {
    Mesh mesh;
    const float radius = 0.35f * totalHeight;
    const float half = totalHeight * 0.5f;
    const float cylinderHalf = half - radius;
    const int cols = segments + 1;
    const int rowCount = 2 * polygons + 2;
    mesh.vertices.reserve(static_cast<size_t>(rowCount) * static_cast<size_t>(cols));
    mesh.indices.reserve(static_cast<size_t>(rowCount - 1) * static_cast<size_t>(segments) * 6);

    auto indexOf = [cols](int row, int column) -> int {
        return row * cols + column;
    };

    auto addRow = [&](float ringRadius, float y, float normalRadial, float normalY) {
        const float v = 0.5f - y / totalHeight;
        for (int j = 0; j <= segments; ++j) {
            float cosPhi = 1.0f;
            float sinPhi = 0.0f;
            if (j != segments) {
                const float phi = 2.0f * kPi * static_cast<float>(j) /
                                  static_cast<float>(segments);
                cosPhi = std::cos(phi);
                sinPhi = std::sin(phi);
            }
            const Vec3 normal(normalRadial * cosPhi, normalY, normalRadial * sinPhi);
            addVertex(mesh, Vec3(ringRadius * cosPhi, y, ringRadius * sinPhi), normal,
                      static_cast<float>(j) / static_cast<float>(segments), v);
        }
    };

    for (int s = 0; s <= polygons; ++s) {
        float sinTheta = 0.0f;
        float cosTheta = 1.0f;
        if (s == polygons) {
            sinTheta = 1.0f;
            cosTheta = 0.0f;
        } else if (s != 0) {
            const float theta =
                (0.5f * kPi) * static_cast<float>(s) / static_cast<float>(polygons);
            sinTheta = std::sin(theta);
            cosTheta = std::cos(theta);
        }
        addRow(radius * sinTheta, cylinderHalf + radius * cosTheta, sinTheta, cosTheta);
    }

    addRow(radius, -cylinderHalf, 1.0f, 0.0f);

    for (int u = 1; u <= polygons; ++u) {
        float cosAlpha = 0.0f;
        float sinAlpha = 1.0f;
        if (u != polygons) {
            const float alpha =
                (0.5f * kPi) * static_cast<float>(u) / static_cast<float>(polygons);
            cosAlpha = std::cos(alpha);
            sinAlpha = std::sin(alpha);
        }
        addRow(radius * cosAlpha, -cylinderHalf - radius * sinAlpha, cosAlpha, -sinAlpha);
    }

    for (int r = 0; r < rowCount - 1; ++r) {
        for (int j = 0; j < segments; ++j) {
            const uint32_t a = static_cast<uint32_t>(indexOf(r, j));
            const uint32_t b = static_cast<uint32_t>(indexOf(r, j + 1));
            const uint32_t c = static_cast<uint32_t>(indexOf(r + 1, j));
            const uint32_t d = static_cast<uint32_t>(indexOf(r + 1, j + 1));
            if (r != 0) addTriangle(mesh, a, b, c);
            if (r + 1 != rowCount - 1) addTriangle(mesh, b, d, c);
        }
    }
    return mesh;
}

Mesh makeTorusMesh(int segments, int polygons, float size) {
    Mesh mesh;
    const float majorRadius = 0.35f * size;
    const float minorRadius = 0.15f * size;
    const int cols = segments + 1;
    const int rows = polygons + 1;
    mesh.vertices.reserve(static_cast<size_t>(rows) * static_cast<size_t>(cols));
    mesh.indices.reserve(static_cast<size_t>(segments) * static_cast<size_t>(polygons) * 6);

    auto indexOf = [cols](int major, int minor) -> uint32_t {
        return static_cast<uint32_t>(minor * cols + major);
    };

    for (int k = 0; k <= polygons; ++k) {
        float cosTheta = 1.0f;
        float sinTheta = 0.0f;
        if (k != polygons) {
            const float theta =
                2.0f * kPi * static_cast<float>(k) / static_cast<float>(polygons);
            cosTheta = std::cos(theta);
            sinTheta = std::sin(theta);
        }
        const float v = static_cast<float>(k) / static_cast<float>(polygons);
        for (int j = 0; j <= segments; ++j) {
            float cosPhi = 1.0f;
            float sinPhi = 0.0f;
            if (j != segments) {
                const float phi = 2.0f * kPi * static_cast<float>(j) /
                                  static_cast<float>(segments);
                cosPhi = std::cos(phi);
                sinPhi = std::sin(phi);
            }
            const float ringRadius = majorRadius + minorRadius * cosTheta;
            const Vec3 position(ringRadius * cosPhi, minorRadius * sinTheta,
                                ringRadius * sinPhi);
            const Vec3 normal(cosTheta * cosPhi, sinTheta, cosTheta * sinPhi);
            addVertex(mesh, position, normal, static_cast<float>(j) /
                                                 static_cast<float>(segments),
                      v);
        }
    }

    for (int k = 0; k < polygons; ++k) {
        for (int j = 0; j < segments; ++j) {
            const uint32_t a = indexOf(j, k);
            const uint32_t b = indexOf(j + 1, k);
            const uint32_t c = indexOf(j, k + 1);
            const uint32_t d = indexOf(j + 1, k + 1);
            addTriangle(mesh, a, c, b);
            addTriangle(mesh, b, c, d);
        }
    }
    return mesh;
}

} // namespace

const char* primitiveTypeName(PrimitiveType type) {
    switch (type) {
        case PrimitiveType::Cube:
            return "cube";
        case PrimitiveType::Sphere:
            return "sphere";
        case PrimitiveType::Cylinder:
            return "cylinder";
        case PrimitiveType::Cone:
            return "cone";
        case PrimitiveType::Plane:
            return "plane";
        case PrimitiveType::Capsule:
            return "capsule";
        case PrimitiveType::Torus:
            return "torus";
        case PrimitiveType::Empty:
            return "empty";
    }
    return "empty";
}

const char* primitiveDisplayName(PrimitiveType type) {
    switch (type) {
        case PrimitiveType::Cube:
            return "Cube";
        case PrimitiveType::Sphere:
            return "Sphere";
        case PrimitiveType::Cylinder:
            return "Cylinder";
        case PrimitiveType::Cone:
            return "Cone";
        case PrimitiveType::Plane:
            return "Plane";
        case PrimitiveType::Capsule:
            return "Capsule";
        case PrimitiveType::Torus:
            return "Torus";
        case PrimitiveType::Empty:
            return "Empty";
    }
    return "Empty";
}

bool primitiveTypeFromName(const std::string& name, PrimitiveType* out) {
    if (name == "cube") {
        if (out) *out = PrimitiveType::Cube;
    } else if (name == "sphere") {
        if (out) *out = PrimitiveType::Sphere;
    } else if (name == "cylinder") {
        if (out) *out = PrimitiveType::Cylinder;
    } else if (name == "cone") {
        if (out) *out = PrimitiveType::Cone;
    } else if (name == "plane") {
        if (out) *out = PrimitiveType::Plane;
    } else if (name == "capsule") {
        if (out) *out = PrimitiveType::Capsule;
    } else if (name == "torus") {
        if (out) *out = PrimitiveType::Torus;
    } else if (name == "empty") {
        if (out) *out = PrimitiveType::Empty;
    } else {
        return false;
    }
    return true;
}

bool primitiveIsRounded(PrimitiveType type) {
    switch (type) {
        case PrimitiveType::Sphere:
        case PrimitiveType::Cylinder:
        case PrimitiveType::Cone:
        case PrimitiveType::Capsule:
        case PrimitiveType::Torus:
            return true;
        case PrimitiveType::Cube:
        case PrimitiveType::Plane:
        case PrimitiveType::Empty:
            return false;
    }
    return false;
}

PrimitiveParams sanitizePrimitiveParams(PrimitiveType type, const PrimitiveParams& params) {
    PrimitiveParams out = params;
    if (!std::isfinite(out.size) || out.size <= 0.0f) out.size = 1.0f;
    out.size = std::clamp(out.size, kMinPrimitiveSize, kMaxPrimitiveSize);
    if (primitiveIsRounded(type)) {
        out.segments = std::clamp(params.segments, kMinSegments, kMaxSegments);
        out.polygons = std::clamp(params.polygons, kMinPolygons, kMaxPolygons);
    } else {
        out.segments = std::clamp(params.segments, 1, kMaxSegments);
        out.polygons = std::clamp(params.polygons, 1, kMaxPolygons);
    }
    out.helper = params.helper;
    return out;
}

Mesh makePrimitiveMesh(PrimitiveType type, const PrimitiveParams& params, std::string* error) {
    if (error) error->clear();
    if (!isValidPrimitiveType(type)) {
        if (error) *error = "Unknown primitive type";
        return Mesh{};
    }
    const PrimitiveParams clean = sanitizePrimitiveParams(type, params);
    const float size = clean.size;
    try {
        Mesh mesh;
        switch (type) {
            case PrimitiveType::Cube:
                mesh = makeCubeMesh(size);
                break;
            case PrimitiveType::Plane:
                mesh = makePlaneMesh(size);
                break;
            case PrimitiveType::Sphere:
                mesh = makeSphereMesh(clean.segments, clean.polygons, size * 0.5f);
                break;
            case PrimitiveType::Cylinder:
                mesh = makeCylinderMesh(clean.segments, clean.polygons, size * 0.5f, size);
                break;
            case PrimitiveType::Cone:
                mesh = makeConeMesh(clean.segments, clean.polygons, size * 0.5f, size);
                break;
            case PrimitiveType::Capsule:
                mesh = makeCapsuleMesh(clean.segments, clean.polygons, size);
                break;
            case PrimitiveType::Torus:
                mesh = makeTorusMesh(clean.segments, clean.polygons, size);
                break;
            case PrimitiveType::Empty:
                return Mesh{};
        }
        // Keep the generated geometry centered on its local pivot/bounds even
        // for low odd segment counts where the polygon AABB would be offset.
        if (!mesh.vertices.empty()) {
            const BoundingBox bounds = localBounds(mesh);
            if (bounds.valid) {
                const Vec3 center = bounds.center();
                if (std::fabs(center.x) > 1e-9f || std::fabs(center.y) > 1e-9f ||
                    std::fabs(center.z) > 1e-9f) {
                    for (Vertex& v : mesh.vertices) v.position -= center;
                }
            }
        }
        return mesh;
    } catch (const std::exception& e) {
        if (error) *error = std::string("Failed to generate primitive mesh: ") + e.what();
        return Mesh{};
    } catch (...) {
        if (error) *error = "Failed to generate primitive mesh";
        return Mesh{};
    }
    if (error) *error = "Unknown primitive type";
    return Mesh{};
}

Result<PieceId> addPrimitive(Model& model, PrimitiveType type, const PrimitiveParams& params,
                             PieceId parent, const std::string& name) {
    try {
        if (!isValidPrimitiveType(type)) {
            return fail<PieceId>("Unknown primitive type");
        }

        PieceId resolvedParent = parent;
        if (resolvedParent == kInvalidPiece) {
            resolvedParent = kRootPieceId;
        } else {
            const Piece* requestedParent = model.findPiece(resolvedParent);
            if (!requestedParent) {
                resolvedParent = kRootPieceId;
            } else if (requestedParent->locked) {
                return fail<PieceId>("Parent piece is locked");
            }
        }
        const Piece* actualParent = model.findPiece(resolvedParent);
        if (!actualParent) return fail<PieceId>("Parent piece not found");
        if (actualParent->locked) return fail<PieceId>("Parent piece is locked");

        const PrimitiveParams clean = sanitizePrimitiveParams(type, params);
        std::string meshError;
        const Mesh mesh = makePrimitiveMesh(type, clean, &meshError);
        if (!meshError.empty()) return fail<PieceId>(meshError);
        if (type != PrimitiveType::Empty && mesh.empty()) {
            return fail<PieceId>("Primitive mesh is empty");
        }

        const std::string baseName =
            name.empty() ? std::string(primitiveDisplayName(type)) : name;
        const std::string finalName = uniquePieceName(model, baseName, kInvalidPiece);

        Result<PieceId> added;
        if (type == PrimitiveType::Empty) {
            added = addMarker(model, resolvedParent, finalName);
        } else {
            added = addPiece(model, resolvedParent, finalName, mesh, Transform{});
        }
        if (!added) return added;
        const PieceId id = *added;

        if (model.materials.empty()) {
            Material material;
            material.name = "default";
            model.materials.push_back(std::move(material));
        }
        Piece* piece = model.findPiece(id);
        if (!piece) return fail<PieceId>("Added primitive piece not found");

        piece->material = 0;
        piece->restOriginLocal = Vec3(0.0f);
        piece->primitiveType = primitiveTypeName(type);
        piece->primitiveSegments = clean.segments;
        piece->primitivePolygons = clean.polygons;
        piece->marker = (type == PrimitiveType::Empty);
        piece->excludedFromExport = clean.helper;
        piece->editorColor = Vec3(0.72f, 0.74f, 0.78f);
        piece->editorOpacity = 1.0f;
        piece->editorWireframe = false;
        if (type == PrimitiveType::Empty) piece->mesh.clear();
        return Result<PieceId>::success(id);
    } catch (const std::exception& e) {
        return fail<PieceId>(std::string("Failed to add primitive: ") + e.what());
    } catch (...) {
        return fail<PieceId>("Failed to add primitive");
    }
}

bool regeneratePrimitiveMesh(Model& model, PieceId id, const PrimitiveParams& params) {
    try {
        Piece* piece = model.findPiece(id);
        if (!piece || piece->locked || piece->marker) return false;
        PrimitiveType type = PrimitiveType::Cube;
        if (!primitiveTypeFromName(piece->primitiveType, &type) ||
            type == PrimitiveType::Empty) {
            return false;
        }

        const PrimitiveParams clean = sanitizePrimitiveParams(type, params);
        std::string meshError;
        Mesh mesh = makePrimitiveMesh(type, clean, &meshError);
        if (!meshError.empty() || mesh.empty()) return false;

        Vec3 center(0.0f);
        const BoundingBox oldBounds = localBounds(piece->mesh);
        if (oldBounds.valid) {
            const Vec3 candidate = oldBounds.center();
            if (isFiniteVec3(candidate)) center = candidate;
        }
        if (center.x != 0.0f || center.y != 0.0f || center.z != 0.0f) {
            for (Vertex& vertex : mesh.vertices) vertex.position += center;
        }

        piece->mesh = std::move(mesh);
        piece->primitiveSegments = clean.segments;
        piece->primitivePolygons = clean.polygons;
        piece->excludedFromExport = clean.helper;
        return true;
    } catch (...) {
        return false;
    }
}

PrimitiveParams primitiveParamsForPiece(const Piece& piece) {
    PrimitiveParams params;
    PrimitiveType type = PrimitiveType::Cube;
    if (primitiveTypeFromName(piece.primitiveType, &type)) {
        params.segments = piece.primitiveSegments;
        params.polygons = piece.primitivePolygons;
        if (primitiveIsRounded(type)) {
            if (params.segments <= 0) params.segments = PrimitiveParams{}.segments;
            if (params.polygons <= 0) params.polygons = PrimitiveParams{}.polygons;
        }
    } else {
        params.segments = PrimitiveParams{}.segments;
        params.polygons = PrimitiveParams{}.polygons;
    }

    const BoundingBox bounds = localBounds(piece.mesh);
    if (bounds.valid) {
        const Vec3 extents = bounds.size();
        const float maxDimension =
            std::max(extents.x, std::max(extents.y, extents.z));
        if (std::isfinite(maxDimension) && maxDimension > 0.0f) {
            params.size = maxDimension;
        }
    }
    params.helper = piece.excludedFromExport;
    return params;
}

PieceId defaultPrimitiveParent(const Model& model, PieceId activePiece) {
    if (activePiece != kInvalidPiece) {
        const Piece* active = model.findPiece(activePiece);
        if (active && !active->locked) return activePiece;
    }
    return kRootPieceId;
}

} // namespace rme
