#include "scene/SceneOps.h"

#include "core/Geometry.h"
#include "core/Transform.h"
#include "scene/SceneInternal.h"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace rme {

namespace {

std::string toLowerAscii(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

std::unordered_set<std::string> takenPieceNames(const Model& model, PieceId ignore = kInvalidPiece) {
    std::unordered_set<std::string> taken;
    taken.reserve(model.pieces.size() * 2 + 8);
    for (const Piece& p : model.pieces) {
        if (ignore != kInvalidPiece && p.id == ignore) continue;
        taken.insert(toLowerAscii(p.name));
    }
    return taken;
}

std::string uniqueNameFromTaken(std::unordered_set<std::string>& takenLower, const std::string& base) {
    const std::string normalized = normalizePieceName(base);
    std::string candidate = normalized;
    if (takenLower.insert(toLowerAscii(candidate)).second) return candidate;
    for (uint64_t suffix = 2;; ++suffix) {
        candidate = normalized + "_" + std::to_string(suffix);
        if (takenLower.insert(toLowerAscii(candidate)).second) return candidate;
    }
}

/// Drops animation tracks that reference removed/missing pieces and prunes
/// tracks without keyframes. Animation objects themselves are preserved.
void sanitizeAnimationsAfterRemoval(Model& model) {
    for (Animation& anim : model.animations) {
        anim.tracks.erase(std::remove_if(anim.tracks.begin(), anim.tracks.end(),
                                         [&](const AnimationTrack& track) {
                                             return track.keyframes.empty() ||
                                                    model.findPiece(track.piece) == nullptr;
                                         }),
                          anim.tracks.end());
    }
}

struct DisjointSet {
    std::vector<size_t> parent;
    std::vector<uint8_t> rank;

    explicit DisjointSet(size_t count) : parent(count), rank(count, 0) {
        for (size_t i = 0; i < count; ++i) parent[i] = i;
    }

    size_t find(size_t x) {
        while (parent[x] != x) {
            parent[x] = parent[parent[x]];
            x = parent[x];
        }
        return x;
    }

    void unite(size_t a, size_t b) {
        a = find(a);
        b = find(b);
        if (a == b) return;
        if (rank[a] < rank[b]) std::swap(a, b);
        parent[b] = a;
        if (rank[a] == rank[b]) ++rank[a];
    }
};

} // namespace

std::string normalizePieceName(const std::string& rawName) {
    auto isAsciiSpace = [](char c) {
        return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
    };
    size_t begin = 0;
    size_t end = rawName.size();
    while (begin < end && isAsciiSpace(rawName[begin])) ++begin;
    while (end > begin && isAsciiSpace(rawName[end - 1])) --end;

    std::string out;
    out.reserve(end - begin);
    for (size_t i = begin; i < end; ++i) {
        const unsigned char c = static_cast<unsigned char>(rawName[i]);
        if (c == 0) continue; // NUL bytes are removed entirely.
        if (c >= 'A' && c <= 'Z') {
            out.push_back(static_cast<char>(c - 'A' + 'a'));
        } else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '.' ||
                   c == '-') {
            out.push_back(static_cast<char>(c));
        } else {
            // Whitespace, control characters and characters unsafe for Lua or
            // file names collapse into a single safe separator per character.
            out.push_back('_');
        }
    }
    if (out.empty()) return "piece";
    return out;
}

std::string uniquePieceName(const Model& model, const std::string& base, PieceId ignore) {
    std::unordered_set<std::string> taken = takenPieceNames(model, ignore);
    return uniqueNameFromTaken(taken, base);
}

bool isDescendantOf(const Model& model, PieceId candidate, PieceId ancestor) {
    if (candidate == kInvalidPiece || ancestor == kInvalidPiece || candidate == ancestor) return false;
    const Piece* current = model.findPiece(candidate);
    if (!current) return false;
    std::unordered_set<PieceId> visited;
    if (!visited.insert(current->id).second) return false;
    while (current->parent != kInvalidPiece) {
        const PieceId parent = current->parent;
        if (parent == ancestor) return true;
        if (!visited.insert(parent).second) return false;
        current = model.findPiece(parent);
        if (!current) return false;
    }
    return false;
}

