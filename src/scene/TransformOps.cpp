#include "scene/TransformOps.h"

#include "core/Geometry.h"
#include "core/Transform.h"
#include "scene/SceneInternal.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace rme {

namespace {

void setError(std::string* error, const std::string& message) {
    if (error) *error = message;
}

bool normalizeSelection(const Model& model, const std::vector<PieceId>& ids,
                        std::vector<PieceId>& selected, std::string* error) {
    selected.clear();
    if (ids.empty()) {
        setError(error, "No pieces selected");
        return false;
    }
    std::unordered_set<PieceId> seen;
    seen.reserve(ids.size() * 2 + 1);
    selected.reserve(ids.size());
    for (PieceId id : ids) {
        if (!seen.insert(id).second) continue;
        const Piece* piece = model.findPiece(id);
        if (!piece) {
            setError(error, "Piece " + std::to_string(id) + " not found");
            selected.clear();
            return false;
        }
        if (piece->locked) {
            setError(error, "Piece '" + piece->name + "' is locked");
            selected.clear();
            return false;
        }
        selected.push_back(id);
    }
    if (selected.empty()) {
        setError(error, "No pieces selected");
        return false;
    }
    return true;
}

bool pivotPresetTarget(const Model& model, PieceId id, PivotPreset preset, Vec3& target) {
    switch (preset) {
    case PivotPreset::GeometryCenter:
        target = pieceGeometryCenterWorld(model, id);
        return isFinite(target);
    case PivotPreset::BoundsCenter:
        target = pieceBoundsCenterWorld(model, id);
        return isFinite(target);
    case PivotPreset::ParentOrigin:
        target = pieceParentOriginWorld(model, id);
        return isFinite(target);
    case PivotPreset::WorldOrigin:
        target = Vec3(0.0f);
        return true;
    }
    return false;
}

Vec3 vec3FromColumn(const Mat4& m) {
    return Vec3(m[3]);
}

Mat4 pivotTransform(const Vec3& center, const Mat4& rotation) {
    return glm::translate(Mat4(1.0f), center) * rotation *
           glm::translate(Mat4(1.0f), -center);
}

using DesiredWorldFn =
    std::function<bool(PieceId, const Mat4& oldWorld, Mat4& desiredWorld, std::string& error)>;

bool computeSelectionTransforms(const Model& model, const std::vector<PieceId>& selection,
                                const DesiredWorldFn& desiredFn,
                                std::vector<PieceTransformChange>& out, std::string* error) {
    out.clear();
    const std::vector<PieceId> order = preorderPieces(model);
    if (order.empty()) {
        setError(error, "Model root piece is missing");
        return false;
    }

    std::unordered_set<PieceId> reachable;
    reachable.reserve(order.size() * 2 + 1);
    for (PieceId id : order) reachable.insert(id);
    for (PieceId id : selection) {
        if (reachable.count(id) == 0) {
            setError(error, "Piece " + std::to_string(id) + " is not reachable from the root");
            out.clear();
            return false;
        }
    }

    std::unordered_set<PieceId> selectedSet(selection.begin(), selection.end());
    std::unordered_map<PieceId, Mat4> oldWorlds;
    oldWorlds.reserve(order.size() * 2 + 1);
    for (PieceId id : order) {
        const Mat4 w = worldMatrix(model, id);
        if (!detail::isFiniteMat4(w)) {
            setError(error, "World transform of piece " + std::to_string(id) + " is not finite");
            out.clear();
            return false;
        }
        oldWorlds.emplace(id, w);
    }

    std::unordered_map<PieceId, Mat4> newWorlds;
    newWorlds.reserve(order.size() * 2 + 1);
    out.reserve(selection.size());

    for (PieceId id : order) {
        const Piece* piece = model.findPiece(id);
        if (!piece) continue;
        Mat4 parentNew(1.0f);
        const bool hasParent = piece->parent != kInvalidPiece;
        if (hasParent) {
            const auto parentIt = newWorlds.find(piece->parent);
            if (parentIt == newWorlds.end()) {
                setError(error, "Parent of piece " + std::to_string(id) + " is not reachable");
                out.clear();
                return false;
            }
            parentNew = parentIt->second;
        }

        const auto oldIt = oldWorlds.find(id);
        if (oldIt == oldWorlds.end()) {
            setError(error, "World transform of piece " + std::to_string(id) + " is missing");
            out.clear();
            return false;
        }

        if (selectedSet.count(id) != 0) {
            Mat4 desired(1.0f);
            std::string desiredError;
            if (!desiredFn(id, oldIt->second, desired, desiredError)) {
                setError(error, desiredError.empty() ? "Cannot compute transformed world matrix" :
                                                       desiredError);
                out.clear();
                return false;
            }
            if (!detail::isFiniteMat4(desired)) {
                setError(error, "Transformed world matrix of piece " + std::to_string(id) +
                                    " is not finite");
                out.clear();
                return false;
            }
            Mat4 localNew;
            if (!hasParent) {
                localNew = desired;
            } else {
                Mat4 parentInv;
                if (!detail::safeInverse4(parentNew, parentInv)) {
                    setError(error, "Parent world transform of piece '" + piece->name +
                                        "' is singular");
                    out.clear();
                    return false;
                }
                localNew = parentInv * desired;
            }
            if (!detail::isFiniteMat4(localNew)) {
                setError(error, "Local transform of piece '" + piece->name + "' is not finite");
                out.clear();
                return false;
            }
            Transform decomposed;
            if (!detail::decomposeStrict(localNew, decomposed)) {
                setError(error, "Cannot represent transform of piece '" + piece->name +
                                    "' (shear or invalid scale)");
                out.clear();
                return false;
            }
            newWorlds.emplace(id, desired);
            out.push_back({id, decomposed});
        } else {
            const Mat4 w = parentNew * localMatrix(*piece);
            if (!detail::isFiniteMat4(w)) {
                setError(error, "World transform of piece " + std::to_string(id) + " is not finite");
                out.clear();
                return false;
            }
            newWorlds.emplace(id, w);
        }
    }
    return true;
}

std::vector<PieceId> existingSelectionIds(const Model& model, const std::vector<PieceId>& ids) {
    std::vector<PieceId> valid;
    std::unordered_set<PieceId> seen;
    seen.reserve(ids.size() * 2 + 1);
    valid.reserve(ids.size());
    for (PieceId id : ids) {
        if (!seen.insert(id).second) continue;
        if (model.findPiece(id)) valid.push_back(id);
    }
    return valid;
}

bool finiteBounds(const BoundingBox& bounds) {
    if (!bounds.valid) return false;
    if (!isFinite(bounds.min) || !isFinite(bounds.max)) return false;
    return isFinite(bounds.center()) && isFinite(bounds.size());
}

} // namespace

