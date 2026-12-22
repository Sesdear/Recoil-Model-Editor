#include "core/Geometry.h"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <sstream>
#include <unordered_set>

namespace rme {

Mat4 localMatrix(const Piece& piece) {
    return transformMatrix(piece.transform);
}

Mat4 worldMatrix(const Model& model, PieceId id) {
    const Piece* piece = model.findPiece(id);
    if (!piece) return Mat4(1.0f);
    Mat4 result(1.0f);
    std::unordered_set<PieceId> visited;
    const Piece* current = piece;
    // Walk up to the root collecting parents, then multiply top-down to keep
    // floating point order natural and guard against accidental cycles.
    std::vector<const Piece*> chain;
    while (current && visited.insert(current->id).second) {
        chain.push_back(current);
        if (current->parent == kInvalidPiece) break;
        current = model.findPiece(current->parent);
    }
    for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
        result = result * localMatrix(**it);
    }
    return result;
}

Vec3 worldPivot(const Model& model, PieceId id) {
    return Vec3(worldMatrix(model, id)[3]);
}

Mat4 parentWorldMatrix(const Model& model, PieceId id) {
    const Piece* piece = model.findPiece(id);
    if (!piece || piece->parent == kInvalidPiece) return Mat4(1.0f);
    return worldMatrix(model, piece->parent);
}

std::vector<PieceId> preorderPieces(const Model& model) {
    std::vector<PieceId> order;
    if (!model.findPiece(kRootPieceId)) return order;
    std::unordered_set<PieceId> visited;
    std::vector<PieceId> stack{kRootPieceId};
    while (!stack.empty()) {
        const PieceId id = stack.back();
        stack.pop_back();
        if (!visited.insert(id).second) continue;
        order.push_back(id);
        const Piece* piece = model.findPiece(id);
        if (!piece) continue;
        for (auto it = piece->children.rbegin(); it != piece->children.rend(); ++it) {
            stack.push_back(*it);
        }
    }
    return order;
}

uint32_t pieceLuaIndex(const Model& model, PieceId id) {
    const auto order = preorderPieces(model);
    for (size_t i = 0; i < order.size(); ++i) {
        if (order[i] == id) return static_cast<uint32_t>(i + 1);
    }
    return 0;
}

BoundingBox localBounds(const Mesh& mesh) {
    BoundingBox b;
    for (const auto& v : mesh.vertices) b.expand(v.position);
    return b;
}

std::optional<BoundingBox> pieceWorldBounds(const Model& model, PieceId id) {
    const Piece* piece = model.findPiece(id);
    if (!piece || piece->mesh.vertices.empty()) return std::nullopt;
    const Mat4 m = worldMatrix(model, id);
    BoundingBox b;
    for (const auto& v : piece->mesh.vertices) {
        b.expand(Vec3(m * Vec4(v.position, 1.0f)));
    }
    return b;
}

BoundingBox subtreeWorldBounds(const Model& model, PieceId id) {
    BoundingBox result;
    std::unordered_set<PieceId> visited;
    std::vector<PieceId> stack{id};
    while (!stack.empty()) {
        const PieceId cur = stack.back();
        stack.pop_back();
        if (!visited.insert(cur).second) continue;
        if (auto b = pieceWorldBounds(model, cur)) result.expand(*b);
        if (const Piece* p = model.findPiece(cur)) {
            for (PieceId c : p->children) stack.push_back(c);
        }
    }
    return result;
}

BoundingBox modelBounds(const Model& model, bool includeHidden) {
    BoundingBox result;
    for (const auto& p : model.pieces) {
        if (!includeHidden && !p.visible) continue;
        if (p.mesh.vertices.empty()) continue;
        if (auto b = pieceWorldBounds(model, p.id)) result.expand(*b);
    }
    return result;
}

BoundingBox effectiveBounds(const Model& model) {
    if (model.s3o.manualBounds && model.s3o.boundsOverride.valid) {
        return model.s3o.boundsOverride;
    }
    return modelBounds(model, true);
}

void recomputeNormals(Mesh& mesh) {
    for (auto& v : mesh.vertices) v.normal = Vec3(0.0f);
    const size_t triCount = mesh.indices.size() / 3;
    bool anyNormal = false;
    for (size_t t = 0; t < triCount; ++t) {
        const uint32_t i0 = mesh.indices[t * 3 + 0];
        const uint32_t i1 = mesh.indices[t * 3 + 1];
        const uint32_t i2 = mesh.indices[t * 3 + 2];
        if (i0 >= mesh.vertices.size() || i1 >= mesh.vertices.size() || i2 >= mesh.vertices.size()) continue;
        const Vec3& a = mesh.vertices[i0].position;
        const Vec3& b = mesh.vertices[i1].position;
        const Vec3& c = mesh.vertices[i2].position;
        const Vec3 n = glm::cross(b - a, c - a); // area-weighted (twice area)
        if (!isFinite(n) || glm::dot(n, n) < 1e-20f) continue;
        mesh.vertices[i0].normal += n;
        mesh.vertices[i1].normal += n;
        mesh.vertices[i2].normal += n;
        anyNormal = true;
    }
    for (auto& v : mesh.vertices) {
        const float len = glm::length(v.normal);
        if (anyNormal && len > 1e-12f) {
            v.normal /= len;
        } else if (len < 1e-12f) {
            v.normal = Vec3(0.0f, 1.0f, 0.0f);
        }
    }
}