/// Structural check including lock state: editing is refused for a locked
/// child, a locked new parent or a locked current parent.
bool canReparentPiece(const Model& model, PieceId child, PieceId newParent) {
    if (child == kRootPieceId || newParent == kInvalidPiece) return false;
    const Piece* childPiece = model.findPiece(child);
    if (!childPiece || childPiece->isRoot()) return false;
    const Piece* newParentPiece = model.findPiece(newParent);
    if (!newParentPiece) return false;
    if (child == newParent) return false;
    if (isDescendantOf(model, newParent, child)) return false;
    const Piece* oldParentPiece = model.findPiece(childPiece->parent);
    if (!oldParentPiece) return false;
    if (childPiece->locked || newParentPiece->locked || oldParentPiece->locked) return false;
    return true;
}

std::vector<PieceId> topLevelSelectedPieces(const Model& model, const std::vector<PieceId>& ids) {
    std::vector<PieceId> result;
    if (ids.empty()) return result;
    std::unordered_set<PieceId> selected;
    selected.reserve(ids.size() * 2 + 1);
    for (PieceId id : ids) {
        if (id != kInvalidPiece) selected.insert(id);
    }
    if (selected.empty()) return result;

    const std::vector<PieceId> order = preorderPieces(model);
    result.reserve(order.size() < selected.size() ? order.size() : selected.size());
    for (PieceId id : order) {
        if (selected.count(id) == 0) continue;
        const Piece* piece = model.findPiece(id);
        if (!piece) continue;
        bool hasSelectedAncestor = false;
        std::unordered_set<PieceId> visited;
        PieceId parentId = piece->parent;
        while (parentId != kInvalidPiece && visited.insert(parentId).second) {
            if (selected.count(parentId) != 0) {
                hasSelectedAncestor = true;
                break;
            }
            const Piece* parentPiece = model.findPiece(parentId);
            if (!parentPiece) break;
            parentId = parentPiece->parent;
        }
        if (!hasSelectedAncestor) result.push_back(id);
    }
    return result;
}

Result<PieceId> addPiece(Model& model, PieceId parent, const std::string& name, const Mesh& mesh,
                         const Transform& localTransform) {
    Piece* parentPiece = model.findPiece(parent);
    if (!parentPiece) return fail<PieceId>("Parent piece not found");
    if (parentPiece->locked) return fail<PieceId>("Parent piece is locked");
    if (!detail::isValidMesh(mesh)) return fail<PieceId>("Mesh data is invalid");

    Transform transform = localTransform;
    if (!detail::normalizeTransform(transform)) {
        return fail<PieceId>("Transform is invalid (non-finite values, zero scale or invalid rotation)");
    }

    std::unordered_set<std::string> taken = takenPieceNames(model);
    const std::string pieceName =
        uniqueNameFromTaken(taken, name.empty() ? std::string("piece") : name);

    Piece piece;
    piece.id = model.allocatePieceId();
    piece.name = pieceName;
    piece.parent = parent;
    piece.transform = transform;
    piece.mesh = mesh;
    piece.material = (!mesh.empty() && !model.materials.empty()) ? 0 : -1;
    piece.collision = CollisionVolume{};
    piece.collision.type = CollisionType::Disabled;
    piece.collision.scales = Vec3(1.0f);
    piece.collision.offsets = Vec3(0.0f);
    piece.visible = true;
    piece.locked = false;
    piece.marker = false;

    const PieceId newId = piece.id;
    parentPiece->children.push_back(newId);
    model.pieces.push_back(std::move(piece));
    return Result<PieceId>::success(newId);
}

Result<PieceId> addMarker(Model& model, PieceId parent, const std::string& name,
                          const Vec3& localPosition) {
    Piece* parentPiece = model.findPiece(parent);
    if (!parentPiece) return fail<PieceId>("Parent piece not found");
    if (parentPiece->locked) return fail<PieceId>("Parent piece is locked");
    if (!isFinite(localPosition)) return fail<PieceId>("Marker position is not finite");

    std::unordered_set<std::string> taken = takenPieceNames(model);
    const std::string pieceName =
        uniqueNameFromTaken(taken, name.empty() ? std::string("piece") : name);

    Piece piece;
    piece.id = model.allocatePieceId();
    piece.name = pieceName;
    piece.parent = parent;
    piece.transform = Transform{};
    piece.transform.position = localPosition;
    piece.material = -1;
    piece.collision = CollisionVolume{};
    piece.collision.type = CollisionType::Disabled;
    piece.collision.scales = Vec3(1.0f);
    piece.collision.offsets = Vec3(0.0f);
    piece.visible = true;
    piece.locked = false;
    piece.marker = true;

    const PieceId newId = piece.id;
    parentPiece->children.push_back(newId);
    model.pieces.push_back(std::move(piece));
    return Result<PieceId>::success(newId);
}