bool setPiecePosition(Model& model, PieceId id, const Vec3& position) {
    Piece* piece = model.findPiece(id);
    if (!piece || piece->locked) return false;
    if (!isFinite(position)) return false;
    piece->transform.position = position;
    return true;
}

bool setPieceRotationEuler(Model& model, PieceId id, const Vec3& eulerDegrees) {
    Piece* piece = model.findPiece(id);
    if (!piece || piece->locked) return false;
    if (!isFinite(eulerDegrees)) return false;
    const Quat rotation = fromEulerDegrees(eulerDegrees);
    if (!isFinite(rotation) || glm::length(rotation) < 1e-8f) return false;
    piece->transform.rotation = rotation;
    return true;
}

bool setPieceScale(Model& model, PieceId id, const Vec3& scale) {
    Piece* piece = model.findPiece(id);
    if (!piece || piece->locked) return false;
    if (!isFinite(scale)) return false;
    if (scale.x == 0.0f || scale.y == 0.0f || scale.z == 0.0f) return false;
    piece->transform.scale = scale;
    return true;
}

bool setPieceTransform(Model& model, PieceId id, const Transform& transform) {
    Piece* piece = model.findPiece(id);
    if (!piece || piece->locked) return false;
    Transform normalized = transform;
    if (!detail::normalizeTransform(normalized)) return false;
    piece->transform = normalized;
    return true;
}

bool resetPieceTransform(Model& model, PieceId id) {
    Piece* piece = model.findPiece(id);
    if (!piece || piece->locked) return false;
    piece->transform = Transform{};
    return true;
}

