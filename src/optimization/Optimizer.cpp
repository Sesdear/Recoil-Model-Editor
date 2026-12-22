#include "optimization/Optimizer.h"

#include "core/Geometry.h"
#include "core/Transform.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <exception>
#include <limits>
#include <new>
#include <queue>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace rme {
namespace {

constexpr uint32_t kInvalidIndex = std::numeric_limits<uint32_t>::max();

// Welding tolerances (component-wise absolute differences).
constexpr double kWeldPositionEps = 1e-5;
constexpr double kWeldNormalEps = 1e-5;
constexpr double kWeldUvEps = 1e-5;

constexpr size_t kPostTransformCacheSize = 32;

// ---------------------------------------------------------------------------
// Small math / predicate helpers
// ---------------------------------------------------------------------------

bool isFiniteVertex(const Vertex& v) {
    return isFinite(v.position) && isFinite(v.normal) &&
           std::isfinite(v.uv.x) && std::isfinite(v.uv.y);
}

bool vec3Equal(const Vec3& a, const Vec3& b) {
    return a.x == b.x && a.y == b.y && a.z == b.z;
}

/// True for zero-area / collinear / non-finite triangles. The test is
/// scale-aware: besides an absolute epsilon, the cross-product length is
/// compared against the squared longest edge (sine of the corner angle).
bool isDegenerateTriangle(const Vec3& a, const Vec3& b, const Vec3& c) {
    if (!isFinite(a) || !isFinite(b) || !isFinite(c)) return true;
    const glm::dvec3 pa(a.x, a.y, a.z);
    const glm::dvec3 pb(b.x, b.y, b.z);
    const glm::dvec3 pc(c.x, c.y, c.z);
    const glm::dvec3 e1 = pb - pa;
    const glm::dvec3 e2 = pc - pa;
    const glm::dvec3 e3 = pc - pb;
    const glm::dvec3 n = glm::cross(e1, e2);
    const double len2 = glm::dot(n, n);
    if (!std::isfinite(len2) || len2 <= 1e-20) return true;
    const double maxEdge2 =
        std::max({glm::dot(e1, e1), glm::dot(e2, e2), glm::dot(e3, e3)});
    if (!std::isfinite(maxEdge2) || maxEdge2 <= 0.0) return true;
    const double crossLen = std::sqrt(len2);
    if (crossLen <= 1e-7 * maxEdge2) return true;
    return false;
}

// ---------------------------------------------------------------------------
// Vertex welding
// ---------------------------------------------------------------------------

int64_t quantizeCell(double value, double eps) {
    const double scaled = std::floor(value / eps);
    constexpr double kLimit = 4.0e18;
    if (!std::isfinite(scaled)) return 0;
    if (scaled >= kLimit) return static_cast<int64_t>(kLimit);
    if (scaled <= -kLimit) return static_cast<int64_t>(-kLimit);
    return static_cast<int64_t>(scaled);
}

struct CellKey {
    int64_t x = 0;
    int64_t y = 0;
    int64_t z = 0;
    bool operator==(const CellKey& other) const noexcept {
        return x == other.x && y == other.y && z == other.z;
    }
};

struct CellKeyHash {
    size_t operator()(const CellKey& key) const noexcept {
        uint64_t h = 0x243f6a8885a308d3ULL;
        const int64_t values[3] = {key.x, key.y, key.z};
        for (int64_t value : values) {
            uint64_t x = static_cast<uint64_t>(value) + 0x9e3779b97f4a7c15ULL;
            x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
            x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
            x ^= x >> 31;
            h ^= x + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
        }
        return static_cast<size_t>(h);
    }
};

bool withinTolerance(double a, double b, double eps) {
    return std::fabs(a - b) <= eps;
}

bool verticesMatchForWeld(const Vertex& a, const Vertex& b) {
    return withinTolerance(static_cast<double>(a.position.x), static_cast<double>(b.position.x),
                           kWeldPositionEps) &&
           withinTolerance(static_cast<double>(a.position.y), static_cast<double>(b.position.y),
                           kWeldPositionEps) &&
           withinTolerance(static_cast<double>(a.position.z), static_cast<double>(b.position.z),
                           kWeldPositionEps) &&
           withinTolerance(static_cast<double>(a.normal.x), static_cast<double>(b.normal.x),
                           kWeldNormalEps) &&
           withinTolerance(static_cast<double>(a.normal.y), static_cast<double>(b.normal.y),
                           kWeldNormalEps) &&
           withinTolerance(static_cast<double>(a.normal.z), static_cast<double>(b.normal.z),
                           kWeldNormalEps) &&
           withinTolerance(static_cast<double>(a.uv.x), static_cast<double>(b.uv.x), kWeldUvEps) &&
           withinTolerance(static_cast<double>(a.uv.y), static_cast<double>(b.uv.y), kWeldUvEps);
}

// ---------------------------------------------------------------------------
// Post-transform vertex cache triangle ordering
// ---------------------------------------------------------------------------

/// Deterministic FIFO post-transform vertex cache heuristic. Triangles that
/// reuse vertices already in the cache are emitted first; ties keep the
/// original triangle order.
void reorderTrianglesForCache(std::vector<std::array<uint32_t, 3>>& tris,
                              size_t vertexCount) {
    const uint32_t triCount = static_cast<uint32_t>(
        std::min<size_t>(tris.size(), std::numeric_limits<uint32_t>::max()));
    if (triCount < 2 || vertexCount == 0 || vertexCount > kInvalidIndex) return;
    if (tris.size() > triCount) return; // unrealistically huge; leave untouched

    std::vector<std::vector<uint32_t>> adjacency(vertexCount);
    for (uint32_t t = 0; t < triCount; ++t) {
        const auto& tri = tris[t];
        if (tri[0] >= vertexCount || tri[1] >= vertexCount || tri[2] >= vertexCount) return;
        for (int k = 0; k < 3; ++k) adjacency[tri[k]].push_back(t);
    }

    std::vector<uint8_t> active(triCount, 1);
    std::vector<int> score(triCount, 0);
    struct HeapEntry {
        int score;
        uint32_t tri;
    };
    struct HeapCmp {
        bool operator()(const HeapEntry& a, const HeapEntry& b) const {
            if (a.score != b.score) return a.score < b.score;
            return a.tri > b.tri;
        }
    };
    std::priority_queue<HeapEntry, std::vector<HeapEntry>, HeapCmp> heap;
    for (uint32_t t = 0; t < triCount; ++t) heap.push({0, t});

    std::deque<uint32_t> cache;
    std::vector<uint8_t> inCache(vertexCount, 0);
    const size_t cacheCapacity = kPostTransformCacheSize;

    auto adjustVertex = [&](uint32_t v, int delta) {
        for (uint32_t t : adjacency[v]) {
            if (!active[t]) continue;
            score[t] += delta;
            heap.push({score[t], t});
        }
    };

    std::vector<std::array<uint32_t, 3>> ordered;
    ordered.reserve(tris.size());

    while (ordered.size() < tris.size()) {
        bool found = false;
        HeapEntry top{0, 0};
        while (!heap.empty()) {
            const HeapEntry entry = heap.top();
            heap.pop();
            if (!active[entry.tri]) continue;
            if (entry.score != score[entry.tri]) continue;
            top = entry;
            found = true;
            break;
        }
        if (!found) break;

        const uint32_t t = top.tri;
        active[t] = 0;
        ordered.push_back(tris[t]);
        const std::array<uint32_t, 3> tri = tris[t];
        for (int k = 0; k < 3; ++k) {
            const uint32_t v = tri[k];
            if (inCache[v]) continue;
            if (cache.size() >= cacheCapacity) {
                const uint32_t evicted = cache.front();
                cache.pop_front();
                inCache[evicted] = 0;
                adjustVertex(evicted, -1);
            }
            cache.push_back(v);
            inCache[v] = 1;
            adjustVertex(v, +1);
        }
    }

    // Fallback (e.g. if the heap ran dry unexpectedly): preserve order.
    for (uint32_t t = 0; t < triCount; ++t) {
        if (active[t]) ordered.push_back(tris[t]);
    }
    tris.swap(ordered);
}

void reorderMeshIndices(Mesh& mesh) {
    if (mesh.indices.size() < 6 || mesh.indices.size() % 3 != 0) return;
    std::vector<std::array<uint32_t, 3>> tris;
    tris.reserve(mesh.indices.size() / 3);
    for (size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
        tris.push_back({mesh.indices[i], mesh.indices[i + 1], mesh.indices[i + 2]});
    }
    reorderTrianglesForCache(tris, mesh.vertices.size());
    mesh.indices.resize(tris.size() * 3);
    for (size_t t = 0; t < tris.size(); ++t) {
        mesh.indices[t * 3 + 0] = tris[t][0];
        mesh.indices[t * 3 + 1] = tris[t][1];
        mesh.indices[t * 3 + 2] = tris[t][2];
    }
}

// ---------------------------------------------------------------------------
// Mesh cleanup (without welding)
// ---------------------------------------------------------------------------

void optimizeMeshBuffer(Mesh& mesh, bool removeDegenerate, bool removeUnused,
                        bool rebuildIndices, size_t& removedCount) {
    const size_t vertCount = mesh.vertices.size();
    std::vector<std::array<uint32_t, 3>> tris;
    tris.reserve(mesh.indices.size() / 3);

    for (size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
        const uint32_t i0 = mesh.indices[i];
        const uint32_t i1 = mesh.indices[i + 1];
        const uint32_t i2 = mesh.indices[i + 2];
        if (i0 >= vertCount || i1 >= vertCount || i2 >= vertCount) {
            ++removedCount;
            continue;
        }
        const Vertex& v0 = mesh.vertices[i0];
        const Vertex& v1 = mesh.vertices[i1];
        const Vertex& v2 = mesh.vertices[i2];
        if (!isFiniteVertex(v0) || !isFiniteVertex(v1) || !isFiniteVertex(v2)) {
            ++removedCount;
            continue;
        }
        if (removeDegenerate) {
            if (i0 == i1 || i1 == i2 || i0 == i2 ||
                isDegenerateTriangle(v0.position, v1.position, v2.position)) {
                ++removedCount;
                continue;
            }
        }
        tris.push_back({i0, i1, i2});
    }

    if (tris.empty()) {
        mesh.indices.clear();
        if (removeUnused || rebuildIndices) mesh.vertices.clear();
        return;
    }

    if (removeUnused || rebuildIndices) {
        std::vector<uint8_t> used(vertCount, 0);
        for (const auto& tri : tris) {
            used[tri[0]] = 1;
            used[tri[1]] = 1;
            used[tri[2]] = 1;
        }
        std::vector<uint32_t> remap(vertCount, kInvalidIndex);
        std::vector<Vertex> compacted;
        compacted.reserve(std::min(vertCount, tris.size() * 3));
        for (size_t v = 0; v < vertCount; ++v) {
            if (!used[v]) continue;
            remap[v] = static_cast<uint32_t>(compacted.size());
            compacted.push_back(mesh.vertices[v]);
        }
        for (auto& tri : tris) {
            for (int k = 0; k < 3; ++k) tri[k] = remap[tri[k]];
        }
        mesh.vertices = std::move(compacted);
    }

    if (rebuildIndices) reorderTrianglesForCache(tris, mesh.vertices.size());

    mesh.indices.resize(tris.size() * 3);
    for (size_t t = 0; t < tris.size(); ++t) {
        mesh.indices[t * 3 + 0] = tris[t][0];
        mesh.indices[t * 3 + 1] = tris[t][1];
        mesh.indices[t * 3 + 2] = tris[t][2];
    }
}

// ---------------------------------------------------------------------------
// Per-piece geometry optimization
// ---------------------------------------------------------------------------

void optimizePieceGeometry(Mesh& mesh, const OptimizeOptions& options,
                           size_t& removedDegenerate) {
    if (options.weldVertices) {
        size_t removed = 0;
        weldMeshVertices(mesh, &removed);
        removedDegenerate += removed;
        if (options.rebuildIndices && mesh.triangleCount() > 1) reorderMeshIndices(mesh);
    } else if (options.removeDegenerateTriangles || options.removeUnusedVertices ||
               options.rebuildIndices) {
        size_t removed = 0;
        optimizeMeshBuffer(mesh, options.removeDegenerateTriangles,
                           options.removeUnusedVertices, options.rebuildIndices, removed);
        removedDegenerate += removed;
    }
    if (options.recomputeNormals) recomputeNormals(mesh);
}

// ---------------------------------------------------------------------------
// Merging compatible sibling leaf pieces
// ---------------------------------------------------------------------------

bool collisionVolumesCompatible(const CollisionVolume& a, const CollisionVolume& b) {
    if (a.type != b.type) return false;
    if (a.type == CollisionType::Disabled) return true;
    return a.axis == b.axis && vec3Equal(a.scales, b.scales) &&
           vec3Equal(a.offsets, b.offsets);
}

uint32_t floatBits(float v) {
    if (v == 0.0f) v = 0.0f; // canonicalize -0
    return std::bit_cast<uint32_t>(v);
}

struct MergeGroupKey {
    PieceId parent = kInvalidPiece;
    int material = -1;
    int collisionType = 0;
    int axis = 0;
    std::array<uint32_t, 6> collisionValues{};
    bool operator==(const MergeGroupKey&) const = default;
};

struct MergeGroupKeyHash {
    size_t operator()(const MergeGroupKey& k) const noexcept {
        uint64_t h = static_cast<uint64_t>(k.parent) * 0x9e3779b97f4a7c15ULL;
        h ^= static_cast<uint64_t>(static_cast<uint32_t>(k.material)) + 0x9e3779b97f4a7c15ULL +
             (h << 6) + (h >> 2);
        h ^= static_cast<uint64_t>(static_cast<uint32_t>(k.collisionType)) + 0x9e3779b97f4a7c15ULL +
             (h << 6) + (h >> 2);
        h ^= static_cast<uint64_t>(static_cast<uint32_t>(k.axis)) + 0x9e3779b97f4a7c15ULL +
             (h << 6) + (h >> 2);
        for (uint32_t value : k.collisionValues) {
            uint64_t x = static_cast<uint64_t>(value) * 0xbf58476d1ce4e5b9ULL;
            x ^= x >> 31;
            h ^= x + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
        }
        return static_cast<size_t>(h);
    }
};

Mesh buildMergedMesh(const Mesh& intoMesh, const Mesh& fromMesh, const Mat4& relative,
                     bool& ok) {
    ok = false;
    glm::dmat4 relD(1.0);
    for (int c = 0; c < 4; ++c) {
        for (int r = 0; r < 4; ++r) {
            relD[c][r] = static_cast<double>(relative[c][r]);
            if (!std::isfinite(relD[c][r])) return {};
        }
    }
    const double det = glm::determinant(relD);
    if (!std::isfinite(det) || std::fabs(det) < 1e-18) return {};

    glm::dmat3 linear(1.0);
    for (int c = 0; c < 3; ++c) {
        for (int r = 0; r < 3; ++r) linear[c][r] = relD[c][r];
    }
    const glm::dmat3 normalMatrix = glm::transpose(glm::inverse(linear));
    for (int c = 0; c < 3; ++c) {
        for (int r = 0; r < 3; ++r) {
            if (!std::isfinite(normalMatrix[c][r])) return {};
        }
    }

    if (static_cast<size_t>(intoMesh.vertices.size()) + fromMesh.vertices.size() >
        static_cast<size_t>(kInvalidIndex)) {
        return {};
    }
    const uint32_t baseOffset = static_cast<uint32_t>(intoMesh.vertices.size());

    Mesh merged;
    merged.vertices.reserve(intoMesh.vertices.size() + fromMesh.vertices.size());
    merged.vertices.insert(merged.vertices.end(), intoMesh.vertices.begin(), intoMesh.vertices.end());

    for (const Vertex& src : fromMesh.vertices) {
        if (!isFiniteVertex(src)) return {};
        const glm::dvec4 posD =
            relD * glm::dvec4(static_cast<double>(src.position.x),
                              static_cast<double>(src.position.y),
                              static_cast<double>(src.position.z), 1.0);
        if (!std::isfinite(posD.x) || !std::isfinite(posD.y) || !std::isfinite(posD.z) ||
            !std::isfinite(posD.w) || std::fabs(posD.w) < 1e-18) {
            return {};
        }
        const glm::dvec3 pos = glm::dvec3(posD) / posD.w;
        if (!std::isfinite(pos.x) || !std::isfinite(pos.y) || !std::isfinite(pos.z)) return {};

        const glm::dvec3 nD = normalMatrix * glm::dvec3(static_cast<double>(src.normal.x),
                                                         static_cast<double>(src.normal.y),
                                                         static_cast<double>(src.normal.z));
        if (!std::isfinite(nD.x) || !std::isfinite(nD.y) || !std::isfinite(nD.z)) return {};
        glm::dvec3 n = nD;
        const double nLen = glm::length(n);
        if (nLen > 1e-12) {
            n /= nLen;
        } else {
            n = glm::dvec3(static_cast<double>(src.normal.x),
                           static_cast<double>(src.normal.y),
                           static_cast<double>(src.normal.z));
        }

        Vertex v;
        v.position = Vec3(static_cast<float>(pos.x), static_cast<float>(pos.y),
                          static_cast<float>(pos.z));
        v.normal = Vec3(static_cast<float>(n.x), static_cast<float>(n.y),
                        static_cast<float>(n.z));
        v.uv = src.uv;
        if (!isFinite(v.position) || !isFinite(v.normal) || !std::isfinite(v.uv.x) ||
            !std::isfinite(v.uv.y)) {
            return {};
        }
        merged.vertices.push_back(v);
    }

    for (uint32_t index : fromMesh.indices) {
        if (index >= fromMesh.vertices.size()) return {};
    }
    merged.indices.reserve(intoMesh.indices.size() + fromMesh.indices.size());
    merged.indices.insert(merged.indices.end(), intoMesh.indices.begin(), intoMesh.indices.end());
    for (size_t i = 0; i + 2 < fromMesh.indices.size(); i += 3) {
        merged.indices.push_back(baseOffset + fromMesh.indices[i]);
        merged.indices.push_back(baseOffset + fromMesh.indices[i + 1]);
        merged.indices.push_back(baseOffset + fromMesh.indices[i + 2]);
    }

    ok = true;
    return merged;
}

bool mergePieceInto(Model& model, PieceId intoId, PieceId fromId) {
    Piece* into = model.findPiece(intoId);
    Piece* from = model.findPiece(fromId);
    if (!into || !from) return false;
    if (into->id == from->id) return false;
    if (into->parent != from->parent) return false;
    if (into->parent == kInvalidPiece) return false;
    if (into->mesh.vertices.empty() || into->mesh.indices.empty()) return false;
    if (from->mesh.vertices.empty() || from->mesh.indices.empty()) return false;

    const Mat4 intoLocal = localMatrix(*into);
    const Mat4 fromLocal = localMatrix(*from);
    for (int c = 0; c < 4; ++c) {
        for (int r = 0; r < 4; ++r) {
            if (!std::isfinite(intoLocal[c][r]) || !std::isfinite(fromLocal[c][r])) return false;
        }
    }

    glm::dmat4 intoD(1.0);
    glm::dmat4 fromD(1.0);
    for (int c = 0; c < 4; ++c) {
        for (int r = 0; r < 4; ++r) {
            intoD[c][r] = static_cast<double>(intoLocal[c][r]);
            fromD[c][r] = static_cast<double>(fromLocal[c][r]);
        }
    }
    const double det = glm::determinant(intoD);
    if (!std::isfinite(det) || std::fabs(det) < 1e-18) return false;
    const glm::dmat4 relD = glm::inverse(intoD) * fromD;
    Mat4 relative(1.0f);
    for (int c = 0; c < 4; ++c) {
        for (int r = 0; r < 4; ++r) relative[c][r] = static_cast<float>(relD[c][r]);
    }

    bool ok = false;
    Mesh merged = buildMergedMesh(into->mesh, from->mesh, relative, ok);
    if (!ok) return false;

    const PieceId parentId = from->parent;
    const int eraseIndex = model.indexOfPiece(fromId);
    if (eraseIndex < 0) return false;
    // `into` is invalidated by the erase, so finish modifying it first.
    into->mesh = std::move(merged);
    model.pieces.erase(model.pieces.begin() + eraseIndex);
    if (Piece* parent = model.findPiece(parentId)) {
        parent->children.erase(
            std::remove(parent->children.begin(), parent->children.end(), fromId),
            parent->children.end());
    }
    return true;
}

size_t mergeCompatiblePieces(Model& model, bool rebuildIndices) {
    std::unordered_set<PieceId> animatedPieces;
    for (const auto& anim : model.animations) {
        for (const auto& track : anim.tracks) animatedPieces.insert(track.piece);
    }

    std::unordered_set<PieceId> existingIds;
    existingIds.reserve(model.pieces.size() * 2 + 1);
    for (const auto& piece : model.pieces) existingIds.insert(piece.id);

    std::unordered_map<MergeGroupKey, PieceId, MergeGroupKeyHash> representative;
    representative.reserve(model.pieces.size() * 2 + 1);
    std::vector<std::pair<PieceId, PieceId>> merges;

    for (const auto& piece : model.pieces) {
        if (piece.id == kRootPieceId || piece.parent == kInvalidPiece) continue;
        if (piece.locked || piece.marker || !piece.visible) continue;
        if (!piece.children.empty()) continue;
        if (piece.mesh.vertices.empty() || piece.mesh.indices.empty()) continue;
        if (animatedPieces.find(piece.id) != animatedPieces.end()) continue;
        if (existingIds.find(piece.parent) == existingIds.end()) continue;

        MergeGroupKey key;
        key.parent = piece.parent;
        key.material = piece.material;
        key.collisionType = static_cast<int>(piece.collision.type);
        if (piece.collision.type == CollisionType::Disabled) {
            key.axis = 0;
            key.collisionValues = {0, 0, 0, 0, 0, 0};
        } else {
            key.axis = static_cast<int>(piece.collision.axis);
            key.collisionValues = {
                floatBits(piece.collision.scales.x), floatBits(piece.collision.scales.y),
                floatBits(piece.collision.scales.z), floatBits(piece.collision.offsets.x),
                floatBits(piece.collision.offsets.y), floatBits(piece.collision.offsets.z)};
        }

        auto [it, inserted] = representative.emplace(key, piece.id);
        if (!inserted) merges.emplace_back(piece.id, it->second);
    }

    size_t mergedCount = 0;
    for (const auto& [fromId, intoId] : merges) {
        Piece* into = model.findPiece(intoId);
        Piece* from = model.findPiece(fromId);
        if (!into || !from) continue;
        if (!collisionVolumesCompatible(into->collision, from->collision)) continue;
        if (!mergePieceInto(model, intoId, fromId)) continue;
        if (rebuildIndices) {
            if (Piece* merged = model.findPiece(intoId)) {
                if (merged->mesh.triangleCount() > 1) reorderMeshIndices(merged->mesh);
            }
        }
        ++mergedCount;
    }
    return mergedCount;
}

// ---------------------------------------------------------------------------
// Textures
// ---------------------------------------------------------------------------

std::string trimCopy(const std::string& s) {
    const size_t begin = s.find_first_not_of(" \t\r\n");
    if (begin == std::string::npos) return {};
    const size_t end = s.find_last_not_of(" \t\r\n");
    return s.substr(begin, end - begin + 1);
}

std::string baseNameOf(const std::string& path) {
    const size_t pos = path.find_last_of("/\\");
    if (pos == std::string::npos) return path;
    return path.substr(pos + 1);
}

std::string lowerAscii(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

bool referenceMatchesTexture(const std::string& rawRef, const std::string& rawAssetName) {
    const std::string ref = trimCopy(rawRef);
    if (ref.empty() || rawAssetName.empty()) return false;
    const std::string assetName = trimCopy(rawAssetName);
    if (assetName.empty()) return false;
    const std::string refBase = baseNameOf(ref);
    const std::string assetBase = baseNameOf(assetName);

    if (ref == assetName || ref == assetBase || refBase == assetName || refBase == assetBase) {
        return true;
    }
    const std::string refLower = lowerAscii(ref);
    const std::string refBaseLower = lowerAscii(refBase);
    const std::string assetLower = lowerAscii(assetName);
    const std::string assetBaseLower = lowerAscii(assetBase);
    return refLower == assetLower || refLower == assetBaseLower ||
           refBaseLower == assetLower || refBaseLower == assetBaseLower;
}

bool textureIsReferenced(const Model& model, const std::string& assetName) {
    for (const auto& material : model.materials) {
        if (referenceMatchesTexture(material.colorTexture, assetName) ||
            referenceMatchesTexture(material.otherTexture, assetName)) {
            return true;
        }
    }
    if (referenceMatchesTexture(model.texture1, assetName)) return true;
    if (referenceMatchesTexture(model.texture2, assetName)) return true;
    return false;
}

void optimizeModelTextures(Model& model, int maxTextureSize, OptimizationReport& report) {
    for (auto& asset : model.textures) {
        if (asset.empty()) continue;
        try {
            Result<TextureAsset> result = optimizeTextureAsset(asset, maxTextureSize);
            if (result.ok()) {
                asset = std::move(*result.value);
                ++report.texturesOptimized;
            } else {
                std::string reason = "unknown error";
                for (const auto& diag : result.diagnostics) {
                    if (diag.severity == Severity::Error) {
                        reason = diag.message;
                        break;
                    }
                    if (reason == "unknown error" && !diag.message.empty()) reason = diag.message;
                }
                report.diagnostics.push_back(Diagnostic::warning(
                    "Failed to optimize texture '" + asset.name + "': " + reason));
            }
        } catch (const std::exception& e) {
            report.diagnostics.push_back(Diagnostic::warning(
                "Failed to optimize texture '" + asset.name + "': " + e.what()));
        } catch (...) {
            report.diagnostics.push_back(Diagnostic::warning(
                "Failed to optimize texture '" + asset.name + "': unknown error"));
        }
    }
}

void removeUnusedModelTextures(Model& model, OptimizationReport& report) {
    if (model.textures.empty()) return;
    std::vector<TextureAsset> kept;
    kept.reserve(model.textures.size());
    for (auto& asset : model.textures) {
        if (textureIsReferenced(model, asset.name)) {
            kept.push_back(std::move(asset));
        } else {
            ++report.texturesRemoved;
            report.diagnostics.push_back(Diagnostic::warning(
                "Removed unused texture asset '" + asset.name + "'."));
        }
    }
    model.textures = std::move(kept);
}

void collectMeshTotals(const Model& model, size_t& vertices, size_t& triangles) {
    vertices = 0;
    triangles = 0;
    for (const auto& piece : model.pieces) {
        vertices += piece.mesh.vertices.size();
        triangles += piece.mesh.triangleCount();
    }
}

// ---------------------------------------------------------------------------
// QEM half-edge simplifier
// ---------------------------------------------------------------------------

struct Quadric {
    std::array<double, 10> q{};

    void add(const Quadric& other) {
        for (size_t i = 0; i < q.size(); ++i) q[i] += other.q[i];
    }

    void addPlane(double a, double b, double c, double d, double weight) {
        q[0] += weight * a * a;
        q[1] += weight * a * b;
        q[2] += weight * a * c;
        q[3] += weight * a * d;
        q[4] += weight * b * b;
        q[5] += weight * b * c;
        q[6] += weight * b * d;
        q[7] += weight * c * c;
        q[8] += weight * c * d;
        q[9] += weight * d * d;
    }

    double eval(const Vec3& p) const {
        const double x = static_cast<double>(p.x);
        const double y = static_cast<double>(p.y);
        const double z = static_cast<double>(p.z);
        return q[0] * x * x + 2.0 * q[1] * x * y + 2.0 * q[2] * x * z +
               2.0 * q[3] * x + q[4] * y * y + 2.0 * q[5] * y * z +
               2.0 * q[6] * y + q[7] * z * z + 2.0 * q[8] * z + q[9];
    }
};

glm::dvec3 toDVec(const Vec3& v) {
    return glm::dvec3(static_cast<double>(v.x), static_cast<double>(v.y),
                      static_cast<double>(v.z));
}

uint64_t makeEdgeKey(uint32_t a, uint32_t b) {
    const uint32_t lo = std::min(a, b);
    const uint32_t hi = std::max(a, b);
    return (static_cast<uint64_t>(lo) << 32) | static_cast<uint64_t>(hi);
}

class MeshSimplifier {
public:
    explicit MeshSimplifier(Mesh mesh) : mesh_(std::move(mesh)) {
        const size_t vertexCount = mesh_.vertices.size();
        verts_.resize(vertexCount);
        for (size_t i = 0; i < vertexCount; ++i) {
            verts_[i].pos = mesh_.vertices[i].position;
            verts_[i].normal = mesh_.vertices[i].normal;
            verts_[i].uv = mesh_.vertices[i].uv;
        }
        const size_t triCount = mesh_.triangleCount();
        tris_.resize(triCount);
        triAlive_.assign(triCount, 1);
        aliveTriCount_ = triCount;
        for (size_t t = 0; t < triCount; ++t) {
            std::array<uint32_t, 3> tri{mesh_.indices[t * 3 + 0],
                                        mesh_.indices[t * 3 + 1],
                                        mesh_.indices[t * 3 + 2]};
            tris_[t] = tri;
            for (int k = 0; k < 3; ++k) verts_[tri[k]].tris.push_back(static_cast<uint32_t>(t));
        }
    }

    Mesh run(size_t targetTris) {
        buildQuadricsAndEdges();
        while (aliveTriCount_ > targetTris && !queue_.empty()) {
            const Candidate cand = queue_.top();
            queue_.pop();
            if (cand.keep >= verts_.size() || cand.remove >= verts_.size()) continue;
            if (!verts_[cand.keep].alive || !verts_[cand.remove].alive) continue;
            if (verts_[cand.keep].version != cand.keepVersion ||
                verts_[cand.remove].version != cand.removeVersion) {
                continue;
            }
            uint32_t killCount = 0;
            if (!canCollapse(cand.keep, cand.remove, killCount)) continue;
            if (aliveTriCount_ <= killCount) continue; // keep at least one triangle
            performCollapse(cand.keep, cand.remove);
        }
        return buildMesh();
    }

private:
    struct SimpVertex {
        Vec3 pos{0.0f};
        Vec3 normal{0.0f, 1.0f, 0.0f};
        Vec2 uv{0.0f};
        Quadric quadric;
        std::vector<uint32_t> tris;
        uint32_t version = 0;
        bool alive = true;
    };

    struct Candidate {
        double cost = 0.0;
        double length2 = 0.0;
        uint32_t keep = 0;
        uint32_t remove = 0;
        uint32_t keepVersion = 0;
        uint32_t removeVersion = 0;
    };

    struct CandidateCmp {
        bool operator()(const Candidate& a, const Candidate& b) const {
            if (a.cost != b.cost) return a.cost > b.cost;
            if (a.length2 != b.length2) return a.length2 > b.length2;
            if (a.keep != b.keep) return a.keep > b.keep;
            if (a.remove != b.remove) return a.remove > b.remove;
            if (a.keepVersion != b.keepVersion) return a.keepVersion > b.keepVersion;
            return a.removeVersion > b.removeVersion;
        }
    };

    static bool triContains(const std::array<uint32_t, 3>& tri, uint32_t v) {
        return tri[0] == v || tri[1] == v || tri[2] == v;
    }

    const std::vector<uint32_t>& incidentTris(uint32_t v) {
        auto& list = verts_[v].tris;
        size_t out = 0;
        for (uint32_t tid : list) {
            if (tid >= triAlive_.size() || !triAlive_[tid]) continue;
            if (!triContains(tris_[tid], v)) continue;
            list[out++] = tid;
        }
        list.resize(out);
        return list;
    }

    std::vector<uint32_t> collectNeighbors(uint32_t v) {
        std::vector<uint32_t> neighbors;
        const auto& inc = incidentTris(v);
        neighbors.reserve(inc.size() * 2);
        for (uint32_t tid : inc) {
            const auto& tri = tris_[tid];
            for (int k = 0; k < 3; ++k) {
                const uint32_t w = tri[k];
                if (w != v && verts_[w].alive) neighbors.push_back(w);
            }
        }
        std::sort(neighbors.begin(), neighbors.end());
        neighbors.erase(std::unique(neighbors.begin(), neighbors.end()), neighbors.end());
        return neighbors;
    }

    void buildQuadricsAndEdges() {
        const size_t triCount = tris_.size();
        std::vector<glm::dvec3> faceNormals(triCount, glm::dvec3(0.0, 0.0, 1.0));
        std::vector<uint64_t> edgeKeys;
        edgeKeys.reserve(triCount * 3);

        for (size_t t = 0; t < triCount; ++t) {
            const auto& tri = tris_[t];
            const glm::dvec3 p0 = toDVec(verts_[tri[0]].pos);
            const glm::dvec3 p1 = toDVec(verts_[tri[1]].pos);
            const glm::dvec3 p2 = toDVec(verts_[tri[2]].pos);
            const glm::dvec3 cross = glm::cross(p1 - p0, p2 - p0);
            const double crossLen = glm::length(cross);
            const double area = 0.5 * crossLen;
            glm::dvec3 normal(0.0, 0.0, 1.0);
            if (crossLen > 0.0 && std::isfinite(crossLen)) normal = cross / crossLen;
            faceNormals[t] = normal;
            if (area > 0.0 && std::isfinite(area)) {
                const double d = -glm::dot(normal, p0);
                Quadric face;
                face.addPlane(normal.x, normal.y, normal.z, d, area);
                for (int k = 0; k < 3; ++k) verts_[tri[k]].quadric.add(face);
            }
            for (int k = 0; k < 3; ++k) {
                const uint32_t a = tri[k];
                const uint32_t b = tri[(k + 1) % 3];
                if (a != b) edgeKeys.push_back(makeEdgeKey(a, b));
            }
        }

        std::sort(edgeKeys.begin(), edgeKeys.end());
        // Count runs to find boundary edges (exactly one adjacent triangle).
        std::vector<std::pair<uint64_t, uint32_t>> uniqueEdges;
        uniqueEdges.reserve(edgeKeys.size());
        for (size_t i = 0; i < edgeKeys.size();) {
            size_t j = i + 1;
            while (j < edgeKeys.size() && edgeKeys[j] == edgeKeys[i]) ++j;
            uniqueEdges.emplace_back(edgeKeys[i], static_cast<uint32_t>(j - i));
            i = j;
        }

        for (const auto& [key, count] : uniqueEdges) {
            if (count != 1) continue;
            const uint32_t u = static_cast<uint32_t>(key >> 32);
            const uint32_t v = static_cast<uint32_t>(key & 0xffffffffULL);
            uint32_t triId = kInvalidIndex;
            for (uint32_t tid : incidentTris(u)) {
                if (triContains(tris_[tid], v)) {
                    triId = tid;
                    break;
                }
            }
            if (triId == kInvalidIndex) continue;
            const glm::dvec3 pu = toDVec(verts_[u].pos);
            const glm::dvec3 pv = toDVec(verts_[v].pos);
            const glm::dvec3 edge = pv - pu;
            const double edgeLen = glm::length(edge);
            if (!(edgeLen > 1e-12) || !std::isfinite(edgeLen)) continue;
            const glm::dvec3 edgeDir = edge / edgeLen;
            glm::dvec3 planeNormal = glm::cross(faceNormals[triId], edgeDir);
            const double planeLen = glm::length(planeNormal);
            if (!(planeLen > 1e-12) || !std::isfinite(planeLen)) continue;
            planeNormal /= planeLen;
            const double d = -glm::dot(planeNormal, pu);
            const double weight = edgeLen * edgeLen * 10.0;
            Quadric boundary;
            boundary.addPlane(planeNormal.x, planeNormal.y, planeNormal.z, d, weight);
            verts_[u].quadric.add(boundary);
            verts_[v].quadric.add(boundary);
        }

        queue_ = std::priority_queue<Candidate, std::vector<Candidate>, CandidateCmp>();
        for (const auto& [key, count] : uniqueEdges) {
            (void)count;
            const uint32_t u = static_cast<uint32_t>(key >> 32);
            const uint32_t v = static_cast<uint32_t>(key & 0xffffffffULL);
            pushEdgeCandidate(u, v);
        }
    }

    void pushEdgeCandidate(uint32_t u, uint32_t v) {
        if (u == v || u >= verts_.size() || v >= verts_.size()) return;
        if (!verts_[u].alive || !verts_[v].alive) return;
        Quadric combined = verts_[u].quadric;
        combined.add(verts_[v].quadric);
        const double costU = combined.eval(verts_[u].pos);
        const double costV = combined.eval(verts_[v].pos);
        const bool finiteU = std::isfinite(costU);
        const bool finiteV = std::isfinite(costV);
        if (!finiteU && !finiteV) return;

        bool keepU = true;
        if (!finiteU) {
            keepU = false;
        } else if (!finiteV) {
            keepU = true;
        } else if (costU < costV) {
            keepU = true;
        } else if (costV < costU) {
            keepU = false;
        } else {
            keepU = u < v;
        }

        Candidate cand;
        cand.keep = keepU ? u : v;
        cand.remove = keepU ? v : u;
        const double rawCost = keepU ? costU : costV;
        cand.cost = rawCost > 0.0 ? rawCost : 0.0;
        const glm::dvec3 diff = toDVec(verts_[u].pos) - toDVec(verts_[v].pos);
        const double len2 = glm::dot(diff, diff);
        cand.length2 = std::isfinite(len2) ? len2 : 0.0;
        cand.keepVersion = verts_[cand.keep].version;
        cand.removeVersion = verts_[cand.remove].version;
        queue_.push(cand);
    }

    bool canCollapse(uint32_t keep, uint32_t remove, uint32_t& killCount) {
        const std::vector<uint32_t> nKeep = collectNeighbors(keep);
        const std::vector<uint32_t> nRemove = collectNeighbors(remove);

        uint32_t edgeTris = 0;
        const auto& incKeep = incidentTris(keep);
        for (uint32_t tid : incKeep) {
            if (triContains(tris_[tid], remove)) ++edgeTris;
        }
        if (edgeTris == 0 || edgeTris > 2) return false;

        size_t i = 0;
        size_t j = 0;
        uint32_t common = 0;
        while (i < nKeep.size() && j < nRemove.size()) {
            if (nKeep[i] == nRemove[j]) {
                ++common;
                ++i;
                ++j;
            } else if (nKeep[i] < nRemove[j]) {
                ++i;
            } else {
                ++j;
            }
        }
        if (common != edgeTris) return false;

        const glm::dvec3 keepPos = toDVec(verts_[keep].pos);
        const auto& incRemove = incidentTris(remove);
        for (uint32_t tid : incRemove) {
            const auto& tri = tris_[tid];
            if (triContains(tri, keep)) continue; // triangle collapses and is removed
            glm::dvec3 oldP[3];
            glm::dvec3 newP[3];
            for (int k = 0; k < 3; ++k) {
                oldP[k] = toDVec(verts_[tri[k]].pos);
                newP[k] = (tri[k] == remove) ? keepPos : oldP[k];
            }
            const glm::dvec3 oldN = glm::cross(oldP[1] - oldP[0], oldP[2] - oldP[0]);
            const glm::dvec3 newN = glm::cross(newP[1] - newP[0], newP[2] - newP[0]);
            const double oldLen2 = glm::dot(oldN, oldN);
            const double newLen2 = glm::dot(newN, newN);
            if (!std::isfinite(newLen2) || newLen2 <= 1e-20) return false;
            if (oldLen2 > 0.0 && glm::dot(oldN, newN) <= 0.0) return false;
            const double e1 = glm::dot(newP[1] - newP[0], newP[1] - newP[0]);
            const double e2 = glm::dot(newP[2] - newP[0], newP[2] - newP[0]);
            const double e3 = glm::dot(newP[2] - newP[1], newP[2] - newP[1]);
            const double maxEdge2 = std::max({e1, e2, e3});
            if (!std::isfinite(maxEdge2) || maxEdge2 <= 0.0) return false;
            if (std::sqrt(newLen2) <= 1e-7 * maxEdge2) return false;
        }

        killCount = edgeTris;
        return true;
    }

    void performCollapse(uint32_t keep, uint32_t remove) {
        auto& removeList = verts_[remove].tris;
        for (uint32_t tid : removeList) {
            if (tid >= triAlive_.size() || !triAlive_[tid]) continue;
            auto& tri = tris_[tid];
            if (!triContains(tri, remove)) continue;
            if (triContains(tri, keep)) {
                triAlive_[tid] = 0;
                --aliveTriCount_;
            } else {
                for (int k = 0; k < 3; ++k) {
                    if (tri[k] == remove) {
                        tri[k] = keep;
                        break;
                    }
                }
                verts_[keep].tris.push_back(tid);
            }
        }
        removeList.clear();
        verts_[remove].alive = false;
        verts_[keep].quadric.add(verts_[remove].quadric);
        ++verts_[keep].version;

        // Drop stale entries from the survivor's incident list.
        incidentTris(keep);
        const std::vector<uint32_t> neighbors = collectNeighbors(keep);
        for (uint32_t w : neighbors) pushEdgeCandidate(keep, w);
    }

    Mesh buildMesh() const {
        Mesh out;
        std::vector<uint32_t> remap(verts_.size(), kInvalidIndex);
        out.vertices.reserve(std::count_if(verts_.begin(), verts_.end(),
                                           [](const SimpVertex& v) { return v.alive; }));
        out.indices.reserve(aliveTriCount_ * 3);

        for (size_t t = 0; t < tris_.size(); ++t) {
            if (!triAlive_[t]) continue;
            const auto& tri = tris_[t];
            for (int k = 0; k < 3; ++k) {
                const uint32_t oldIndex = tri[k];
                if (remap[oldIndex] == kInvalidIndex) {
                    remap[oldIndex] = static_cast<uint32_t>(out.vertices.size());
                    Vertex v;
                    v.position = verts_[oldIndex].pos;
                    v.uv = verts_[oldIndex].uv;
                    const glm::dvec3 n = toDVec(verts_[oldIndex].normal);
                    const double len = glm::length(n);
                    glm::dvec3 normalized(0.0, 1.0, 0.0);
                    if (std::isfinite(len) && len > 1e-12) normalized = n / len;
                    v.normal = Vec3(static_cast<float>(normalized.x),
                                    static_cast<float>(normalized.y),
                                    static_cast<float>(normalized.z));
                    if (!isFinite(v.position) || !isFinite(v.normal) ||
                        !std::isfinite(v.uv.x) || !std::isfinite(v.uv.y)) {
                        v.position = Vec3(0.0f);
                        v.normal = Vec3(0.0f, 1.0f, 0.0f);
                        v.uv = Vec2(0.0f);
                    }
                    out.vertices.push_back(v);
                }
                out.indices.push_back(remap[oldIndex]);
            }
        }
        return out;
    }

    Mesh mesh_;
    std::vector<SimpVertex> verts_;
    std::vector<std::array<uint32_t, 3>> tris_;
    std::vector<uint8_t> triAlive_;
    size_t aliveTriCount_ = 0;
    std::priority_queue<Candidate, std::vector<Candidate>, CandidateCmp> queue_;
};

void simplifyMeshToTarget(Mesh& mesh, size_t targetTris) {
    Mesh clean = mesh;
    size_t removed = 0;
    optimizeMeshBuffer(clean, true, true, false, removed);
    if (clean.triangleCount() < 4 || clean.triangleCount() <= targetTris) {
        mesh = std::move(clean);
        return;
    }
    Mesh fallback = clean;
    MeshSimplifier simplifier(std::move(clean));
    Mesh simplified = simplifier.run(targetTris);
    size_t removedAfter = 0;
    optimizeMeshBuffer(simplified, true, true, false, removedAfter);
    if (simplified.indices.empty()) {
        mesh = std::move(fallback);
        return;
    }
    mesh = std::move(simplified);
}

void appendDiagnosticNoThrow(std::vector<Diagnostic>* diagnostics, const Diagnostic& diag) noexcept {
    if (!diagnostics) return;
    try {
        diagnostics->push_back(diag);
    } catch (...) {
    }
}

} // namespace

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------

void weldMeshVertices(Mesh& mesh, size_t* removedDegenerate) {
    size_t removed = 0;
    const size_t vertCount = mesh.vertices.size();

    std::vector<uint32_t> oldToWelded(vertCount, kInvalidIndex);
    std::vector<Vertex> welded;
    welded.reserve(vertCount);
    std::unordered_map<CellKey, std::vector<uint32_t>, CellKeyHash> buckets;
    buckets.reserve(vertCount * 2 + 1);

    for (size_t i = 0; i < vertCount; ++i) {
        const Vertex& v = mesh.vertices[i];
        if (!isFiniteVertex(v)) continue;
        const CellKey cell{
            quantizeCell(static_cast<double>(v.position.x), kWeldPositionEps),
            quantizeCell(static_cast<double>(v.position.y), kWeldPositionEps),
            quantizeCell(static_cast<double>(v.position.z), kWeldPositionEps)};
        uint32_t bestMatch = kInvalidIndex;
        for (int64_t dx = -1; dx <= 1; ++dx) {
            for (int64_t dy = -1; dy <= 1; ++dy) {
                for (int64_t dz = -1; dz <= 1; ++dz) {
                    const CellKey neighbor{cell.x + dx, cell.y + dy, cell.z + dz};
                    const auto it = buckets.find(neighbor);
                    if (it == buckets.end()) continue;
                    for (uint32_t candidate : it->second) {
                        if (candidate >= bestMatch) continue;
                        if (verticesMatchForWeld(welded[candidate], v)) bestMatch = candidate;
                    }
                }
            }
        }
        if (bestMatch == kInvalidIndex) {
            bestMatch = static_cast<uint32_t>(welded.size());
            welded.push_back(v);
            buckets[cell].push_back(bestMatch);
        }
        oldToWelded[i] = bestMatch;
    }

    std::vector<uint32_t> newIndices;
    newIndices.reserve(mesh.indices.size());
    const size_t triCount = mesh.indices.size() / 3;
    for (size_t t = 0; t < triCount; ++t) {
        const uint32_t i0 = mesh.indices[t * 3 + 0];
        const uint32_t i1 = mesh.indices[t * 3 + 1];
        const uint32_t i2 = mesh.indices[t * 3 + 2];
        if (i0 >= vertCount || i1 >= vertCount || i2 >= vertCount) {
            ++removed;
            continue;
        }
        const uint32_t w0 = oldToWelded[i0];
        const uint32_t w1 = oldToWelded[i1];
        const uint32_t w2 = oldToWelded[i2];
        if (w0 == kInvalidIndex || w1 == kInvalidIndex || w2 == kInvalidIndex) {
            ++removed;
            continue;
        }
        if (w0 == w1 || w1 == w2 || w0 == w2) {
            ++removed;
            continue;
        }
        const Vertex& v0 = welded[w0];
        const Vertex& v1 = welded[w1];
        const Vertex& v2 = welded[w2];
        if (isDegenerateTriangle(v0.position, v1.position, v2.position)) {
            ++removed;
            continue;
        }
        newIndices.push_back(w0);
        newIndices.push_back(w1);
        newIndices.push_back(w2);
    }

    if (removedDegenerate) *removedDegenerate = removed;

    if (newIndices.empty()) {
        mesh.clear();
        return;
    }

    std::vector<uint8_t> used(welded.size(), 0);
    for (uint32_t index : newIndices) used[index] = 1;
    std::vector<uint32_t> remap(welded.size(), kInvalidIndex);
    Mesh compact;
    compact.vertices.reserve(welded.size());
    for (size_t i = 0; i < welded.size(); ++i) {
        if (!used[i]) continue;
        remap[i] = static_cast<uint32_t>(compact.vertices.size());
        compact.vertices.push_back(welded[i]);
    }
    compact.indices.resize(newIndices.size());
    for (size_t i = 0; i < newIndices.size(); ++i) {
        compact.indices[i] = remap[newIndices[i]];
    }
    mesh = std::move(compact);
}

Result<OptimizationReport> optimizeModel(Model& model, const OptimizeOptions& options) {
    if (options.optimizeTextures && options.maxTextureSize <= 0) {
        return Result<OptimizationReport>::failure(
            "Texture optimization requires a positive maxTextureSize.");
    }

    try {
        Model work = model;
        OptimizationReport report;
        report.piecesBefore = work.pieces.size();
        collectMeshTotals(work, report.verticesBefore, report.trianglesBefore);

        if (options.mergeCompatibleMeshes) {
            const size_t merged = mergeCompatiblePieces(work, options.rebuildIndices);
            if (merged > 0) {
                report.diagnostics.push_back(Diagnostic::info(
                    "Merged " + std::to_string(merged) + " compatible mesh piece(s)."));
            }
        }

        for (auto& piece : work.pieces) {
            if (piece.marker || piece.locked) continue;
            optimizePieceGeometry(piece.mesh, options, report.degenerateTrianglesRemoved);
        }

        if (options.optimizeTextures) {
            optimizeModelTextures(work, options.maxTextureSize, report);
        }
        if (options.removeUnusedTextures) {
            removeUnusedModelTextures(work, report);
        }

        report.piecesAfter = work.pieces.size();
        collectMeshTotals(work, report.verticesAfter, report.trianglesAfter);

        std::ostringstream summary;
        summary << "Optimization complete: pieces " << report.piecesBefore << " -> "
                << report.piecesAfter << ", vertices " << report.verticesBefore << " -> "
                << report.verticesAfter << ", triangles " << report.trianglesBefore << " -> "
                << report.trianglesAfter << ", degenerate triangles removed "
                << report.degenerateTrianglesRemoved << ".";
        if (report.texturesOptimized > 0 || report.texturesRemoved > 0) {
            summary << " Textures optimized: " << report.texturesOptimized
                    << ", removed: " << report.texturesRemoved << ".";
        }
        report.diagnostics.push_back(Diagnostic::info(summary.str()));

        std::vector<Diagnostic> resultDiagnostics = report.diagnostics;
        model = std::move(work);
        return Result<OptimizationReport>::success(std::move(report), std::move(resultDiagnostics));
    } catch (const std::bad_alloc&) {
        return Result<OptimizationReport>::failure("Optimization failed: out of memory.");
    } catch (const std::exception& e) {
        return Result<OptimizationReport>::failure(std::string("Optimization failed: ") + e.what());
    } catch (...) {
        return Result<OptimizationReport>::failure("Optimization failed: unknown error.");
    }
}

Result<Model> makeSimplifiedCopy(const Model& source, float targetRatio,
                                 std::vector<Diagnostic>* diagnostics) {
    try {
        if (!(targetRatio > 0.0f)) {
            const std::string message = "targetRatio must be greater than 0 and not NaN.";
            appendDiagnosticNoThrow(diagnostics, Diagnostic::error(message));
            return Result<Model>::failure(message);
        }

        Model result = source;
        std::vector<Diagnostic> diags;
        size_t beforeVertices = 0;
        size_t beforeTriangles = 0;
        collectMeshTotals(result, beforeVertices, beforeTriangles);

        if (targetRatio >= 1.0f) {
            diags.push_back(Diagnostic::info(
                "Target ratio >= 1: returning an unchanged copy with " +
                std::to_string(beforeTriangles) +
                " triangles. Recoil does not automatically use simplified copies as LODs; "
                "save the copy as a separate model if needed."));
            if (diagnostics) {
                diagnostics->insert(diagnostics->end(), diags.begin(), diags.end());
            }
            return Result<Model>::success(std::move(result), std::move(diags));
        }

        const float ratio = std::clamp(targetRatio, 0.01f, 0.999f);
        if (ratio != targetRatio) {
            diags.push_back(Diagnostic::info(
                "Target ratio clamped to " + std::to_string(ratio) + "."));
        }

        size_t unmetPieces = 0;
        std::string firstUnmetName;
        for (auto& piece : result.pieces) {
            if (piece.marker) continue;
            const size_t originalTris = piece.mesh.triangleCount();
            if (originalTris < 4) continue;
            long rounded = std::lround(static_cast<double>(originalTris) *
                                       static_cast<double>(ratio));
            size_t target = rounded <= 0 ? 1u : static_cast<size_t>(rounded);
            if (target > originalTris) target = originalTris;
            if (target >= originalTris) continue;
            simplifyMeshToTarget(piece.mesh, target);
            const size_t simplifiedTris = piece.mesh.triangleCount();
            if (simplifiedTris > target) {
                ++unmetPieces;
                if (firstUnmetName.empty()) firstUnmetName = piece.name;
            }
        }

        size_t afterVertices = 0;
        size_t afterTriangles = 0;
        collectMeshTotals(result, afterVertices, afterTriangles);

        if (unmetPieces > 0) {
            diags.push_back(Diagnostic::warning(
                std::to_string(unmetPieces) +
                " piece(s) could not reach their triangle target (best effort); e.g. '" +
                firstUnmetName + "'."));
        }

        std::ostringstream summary;
        summary << "Simplified copy: vertices " << beforeVertices << " -> " << afterVertices
                << ", triangles " << beforeTriangles << " -> " << afterTriangles
                << " (target ratio " << std::to_string(ratio) << "). "
                << "Recoil does not automatically use simplified copies as LODs; save this "
                   "copy as a separate model and reference it explicitly.";
        diags.push_back(Diagnostic::info(summary.str()));

        if (diagnostics) {
            diagnostics->insert(diagnostics->end(), diags.begin(), diags.end());
        }
        return Result<Model>::success(std::move(result), std::move(diags));
    } catch (const std::bad_alloc&) {
        const std::string message = "Simplification failed: out of memory.";
        appendDiagnosticNoThrow(diagnostics, Diagnostic::error(message));
        return Result<Model>::failure(message);
    } catch (const std::exception& e) {
        const std::string message = std::string("Simplification failed: ") + e.what();
        appendDiagnosticNoThrow(diagnostics, Diagnostic::error(message));
        return Result<Model>::failure(message);
    } catch (...) {
        const std::string message = "Simplification failed: unknown error.";
        appendDiagnosticNoThrow(diagnostics, Diagnostic::error(message));
        return Result<Model>::failure(message);
    }
}

} // namespace rme