bool removePiece(Model& model, PieceId id) {
    if (id == kRootPieceId || id == kInvalidPiece) return false;
    const Piece* piece = model.findPiece(id);
    if (!piece || piece->isRoot()) return false;

    std::unordered_set<PieceId> toRemove;
    std::vector<PieceId> stack{id};
    while (!stack.empty()) {
        const PieceId current = stack.back();
        stack.pop_back();
        if (!toRemove.insert(current).second) continue;
        const Piece* p = model.findPiece(current);
        if (!p) continue;
        if (p->locked) return false;
        for (PieceId child : p->children) stack.push_back(child);
    }
    model.pieces.erase(std::remove_if(model.pieces.begin(), model.pieces.end(),
                                      [&](const Piece& p) { return toRemove.count(p.id) != 0; }),
                       model.pieces.end());
    for (Piece& p : model.pieces) {
        p.children.erase(std::remove_if(p.children.begin(), p.children.end(),
                                        [&](PieceId child) { return toRemove.count(child) != 0; }),
                         p.children.end());
    }
    sanitizeAnimationsAfterRemoval(model);
    return true;
}

Result<PieceId> duplicatePiece(Model& model, PieceId id, bool recursive, PieceId newParent,
                               bool preserveWorld) {
    const Piece* source = model.findPiece(id);
    if (!source) return fail<PieceId>("Source piece not found");

    const PieceId targetParentId = (newParent == kInvalidPiece) ? source->parent : newParent;
    if (targetParentId == kInvalidPiece) {
        return fail<PieceId>("Cannot duplicate the root piece without a target parent");
    }
    if (targetParentId == id || isDescendantOf(model, targetParentId, id)) {
        return fail<PieceId>("Cannot duplicate a piece into itself or its own subtree");
    }
    const Piece* targetParent = model.findPiece(targetParentId);
    if (!targetParent) return fail<PieceId>("Target parent piece not found");
    if (targetParent->locked) return fail<PieceId>("Target parent piece is locked");

    // Collect the source subtree in DFS pre-order (or only the source).
    std::vector<PieceId> order;
    if (recursive) {
        std::unordered_set<PieceId> visited;
        std::vector<PieceId> stack{id};
        while (!stack.empty()) {
            const PieceId current = stack.back();
            stack.pop_back();
            if (!visited.insert(current).second) continue;
            const Piece* p = model.findPiece(current);
            if (!p) continue;
            order.push_back(current);
            for (auto it = p->children.rbegin(); it != p->children.rend(); ++it) {
                stack.push_back(*it);
            }
        }
    } else {
        order.push_back(id);
    }

    // Stage fresh IDs without mutating nextPieceId yet.
    PieceId nextId = model.nextPieceId;
    std::unordered_map<PieceId, PieceId> idMap;
    idMap.reserve(order.size() * 2 + 1);
    for (PieceId original : order) idMap[original] = nextId++;

    // Compute the new root transform before mutating anything.
    Transform rootTransform = source->transform;
    if (preserveWorld && targetParentId != source->parent) {
        Mat4 targetInv;
        if (!detail::safeInverse4(worldMatrix(model, targetParentId), targetInv)) {
            return fail<PieceId>("Cannot preserve world transform: target parent has a singular transform");
        }
        const Mat4 newLocal = targetInv * worldMatrix(model, id);
        Transform decomposed;
        if (!detail::decomposeStrict(newLocal, decomposed)) {
            return fail<PieceId>("Cannot preserve world transform: resulting transform has shear or invalid scale");
        }
        rootTransform = decomposed;
    }

    std::unordered_set<std::string> taken = takenPieceNames(model);
    std::vector<Piece> clones;
    clones.reserve(order.size());
    for (PieceId original : order) {
        const Piece* originalPiece = model.findPiece(original);
        if (!originalPiece) continue;
        Piece clone = *originalPiece;
        clone.id = idMap[original];
        clone.name = uniqueNameFromTaken(taken, originalPiece->name + "_copy");
        if (original == id) {
            clone.parent = targetParentId;
            clone.transform = rootTransform;
        } else {
            const auto parentIt = idMap.find(originalPiece->parent);
            clone.parent = (parentIt != idMap.end()) ? parentIt->second : targetParentId;
        }
        clone.children.clear();
        clone.children.reserve(originalPiece->children.size());
        for (PieceId childId : originalPiece->children) {
            const auto childIt = idMap.find(childId);
            if (childIt != idMap.end()) clone.children.push_back(childIt->second);
        }
        clone.locked = false;
        clones.push_back(std::move(clone));
    }

    const PieceId rootNewId = idMap[id];
    for (Piece& clone : clones) model.pieces.push_back(std::move(clone));
    if (Piece* target = model.findPiece(targetParentId)) target->children.push_back(rootNewId);
    model.nextPieceId = nextId;
    return Result<PieceId>::success(rootNewId);
}