TransformEditResult applyPieceTransform(Model& model, PieceId id) {
    Piece* piece = model.findPiece(id);
    if (!piece) return {false, "Piece not found"};
    if (piece->locked) return {false, "Piece is locked"};

    Transform current = piece->transform;
    if (!detail::normalizeTransform(current)) {
        return {false, "Piece transform is invalid (non-finite values, zero scale or invalid rotation)"};
    }
    if (!detail::isValidMesh(piece->mesh)) return {false, "Piece mesh data is invalid"};

    const Mat4 local = transformMatrix(current);
    const Mat3 linear(local);
    const float det = glm::determinant(linear);
    Mat3 linearInv;
    if (!std::isfinite(det) || std::fabs(det) < 1e-12f || !detail::safeInverse3(linear, linearInv)) {
        return {false, "Piece scale is singular and cannot be applied"};
    }
    const Mat3 normalMatrix = glm::transpose(linearInv);
    if (!detail::isFiniteMat3(normalMatrix)) {
        return {false, "Piece transform produced a non-finite normal matrix"};
    }

    Mesh baked = piece->mesh;
    for (Vertex& v : baked.vertices) {
        const Vec3 position = linear * v.position;
        const Vec3 normal = normalMatrix * v.normal;
        if (!isFinite(position) || !isFinite(normal)) {
            return {false, "Baking the piece transform produced non-finite geometry"};
        }
        const float len = glm::length(normal);
        v.position = position;
        v.normal = (std::isfinite(len) && len > 1e-12f) ? normal / len
                                                         : Vec3(0.0f, 1.0f, 0.0f);
    }
    const Vec3 restOrigin = linear * piece->restOriginLocal;
    if (!isFinite(restOrigin)) {
        return {false, "Baking the piece transform produced a non-finite rest origin"};
    }
    if (det < 0.0f) {
        for (size_t t = 0; t + 2 < baked.indices.size(); t += 3) {
            std::swap(baked.indices[t + 1], baked.indices[t + 2]);
        }
    }

    // Direct children keep their world transforms after the parent's rotation
    // and scale are reset. Refuse to touch locked children.
    struct PendingChild {
        PieceId id;
        Transform transform;
    };
    std::vector<PendingChild> pendingChildren;
    std::unordered_set<PieceId> seenChildren;
    std::vector<PieceId> childIds;
    childIds.reserve(piece->children.size());
    for (PieceId childId : piece->children) {
        if (!seenChildren.insert(childId).second) continue;
        const Piece* child = model.findPiece(childId);
        if (!child) continue;
        if (child->locked) {
            return {false, "Cannot apply transform while child piece '" + child->name +
                               "' is locked; unlock child pieces first"};
        }
        childIds.push_back(childId);
    }

    if (!childIds.empty()) {
        const Mat4 newParentWorld = parentWorldMatrix(model, id);
        if (!detail::isFiniteMat4(newParentWorld)) {
            return {false, "Parent transform is not finite"};
        }
        const Mat4 newPieceWorld =
            newParentWorld * glm::translate(Mat4(1.0f), current.position);
        Mat4 newPieceWorldInv;
        if (!detail::safeInverse4(newPieceWorld, newPieceWorldInv)) {
            return {false, "Cannot preserve child transforms: resulting piece transform is singular"};
        }
        pendingChildren.reserve(childIds.size());
        for (PieceId childId : childIds) {
            const Piece* child = model.findPiece(childId);
            const Mat4 childLocal = newPieceWorldInv * worldMatrix(model, childId);
            Transform decomposed;
            if (!detail::decomposeStrict(childLocal, decomposed)) {
                return {false, "Cannot preserve world transform of child piece '" + child->name +
                                   "' (shear or invalid scale)"};
            }
            pendingChildren.push_back({childId, decomposed});
        }
    }

    // Commit.
    piece->mesh = std::move(baked);
    piece->restOriginLocal = restOrigin;
    piece->transform.position = current.position;
    piece->transform.rotation = Quat(1.0f, 0.0f, 0.0f, 0.0f);
    piece->transform.scale = Vec3(1.0f, 1.0f, 1.0f);
    for (const PendingChild& pending : pendingChildren) {
        if (Piece* child = model.findPiece(pending.id)) child->transform = pending.transform;
    }
    return {true, {}};
}