void recomputeNormals(Model& model) {
    for (auto& p : model.pieces) recomputeNormals(p.mesh);
}

void recomputePieceNormals(Model& model, PieceId id) {
    if (Piece* p = model.findPiece(id)) recomputeNormals(p->mesh);
}

S3OProperties computeAutoS3O(const Model& model) {
    S3OProperties props;
    /* manual bounds intentionally not used here: geometry defines header fit */
    // Helper geometry marked excludedFromExport must not affect the exported
    // S3O header bounds; fall back to all geometry when nothing is exportable.
    BoundingBox b;
    bool hasIncludedPiece = false;
    for (const Piece& p : model.pieces) {
        if (p.excludedFromExport) continue;
        hasIncludedPiece = true;
        if (p.mesh.vertices.empty()) continue;
        if (auto pb = pieceWorldBounds(model, p.id)) b.expand(*pb);
    }
    if (!hasIncludedPiece) b = modelBounds(model, true);
    if (!b.valid) {
        props.mid = Vec3(0.0f);
        props.radius = 0.0f;
        props.height = 0.0f;
        props.autoFit = true;
        return props;
    }
    props.mid = b.center();
    props.radius = b.radiusFrom(props.mid);
    props.height = b.size().y;
    props.autoFit = true;
    return props;
}

void applyAutoS3O(Model& model) {
    const S3OProperties fit = computeAutoS3O(model);
    model.s3o.radius = fit.radius;
    model.s3o.height = fit.height;
    model.s3o.mid = fit.mid;
    model.s3o.autoFit = true;
}

ModelStats computeStats(const Model& model) {
    ModelStats s;
    s.pieces = model.pieces.size();
    s.materials = model.materials.size();
    s.textures = model.textures.size();
    s.animations = model.animations.size();
    for (const auto& p : model.pieces) {
        if (p.mesh.vertices.empty()) {
            ++s.markerPieces;
        } else {
            ++s.meshPieces;
        }
        if (!p.visible) ++s.hiddenPieces;
        s.vertices += p.mesh.vertices.size();
        s.triangles += p.mesh.triangleCount();
    }
    for (const auto& a : model.animations) {
        for (const auto& t : a.tracks) s.keyframes += t.keyframes.size();
    }

    // Dense S3O layout estimate: header, texture strings, piece headers,
    // names, child tables, vertices and triangle indices.
    size_t s3o = 52;
    s3o += model.texture1.size() + 1;
    s3o += model.texture2.size() + 1;
    for (const auto& p : model.pieces) {
        s3o += 52;
        s3o += p.name.size() + 1;
        s3o += p.children.size() * 4;
        s3o += p.mesh.vertices.size() * 32;
        s3o += p.mesh.indices.size() * 4;
    }
    s.estimatedS3OBytes = s3o;

    size_t mem = sizeof(Model);
    mem += model.pieces.capacity() * sizeof(Piece);
    for (const auto& p : model.pieces) {
        mem += p.name.capacity();
        mem += p.children.capacity() * sizeof(PieceId);
        mem += p.mesh.vertices.capacity() * sizeof(Vertex);
        mem += p.mesh.indices.capacity() * sizeof(uint32_t);
    }
    for (const auto& t : model.textures) mem += t.data.capacity() + t.name.capacity() + t.originalPath.capacity();
    for (const auto& m : model.materials) mem += sizeof(Material) + m.name.capacity();
    for (const auto& a : model.animations) {
        mem += sizeof(Animation) + a.name.capacity();
        for (const auto& tr : a.tracks) mem += sizeof(AnimationTrack) + tr.keyframes.capacity() * sizeof(Keyframe);
    }
    s.estimatedMemoryBytes = mem;
    return s;
}

std::string formatByteSize(size_t bytes) {
    static const char* units[] = {"B", "KiB", "MiB", "GiB"};
    double value = static_cast<double>(bytes);
    int unit = 0;
    while (value >= 1024.0 && unit < 3) {
        value /= 1024.0;
        ++unit;
    }
    std::ostringstream os;
    os << std::fixed << std::setprecision(unit == 0 ? 0 : 1) << value << ' ' << units[unit];
    return os.str();
}

} // namespace rme