bool renamePiece(Model& model, PieceId id, const std::string& newName, bool ensureUnique) {
    Piece* piece = model.findPiece(id);
    if (!piece || piece->locked) return false;
    const std::string normalized = normalizePieceName(newName);
    std::string finalName = normalized;
    if (ensureUnique) {
        std::unordered_set<std::string> taken = takenPieceNames(model, id);
        finalName = uniqueNameFromTaken(taken, normalized);
    } else {
        const std::string lower = toLowerAscii(normalized);
        for (const Piece& other : model.pieces) {
            if (other.id == id) continue;
            if (toLowerAscii(other.name) == lower) return false;
        }
    }
    piece->name = finalName;
    return true;
}

bool reparentPiece(Model& model, PieceId child, PieceId newParent, bool keepWorldTransform) {
    if (!canReparentPiece(model, child, newParent)) return false;
    Piece* childPiece = model.findPiece(child);
    Piece* newParentPiece = model.findPiece(newParent);
    if (!childPiece || !newParentPiece) return false;
    if (childPiece->parent == newParent) return true;
    Piece* oldParentPiece = model.findPiece(childPiece->parent);
    if (!oldParentPiece) return false;

    Transform newTransform = childPiece->transform;
    if (keepWorldTransform) {
        Mat4 newParentInv;
        if (!detail::safeInverse4(worldMatrix(model, newParent), newParentInv)) return false;
        const Mat4 oldWorld = worldMatrix(model, childPiece->parent) * localMatrix(*childPiece);
        const Mat4 newLocal = newParentInv * oldWorld;
        Transform decomposed;
        if (!detail::decomposeStrict(newLocal, decomposed)) return false;
        newTransform = decomposed;
    } else {
        Transform probe = newTransform;
        if (!detail::normalizeTransform(probe)) return false;
    }

    oldParentPiece->children.erase(
        std::remove(oldParentPiece->children.begin(), oldParentPiece->children.end(), child),
        oldParentPiece->children.end());
    newParentPiece->children.erase(
        std::remove(newParentPiece->children.begin(), newParentPiece->children.end(), child),
        newParentPiece->children.end());
    newParentPiece->children.push_back(child);
    childPiece->parent = newParent;
    if (keepWorldTransform) childPiece->transform = newTransform;
    return true;
}