bool setWorldPivotKeepGeometry(Model& model, PieceId id, const Vec3& newWorldPivot) {
    Piece* piece = model.findPiece(id);
    if (!piece || piece->locked) return false;
    if (!isFinite(newWorldPivot)) return false;

    Transform current = piece->transform;
    if (!detail::normalizeTransform(current)) return false;
    if (!detail::isValidMesh(piece->mesh)) return false;

    Mat4 parentInv;
    if (!detail::safeInverse4(parentWorldMatrix(model, id), parentInv)) return false;
    const Vec4 newPosH = parentInv * Vec4(newWorldPivot, 1.0f);
    if (!std::isfinite(newPosH.x) || !std::isfinite(newPosH.y) || !std::isfinite(newPosH.z) ||
        !std::isfinite(newPosH.w) || std::fabs(newPosH.w) < 1e-12f) {
        return false;
    }
    const Vec3 newPosition = Vec3(newPosH.x, newPosH.y, newPosH.z) / newPosH.w;
    if (!isFinite(newPosition)) return false;

    const Mat3 linear = Mat3(transformMatrix(current));
    Mat3 linearInv;
    if (!detail::safeInverse3(linear, linearInv)) return false;
    const Vec3 deltaLocal = linearInv * (current.position - newPosition);
    if (!isFinite(deltaLocal)) return false;

    Mesh updated = piece->mesh;
    for (Vertex& v : updated.vertices) {
        v.position += deltaLocal;
        if (!isFinite(v.position)) return false;
    }

    const Vec3 newRestOrigin = piece->restOriginLocal + deltaLocal;
    if (!isFinite(newRestOrigin)) return false;

    CollisionVolume updatedCollision = piece->collision;
    if (isFinite(updatedCollision.offsets)) {
        updatedCollision.offsets += deltaLocal;
        if (!isFinite(updatedCollision.offsets)) return false;
    }

    struct PendingChild {
        PieceId id;
        Vec3 position;
    };
    std::vector<PendingChild> pendingChildren;
    std::unordered_set<PieceId> seenChildren;
    seenChildren.reserve(piece->children.size() * 2 + 1);
    pendingChildren.reserve(piece->children.size());
    for (PieceId childId : piece->children) {
        if (!seenChildren.insert(childId).second) continue;
        if (childId == id) continue;
        const Piece* child = model.findPiece(childId);
        if (!child) continue;
        if (child->locked) return false;
        const Vec3 childPosition = child->transform.position + deltaLocal;
        if (!isFinite(childPosition)) return false;
        pendingChildren.push_back({childId, childPosition});
    }

    // Commit after all fallible validation has succeeded.
    piece->mesh = std::move(updated);
    piece->restOriginLocal = newRestOrigin;
    piece->collision = updatedCollision;
    piece->transform.position = newPosition;
    for (const PendingChild& pending : pendingChildren) {
        if (Piece* child = model.findPiece(pending.id)) {
            child->transform.position = pending.position;
        }
    }
    return true;
}

bool movePivotKeepGeometry(Model& model, PieceId id, const Vec3& worldDelta) {
    if (!isFinite(worldDelta)) return false;
    const Piece* piece = model.findPiece(id);
    if (!piece || piece->locked) return false;
    const Vec3 current = worldPivot(model, id);
    if (!isFinite(current)) return false;
    const Vec3 target = current + worldDelta;
    if (!isFinite(target)) return false;
    return setWorldPivotKeepGeometry(model, id, target);
}

Vec3 pieceGeometryCenterWorld(const Model& model, PieceId id) {
    const Piece* piece = model.findPiece(id);
    if (!piece) return Vec3(0.0f);
    const Mat4 world = worldMatrix(model, id);
    const Mesh& mesh = piece->mesh;

    Vec3 weightedSum(0.0f);
    double totalWeight = 0.0;
    for (size_t t = 0; t + 2 < mesh.indices.size(); t += 3) {
        const uint32_t i0 = mesh.indices[t];
        const uint32_t i1 = mesh.indices[t + 1];
        const uint32_t i2 = mesh.indices[t + 2];
        if (i0 >= mesh.vertices.size() || i1 >= mesh.vertices.size() ||
            i2 >= mesh.vertices.size()) {
            continue;
        }
        const Vec3& a = mesh.vertices[i0].position;
        const Vec3& b = mesh.vertices[i1].position;
        const Vec3& c = mesh.vertices[i2].position;
        if (!isFinite(a) || !isFinite(b) || !isFinite(c)) continue;
        const Vec3 cross = glm::cross(b - a, c - a);
        if (!isFinite(cross)) continue;
        const float weight = glm::length(cross); // twice triangle area
        if (!(weight > 1e-20f)) continue;
        weightedSum += ((a + b + c) / 3.0f) * weight;
        totalWeight += static_cast<double>(weight);
    }

    Vec3 localCenter(0.0f);
    bool haveCenter = false;
    if (totalWeight > 1e-12) {
        localCenter = weightedSum / static_cast<float>(totalWeight);
        haveCenter = isFinite(localCenter);
    }
    if (!haveCenter) {
        Vec3 vertexSum(0.0f);
        size_t count = 0;
        for (const Vertex& v : mesh.vertices) {
            if (!isFinite(v.position)) continue;
            vertexSum += v.position;
            ++count;
        }
        if (count > 0) {
            localCenter = vertexSum / static_cast<float>(count);
            haveCenter = isFinite(localCenter);
        }
    }
    if (!haveCenter) return worldPivot(model, id);

    const Vec3 result(world * Vec4(localCenter, 1.0f));
    if (isFinite(result)) return result;
    return worldPivot(model, id);
}

Vec3 pieceBoundsCenterWorld(const Model& model, PieceId id) {
    const Piece* piece = model.findPiece(id);
    if (!piece) return Vec3(0.0f);
    const BoundingBox bounds = localBounds(piece->mesh);
    if (bounds.valid && isFinite(bounds.center())) {
        const Vec3 result(worldMatrix(model, id) * Vec4(bounds.center(), 1.0f));
        if (isFinite(result)) return result;
    }
    return worldPivot(model, id);
}

Vec3 pieceParentOriginWorld(const Model& model, PieceId id) {
    const Piece* piece = model.findPiece(id);
    if (!piece) return Vec3(0.0f);
    if (piece->parent == kInvalidPiece) return Vec3(0.0f);
    const Vec3 result(parentWorldMatrix(model, id) * Vec4(0.0f, 0.0f, 0.0f, 1.0f));
    return isFinite(result) ? result : Vec3(0.0f);
}

bool applyPivotPreset(Model& model, PieceId id, PivotPreset preset) {
    const Piece* piece = model.findPiece(id);
    if (!piece || piece->locked) return false;
    Vec3 target(0.0f);
    if (!pivotPresetTarget(model, id, preset, target)) return false;
    return setWorldPivotKeepGeometry(model, id, target);
}

bool resetPivot(Model& model, PieceId id) {
    const Piece* piece = model.findPiece(id);
    if (!piece || piece->locked) return false;
    if (!isFinite(piece->restOriginLocal)) return false;
    const Vec3 target(worldMatrix(model, id) * Vec4(piece->restOriginLocal, 1.0f));
    if (!isFinite(target)) return false;
    return setWorldPivotKeepGeometry(model, id, target);
}

bool setPivotToVertex(Model& model, PieceId id, uint32_t vertexIndex) {
    const Piece* piece = model.findPiece(id);
    if (!piece || piece->locked) return false;
    if (vertexIndex >= piece->mesh.vertices.size()) return false;
    const Vec3& localPosition = piece->mesh.vertices[vertexIndex].position;
    if (!isFinite(localPosition)) return false;
    const Vec3 target(worldMatrix(model, id) * Vec4(localPosition, 1.0f));
    if (!isFinite(target)) return false;
    return setWorldPivotKeepGeometry(model, id, target);
}

bool movePivotsKeepGeometry(Model& model, const std::vector<PieceId>& ids,
                            const Vec3& worldDelta) {
    if (!isFinite(worldDelta)) return false;
    std::vector<PieceId> selected;
    if (!normalizeSelection(model, ids, selected, nullptr)) return false;
    std::vector<Vec3> targets;
    targets.reserve(selected.size());
    for (PieceId id : selected) {
        const Vec3 current = worldPivot(model, id);
        if (!isFinite(current)) return false;
        const Vec3 target = current + worldDelta;
        if (!isFinite(target)) return false;
        targets.push_back(target);
    }
    Model working = model;
    for (size_t i = 0; i < selected.size(); ++i) {
        if (!setWorldPivotKeepGeometry(working, selected[i], targets[i])) return false;
    }
    model = std::move(working);
    return true;
}

bool applyPivotPresetToPieces(Model& model, const std::vector<PieceId>& ids, PivotPreset preset) {
    std::vector<PieceId> selected;
    if (!normalizeSelection(model, ids, selected, nullptr)) return false;
    std::vector<Vec3> targets;
    targets.reserve(selected.size());
    for (PieceId id : selected) {
        Vec3 target(0.0f);
        if (!pivotPresetTarget(model, id, preset, target)) return false;
        targets.push_back(target);
    }
    Model working = model;
    for (size_t i = 0; i < selected.size(); ++i) {
        if (!setWorldPivotKeepGeometry(working, selected[i], targets[i])) return false;
    }
    model = std::move(working);
    return true;
}