bool reparentPieces(Model& model, const std::vector<PieceId>& ids, PieceId newParent,
                    bool keepWorldTransform) {
    Piece* newParentPiece = model.findPiece(newParent);
    if (!newParentPiece || newParentPiece->locked) return false;

    std::vector<PieceId> candidates;
    for (PieceId id : topLevelSelectedPieces(model, ids)) {
        if (id == kRootPieceId) continue;
        const Piece* piece = model.findPiece(id);
        if (!piece || piece->isRoot()) continue;
        if (piece->parent == newParent) continue;
        candidates.push_back(id);
    }
    if (candidates.empty()) return false;

    Mat4 newParentInv(1.0f);
    if (keepWorldTransform) {
        if (!detail::safeInverse4(worldMatrix(model, newParent), newParentInv)) return false;
    }

    struct PendingMove {
        PieceId id;
        Transform transform;
    };
    std::vector<PendingMove> pendingMoves;
    pendingMoves.reserve(candidates.size());
    for (PieceId id : candidates) {
        const Piece* piece = model.findPiece(id);
        if (!piece || piece->locked) return false;
        if (!canReparentPiece(model, id, newParent)) return false;
        Transform targetTransform = piece->transform;
        if (keepWorldTransform) {
            const Mat4 newLocal = newParentInv * worldMatrix(model, id);
            if (!detail::decomposeStrict(newLocal, targetTransform)) return false;
        } else {
            Transform probe = targetTransform;
            if (!detail::normalizeTransform(probe)) return false;
        }
        pendingMoves.push_back({id, targetTransform});
    }

    // Commit: all validation is complete and model.pieces is not resized.
    for (const PendingMove& move : pendingMoves) {
        Piece* childPiece = model.findPiece(move.id);
        if (!childPiece) continue;
        Piece* oldParentPiece = model.findPiece(childPiece->parent);
        if (oldParentPiece) {
            oldParentPiece->children.erase(
                std::remove(oldParentPiece->children.begin(), oldParentPiece->children.end(),
                            move.id),
                oldParentPiece->children.end());
        }
        newParentPiece->children.erase(
            std::remove(newParentPiece->children.begin(), newParentPiece->children.end(), move.id),
            newParentPiece->children.end());
        newParentPiece->children.push_back(move.id);
        childPiece->parent = newParent;
        if (keepWorldTransform) childPiece->transform = move.transform;
    }
    return true;
}

bool setPieceVisible(Model& model, PieceId id, bool visible) {
    Piece* piece = model.findPiece(id);
    if (!piece) return false;
    piece->visible = visible;
    return true;
}

bool setPieceLocked(Model& model, PieceId id, bool locked) {
    Piece* piece = model.findPiece(id);
    if (!piece) return false;
    piece->locked = locked;
    return true;
}