Vec3 selectionRotationCenter(const Model& model, const std::vector<PieceId>& ids, PieceId active,
                             RotationMode mode) {
    const std::vector<PieceId> valid = existingSelectionIds(model, ids);
    if (valid.empty()) return Vec3(0.0f);
    switch (mode) {
    case RotationMode::WorldOrigin:
        return Vec3(0.0f);
    case RotationMode::MedianPoint: {
        Vec3 sum(0.0f);
        for (PieceId id : valid) sum += worldPivot(model, id);
        const Vec3 center = sum / static_cast<float>(valid.size());
        return isFinite(center) ? center : Vec3(0.0f);
    }
    case RotationMode::ActiveObject:
    case RotationMode::IndividualOrigins: {
        PieceId chosen = kInvalidPiece;
        if (active != kInvalidPiece &&
            std::find(valid.begin(), valid.end(), active) != valid.end()) {
            chosen = active;
        } else {
            chosen = valid.front();
        }
        const Vec3 pivot = worldPivot(model, chosen);
        return isFinite(pivot) ? pivot : Vec3(0.0f);
    }
    }
    return Vec3(0.0f);
}

bool computeSelectionMove(const Model& model, const std::vector<PieceId>& ids,
                          const Vec3& worldDelta, std::vector<PieceTransformChange>& out,
                          std::string* error) {
    out.clear();
    setError(error, "");
    if (!isFinite(worldDelta)) {
        setError(error, "World move delta is not finite");
        return false;
    }
    std::vector<PieceId> selected;
    if (!normalizeSelection(model, ids, selected, error)) return false;
    const Mat4 delta = glm::translate(Mat4(1.0f), worldDelta);
    return computeSelectionTransforms(
        model, selected,
        [&delta](PieceId, const Mat4& oldWorld, Mat4& desiredWorld, std::string& errorText) {
            desiredWorld = delta * oldWorld;
            if (!detail::isFiniteMat4(desiredWorld)) {
                errorText = "Moved world matrix is not finite";
                return false;
            }
            return true;
        },
        out, error);
}

bool computeSelectionRotate(const Model& model, const std::vector<PieceId>& ids, PieceId active,
                            RotationMode mode, const Vec3& worldAxis, float angleRadians,
                            std::vector<PieceTransformChange>& out, std::string* error) {
    out.clear();
    setError(error, "");
    std::vector<PieceId> selected;
    if (!normalizeSelection(model, ids, selected, error)) return false;
    if (!std::isfinite(angleRadians)) {
        setError(error, "Rotation angle is not finite");
        return false;
    }
    if (!isFinite(worldAxis)) {
        setError(error, "Rotation axis is not finite");
        return false;
    }
    const float axisLength = glm::length(worldAxis);
    if (!std::isfinite(axisLength) || axisLength < 1e-8f) {
        setError(error, "Rotation axis is degenerate");
        return false;
    }
    const Vec3 axis = worldAxis / axisLength;
    Quat rotationQuat = glm::angleAxis(angleRadians, axis);
    if (!isFinite(rotationQuat)) {
        setError(error, "Rotation quaternion is not finite");
        return false;
    }
    const float qLen = glm::length(rotationQuat);
    if (!std::isfinite(qLen) || qLen < 1e-8f) {
        setError(error, "Rotation quaternion is invalid");
        return false;
    }
    rotationQuat /= qLen;
    const Mat4 rotation = glm::mat4_cast(rotationQuat);
    if (!detail::isFiniteMat4(rotation)) {
        setError(error, "Rotation matrix is not finite");
        return false;
    }

    Vec3 center(0.0f);
    if (mode != RotationMode::IndividualOrigins) {
        center = selectionRotationCenter(model, selected, active, mode);
        if (!isFinite(center)) {
            setError(error, "Rotation center is not finite");
            return false;
        }
    }
    const Mat4 sharedTransform =
        mode == RotationMode::IndividualOrigins ? Mat4(1.0f) : pivotTransform(center, rotation);
    if (mode != RotationMode::IndividualOrigins && !detail::isFiniteMat4(sharedTransform)) {
        setError(error, "Rotation transform is not finite");
        return false;
    }

    return computeSelectionTransforms(
        model, selected,
        [&](PieceId, const Mat4& oldWorld, Mat4& desiredWorld, std::string& errorText) {
            if (mode == RotationMode::IndividualOrigins) {
                const Vec3 pieceCenter = vec3FromColumn(oldWorld);
                const Mat4 localTransform = pivotTransform(pieceCenter, rotation);
                if (!detail::isFiniteMat4(localTransform)) {
                    errorText = "Rotation transform is not finite";
                    return false;
                }
                desiredWorld = localTransform * oldWorld;
            } else {
                desiredWorld = sharedTransform * oldWorld;
            }
            if (!detail::isFiniteMat4(desiredWorld)) {
                errorText = "Rotated world matrix is not finite";
                return false;
            }
            return true;
        },
        out, error);
}

bool computeSelectionScale(const Model& model, const std::vector<PieceId>& ids, const Vec3& center,
                           const Mat3& worldBasis, const Vec3& factors,
                           std::vector<PieceTransformChange>& out, std::string* error) {
    out.clear();
    setError(error, "");
    std::vector<PieceId> selected;
    if (!normalizeSelection(model, ids, selected, error)) return false;
    if (!isFinite(center)) {
        setError(error, "Scale center is not finite");
        return false;
    }
    if (!isFinite(factors)) {
        setError(error, "Scale factors are not finite");
        return false;
    }
    if (factors.x == 0.0f || factors.y == 0.0f || factors.z == 0.0f) {
        setError(error, "Scale factors must be non-zero");
        return false;
    }
    if (!detail::isFiniteMat3(worldBasis)) {
        setError(error, "Scale basis is not finite");
        return false;
    }
    Mat3 basis(1.0f);
    for (int i = 0; i < 3; ++i) {
        const Vec3 column = worldBasis[i];
        const float len = glm::length(column);
        if (!std::isfinite(len) || len < 1e-8f) {
            setError(error, "Scale basis is degenerate");
            return false;
        }
        basis[i] = column / len;
    }
    Mat3 basisInv;
    if (!detail::safeInverse3(basis, basisInv)) {
        setError(error, "Scale basis is singular");
        return false;
    }
    Mat3 diag(0.0f);
    diag[0][0] = factors.x;
    diag[1][1] = factors.y;
    diag[2][2] = factors.z;
    const Mat3 linear = basis * diag * basisInv;
    if (!detail::isFiniteMat3(linear)) {
        setError(error, "Scale transform is not finite");
        return false;
    }
    Mat4 scaleTransform(1.0f);
    for (int c = 0; c < 3; ++c) {
        for (int r = 0; r < 3; ++r) scaleTransform[c][r] = linear[c][r];
    }
    const Vec3 translation = center - linear * center;
    scaleTransform[3] = Vec4(translation, 1.0f);
    if (!detail::isFiniteMat4(scaleTransform)) {
        setError(error, "Scale transform is not finite");
        return false;
    }

    return computeSelectionTransforms(
        model, selected,
        [&scaleTransform](PieceId, const Mat4& oldWorld, Mat4& desiredWorld,
                          std::string& errorText) {
            desiredWorld = scaleTransform * oldWorld;
            if (!detail::isFiniteMat4(desiredWorld)) {
                errorText = "Scaled world matrix is not finite";
                return false;
            }
            return true;
        },
        out, error);
}

bool applyTransformChanges(Model& model, const std::vector<PieceTransformChange>& changes) {
    std::vector<Transform> normalized;
    normalized.reserve(changes.size());
    for (const PieceTransformChange& change : changes) {
        const Piece* piece = model.findPiece(change.id);
        if (!piece || piece->locked) return false;
        Transform t = change.transform;
        if (!detail::normalizeTransform(t)) return false;
        if (!detail::isFiniteMat4(transformMatrix(t))) return false;
        normalized.push_back(t);
    }
    for (size_t i = 0; i < changes.size(); ++i) {
        Piece* piece = model.findPiece(changes[i].id);
        if (!piece) return false;
        piece->transform = normalized[i];
    }
    return true;
}