Result<PieceId> mergePieces(Model& model, const std::vector<PieceId>& ids, PieceId targetParent,
                            const std::string& resultName) {
    if (ids.empty()) return fail<PieceId>("No pieces specified for merge");

    // Deduplicate ids while preserving order.
    std::vector<PieceId> sources;
    sources.reserve(ids.size());
    std::unordered_set<PieceId> sourceSet;
    sourceSet.reserve(ids.size() * 2 + 1);
    for (PieceId id : ids) {
        if (id == kInvalidPiece) return fail<PieceId>("Invalid piece id 0 in merge list");
        if (sourceSet.insert(id).second) sources.push_back(id);
    }

    for (PieceId sourceId : sources) {
        const Piece* p = model.findPiece(sourceId);
        if (!p) return fail<PieceId>("Piece " + std::to_string(sourceId) + " not found");
        if (sourceId == kRootPieceId || p->isRoot()) return fail<PieceId>("Cannot merge the root piece");
        if (p->locked) return fail<PieceId>("Piece '" + p->name + "' is locked");
        if (p->material < -1 || p->material >= static_cast<int>(model.materials.size())) {
            return fail<PieceId>("Piece '" + p->name + "' references a missing material");
        }
    }
    if (sources.size() == 1) return Result<PieceId>::success(sources.front());

    for (size_t i = 0; i < sources.size(); ++i) {
        for (size_t j = i + 1; j < sources.size(); ++j) {
            if (isDescendantOf(model, sources[j], sources[i]) ||
                isDescendantOf(model, sources[i], sources[j])) {
                return fail<PieceId>("Cannot merge pieces that are ancestors/descendants of each other");
            }
        }
    }

    const int material = model.findPiece(sources.front())->material;
    for (size_t i = 1; i < sources.size(); ++i) {
        const Piece* p = model.findPiece(sources[i]);
        if (p->material != material) {
            return fail<PieceId>("Merged pieces must share the same material (S3O meshes support a single material)");
        }
    }

    if (targetParent == kInvalidPiece) targetParent = model.findPiece(sources.front())->parent;
    const Piece* target = model.findPiece(targetParent);
    if (!target) return fail<PieceId>("Target parent piece not found");
    if (target->locked) return fail<PieceId>("Target parent piece is locked");
    for (PieceId sourceId : sources) {
        if (targetParent == sourceId || isDescendantOf(model, targetParent, sourceId)) {
            return fail<PieceId>("Target parent cannot be one of the merged pieces or their descendant");
        }
    }

    size_t totalVertices = 0;
    size_t totalIndices = 0;
    for (PieceId sourceId : sources) {
        const Piece* p = model.findPiece(sourceId);
        if (!detail::isValidMesh(p->mesh)) {
            return fail<PieceId>("Piece '" + p->name + "' has invalid mesh data");
        }
        totalVertices += p->mesh.vertices.size();
        totalIndices += p->mesh.indices.size();
    }

    Mat4 targetInv;
    if (!detail::safeInverse4(worldMatrix(model, targetParent), targetInv)) {
        return fail<PieceId>("Target parent transform is singular and cannot be inverted");
    }

    constexpr uint64_t kMaxIndex = static_cast<uint64_t>(std::numeric_limits<uint32_t>::max());
    Mesh merged;
    merged.vertices.reserve(totalVertices);
    merged.indices.reserve(totalIndices);
    for (PieceId sourceId : sources) {
        const Piece* p = model.findPiece(sourceId);
        const Mat4 world = targetInv * worldMatrix(model, sourceId);
        if (!detail::isFiniteMat4(world)) return fail<PieceId>("Source piece transform is not finite");
        const Mat3 linear(world);
        const float det = glm::determinant(linear);
        Mat3 linearInv;
        if (!detail::safeInverse3(linear, linearInv)) {
            return fail<PieceId>("Source piece transform is singular and cannot be merged");
        }
        const Mat3 normalMat = glm::transpose(linearInv);

        const uint64_t base = static_cast<uint64_t>(merged.vertices.size());
        if (base + static_cast<uint64_t>(p->mesh.vertices.size()) > kMaxIndex + 1) {
            return fail<PieceId>("Merged mesh exceeds vertex index range");
        }
        for (const Vertex& v : p->mesh.vertices) {
            const Vec3 position(world * Vec4(v.position, 1.0f));
            const Vec3 transformedNormal = normalMat * v.normal;
            if (!isFinite(position) || !isFinite(transformedNormal)) {
                return fail<PieceId>("Merged geometry contains non-finite values");
            }
            const float len = glm::length(transformedNormal);
            Vertex nv;
            nv.position = position;
            nv.normal = (std::isfinite(len) && len > 1e-12f)
                            ? transformedNormal / len
                            : Vec3(0.0f, 1.0f, 0.0f);
            nv.uv = v.uv;
            merged.vertices.push_back(nv);
        }
        const bool flip = det < 0.0f;
        for (size_t t = 0; t + 2 < p->mesh.indices.size(); t += 3) {
            const uint64_t ia = base + p->mesh.indices[t];
            const uint64_t ib = base + p->mesh.indices[t + 1];
            const uint64_t ic = base + p->mesh.indices[t + 2];
            if (ia > kMaxIndex || ib > kMaxIndex || ic > kMaxIndex) {
                return fail<PieceId>("Merged mesh exceeds vertex index range");
            }
            merged.indices.push_back(static_cast<uint32_t>(ia));
            if (flip) {
                merged.indices.push_back(static_cast<uint32_t>(ic));
                merged.indices.push_back(static_cast<uint32_t>(ib));
            } else {
                merged.indices.push_back(static_cast<uint32_t>(ib));
                merged.indices.push_back(static_cast<uint32_t>(ic));
            }
        }
    }

    const Piece* firstSource = model.findPiece(sources.front());
    const std::string nameBase = resultName.empty() ? (firstSource->name + "_merged") : resultName;
    const std::string finalName = uniquePieceName(model, nameBase);

    // Plan world-preserving reparenting of direct children of all sources.
    std::vector<PieceId> movingChildren;
    std::unordered_set<PieceId> movingChildSet;
    for (PieceId sourceId : sources) {
        const Piece* source = model.findPiece(sourceId);
        for (PieceId childId : source->children) {
            if (sourceSet.count(childId) != 0) continue;
            if (!movingChildSet.insert(childId).second) continue;
            const Piece* child = model.findPiece(childId);
            if (!child) continue; // Dangling reference disappears with its source.
            if (child->locked) {
                return fail<PieceId>("Cannot merge: child piece '" + child->name +
                                     "' is locked; unlock child pieces first");
            }
            movingChildren.push_back(childId);
        }
    }

    struct ChildMove {
        PieceId id;
        Transform transform;
    };
    std::vector<ChildMove> childMoves;
    childMoves.reserve(movingChildren.size());
    for (PieceId childId : movingChildren) {
        const Piece* child = model.findPiece(childId);
        const Mat4 childLocal = targetInv * worldMatrix(model, childId);
        Transform decomposed;
        if (!detail::decomposeStrict(childLocal, decomposed)) {
            return fail<PieceId>("Cannot preserve world transform of child piece '" + child->name +
                                 "' while merging");
        }
        childMoves.push_back({childId, decomposed});
    }

    const PieceId mergedId = model.nextPieceId;
    Piece mergedPiece;
    mergedPiece.id = mergedId;
    mergedPiece.name = finalName;
    mergedPiece.parent = targetParent;
    mergedPiece.transform = Transform{};
    mergedPiece.mesh = std::move(merged);
    mergedPiece.material = material;
    mergedPiece.collision = firstSource->collision;
    mergedPiece.visible = true;
    mergedPiece.locked = false;
    mergedPiece.marker = false;

    // Commit (all fallible work is complete).
    for (const ChildMove& move : childMoves) {
        if (Piece* child = model.findPiece(move.id)) {
            child->transform = move.transform;
            child->parent = targetParent;
        }
    }
    for (Piece& p : model.pieces) {
        if (sourceSet.count(p.id) != 0) continue;
        std::vector<PieceId>& children = p.children;
        children.erase(std::remove_if(children.begin(), children.end(),
                                      [&](PieceId childId) {
                                          return sourceSet.count(childId) != 0 ||
                                                 movingChildSet.count(childId) != 0;
                                      }),
                       children.end());
    }
    if (Piece* targetPiece = model.findPiece(targetParent)) {
        targetPiece->children.insert(targetPiece->children.end(), movingChildren.begin(),
                                     movingChildren.end());
        targetPiece->children.push_back(mergedId);
    }
    model.pieces.erase(std::remove_if(model.pieces.begin(), model.pieces.end(),
                                      [&](const Piece& p) { return sourceSet.count(p.id) != 0; }),
                       model.pieces.end());
    model.pieces.push_back(std::move(mergedPiece));
    model.nextPieceId = mergedId + 1;
    sanitizeAnimationsAfterRemoval(model);
    return Result<PieceId>::success(mergedId);
}