bool mirrorPieceGeometry(Model& model, PieceId id, Axis axis) {
    Piece* piece = model.findPiece(id);
    if (!piece || piece->locked) return false;
    if (axis != Axis::X && axis != Axis::Y && axis != Axis::Z) return false;
    if (!detail::isValidMesh(piece->mesh)) return false;

    const int component = static_cast<int>(axis);
    Mesh updated = piece->mesh;
    for (Vertex& v : updated.vertices) {
        v.position[component] = -v.position[component];
        v.normal[component] = -v.normal[component];
    }
    Vec3 restOrigin = piece->restOriginLocal;
    restOrigin[component] = -restOrigin[component];
    if (!isFinite(restOrigin)) return false;
    for (size_t t = 0; t + 2 < updated.indices.size(); t += 3) {
        std::swap(updated.indices[t + 1], updated.indices[t + 2]);
    }
    piece->mesh = std::move(updated);
    piece->restOriginLocal = restOrigin;
    return true;
}

bool translateModelWorld(Model& model, const Vec3& worldDelta) {
    if (!isFinite(worldDelta)) return false;

    std::unordered_set<PieceId> existingIds;
    existingIds.reserve(model.pieces.size() * 2 + 1);
    for (const Piece& piece : model.pieces) existingIds.insert(piece.id);

    struct PendingPosition {
        size_t index = 0;
        Vec3 position;
    };
    std::vector<PendingPosition> topLevel;
    topLevel.reserve(model.pieces.size());
    for (size_t i = 0; i < model.pieces.size(); ++i) {
        const Piece& piece = model.pieces[i];
        if (piece.parent != kInvalidPiece && existingIds.count(piece.parent) != 0) continue;
        if (piece.locked) return false;
        const Vec3 position = piece.transform.position + worldDelta;
        if (!isFinite(position)) return false;
        topLevel.push_back({i, position});
    }
    if (topLevel.empty()) return false;

    CollisionVolume newUnitCollision;
    const bool updateUnitCollision = model.unitCollision.enabled();
    if (updateUnitCollision) {
        newUnitCollision = model.unitCollision;
        if (!isFinite(newUnitCollision.offsets)) return false;
        newUnitCollision.offsets += worldDelta;
        if (!isFinite(newUnitCollision.offsets)) return false;
    }

    CollisionVolume newSelectionCollision;
    const bool updateSelectionCollision = model.selectionCollision.enabled();
    if (updateSelectionCollision) {
        newSelectionCollision = model.selectionCollision;
        if (!isFinite(newSelectionCollision.offsets)) return false;
        newSelectionCollision.offsets += worldDelta;
        if (!isFinite(newSelectionCollision.offsets)) return false;
    }

    S3OProperties newS3O = model.s3o;
    if (isFinite(newS3O.mid)) {
        newS3O.mid += worldDelta;
        if (!isFinite(newS3O.mid)) return false;
    }
    if (newS3O.boundsOverride.valid) {
        newS3O.boundsOverride.min += worldDelta;
        newS3O.boundsOverride.max += worldDelta;
        if (!isFinite(newS3O.boundsOverride.min) || !isFinite(newS3O.boundsOverride.max)) {
            return false;
        }
    }

    // Commit after all fallible validation has succeeded.
    for (const PendingPosition& pending : topLevel) {
        model.pieces[pending.index].transform.position = pending.position;
    }
    if (updateUnitCollision) model.unitCollision = newUnitCollision;
    if (updateSelectionCollision) model.selectionCollision = newSelectionCollision;
    model.s3o = newS3O;
    return true;
}

bool centerModelToOrigin(Model& model) {
    const BoundingBox bounds = modelBounds(model, true);
    if (!finiteBounds(bounds)) return false;
    const Vec3 delta = -bounds.center();
    if (!isFinite(delta)) return false;
    return translateModelWorld(model, delta);
}

bool placeModelOnGround(Model& model) {
    const BoundingBox bounds = modelBounds(model, true);
    if (!finiteBounds(bounds)) return false;
    const Vec3 center = bounds.center();
    const Vec3 delta(-center.x, -bounds.min.y, -center.z);
    if (!isFinite(delta)) return false;
    return translateModelWorld(model, delta);
}

bool recalculateModelBoundingBox(Model& model) {
    const BoundingBox bounds = modelBounds(model, true);
    if (!finiteBounds(bounds)) return false;
    const Vec3 mid = bounds.center();
    const float radius = bounds.radiusFrom(mid);
    const float height = bounds.size().y;
    if (!isFinite(mid) || !std::isfinite(radius) || !std::isfinite(height)) return false;
    model.s3o.mid = mid;
    model.s3o.radius = radius;
    model.s3o.height = height;
    if (model.s3o.manualBounds) model.s3o.boundsOverride = bounds;
    return true;
}

} // namespace rme