Result<std::vector<PieceId>> splitPieceByLooseParts(Model& model, PieceId id) {
    const Piece* piece = model.findPiece(id);
    if (!piece) return fail<std::vector<PieceId>>("Piece not found");
    if (piece->locked) return fail<std::vector<PieceId>>("Piece is locked");
    if (piece->parent == kInvalidPiece) return fail<std::vector<PieceId>>("Cannot split the root piece");
    const Piece* parentPiece = model.findPiece(piece->parent);
    if (!parentPiece) return fail<std::vector<PieceId>>("Parent piece not found");
    if (parentPiece->locked) return fail<std::vector<PieceId>>("Parent piece is locked");
    if (piece->mesh.empty()) return fail<std::vector<PieceId>>("Piece has no geometry to split");
    if (!detail::isValidMesh(piece->mesh)) {
        return fail<std::vector<PieceId>>("Piece mesh data is invalid");
    }

    const Mesh& mesh = piece->mesh;
    const size_t triangleCount = mesh.indices.size() / 3;
    DisjointSet dsu(mesh.vertices.size());
    for (size_t t = 0; t < triangleCount; ++t) {
        const size_t a = mesh.indices[t * 3];
        const size_t b = mesh.indices[t * 3 + 1];
        const size_t c = mesh.indices[t * 3 + 2];
        dsu.unite(a, b);
        dsu.unite(a, c);
    }

    // Components are ordered by their smallest triangle index (the component
    // containing triangle 0 stays in the original piece).
    std::vector<std::vector<size_t>> componentTriangles;
    std::unordered_map<size_t, size_t> rootToComponent;
    for (size_t t = 0; t < triangleCount; ++t) {
        const size_t root = dsu.find(static_cast<size_t>(mesh.indices[t * 3]));
        const auto it = rootToComponent.find(root);
        size_t component = 0;
        if (it == rootToComponent.end()) {
            component = componentTriangles.size();
            rootToComponent.emplace(root, component);
            componentTriangles.emplace_back();
        } else {
            component = it->second;
        }
        componentTriangles[component].push_back(t);
    }
    if (componentTriangles.size() <= 1) {
        return fail<std::vector<PieceId>>("Piece geometry is already a single connected part");
    }

    std::vector<Mesh> meshes;
    meshes.reserve(componentTriangles.size());
    std::vector<uint32_t> remap(mesh.vertices.size(),
                                std::numeric_limits<uint32_t>::max());
    for (const std::vector<size_t>& triangles : componentTriangles) {
        std::vector<uint32_t> used;
        used.reserve(triangles.size() * 3);
        for (size_t t : triangles) {
            used.push_back(mesh.indices[t * 3]);
            used.push_back(mesh.indices[t * 3 + 1]);
            used.push_back(mesh.indices[t * 3 + 2]);
        }
        std::sort(used.begin(), used.end());
        used.erase(std::unique(used.begin(), used.end()), used.end());

        Mesh componentMesh;
        componentMesh.vertices.reserve(used.size());
        componentMesh.indices.reserve(triangles.size() * 3);
        for (uint32_t oldIndex : used) {
            remap[oldIndex] = static_cast<uint32_t>(componentMesh.vertices.size());
            componentMesh.vertices.push_back(mesh.vertices[oldIndex]);
        }
        for (size_t t : triangles) {
            componentMesh.indices.push_back(remap[mesh.indices[t * 3]]);
            componentMesh.indices.push_back(remap[mesh.indices[t * 3 + 1]]);
            componentMesh.indices.push_back(remap[mesh.indices[t * 3 + 2]]);
        }
        for (uint32_t oldIndex : used) {
            remap[oldIndex] = std::numeric_limits<uint32_t>::max();
        }
        meshes.push_back(std::move(componentMesh));
    }

    std::unordered_set<std::string> taken = takenPieceNames(model);
    const std::string originalName = piece->name;
    const Transform originalTransform = piece->transform;
    const int originalMaterial = piece->material;
    const CollisionVolume originalCollision = piece->collision;
    const bool originalVisible = piece->visible;
    const PieceId parentId = piece->parent;

    PieceId nextId = model.nextPieceId;
    std::vector<PieceId> newIds;
    std::vector<Piece> newPieces;
    newIds.reserve(meshes.size() - 1);
    newPieces.reserve(meshes.size() - 1);
    for (size_t ci = 1; ci < meshes.size(); ++ci) {
        Piece newPiece;
        newPiece.id = nextId++;
        newPiece.name = uniqueNameFromTaken(
            taken, originalName + "_part" + std::to_string(static_cast<uint64_t>(ci) + 1));
        newPiece.parent = parentId;
        newPiece.transform = originalTransform;
        newPiece.mesh = std::move(meshes[ci]);
        newPiece.material = originalMaterial;
        newPiece.collision = originalCollision;
        newPiece.visible = originalVisible;
        newPiece.locked = false;
        newPiece.marker = false;
        newIds.push_back(newPiece.id);
        newPieces.push_back(std::move(newPiece));
    }

    // Commit.
    Piece* original = model.findPiece(id);
    original->mesh = std::move(meshes.front());
    Piece* parent = model.findPiece(parentId);
    auto insertPos = std::find(parent->children.begin(), parent->children.end(), id);
    if (insertPos != parent->children.end()) ++insertPos;
    parent->children.insert(insertPos, newIds.begin(), newIds.end());
    for (Piece& newPiece : newPieces) model.pieces.push_back(std::move(newPiece));
    model.nextPieceId = nextId;
    return Result<std::vector<PieceId>>::success(newIds);
}

} // namespace rme
