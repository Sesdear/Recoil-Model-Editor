#include "renderer/SnapTargets.h"

#include "core/Transform.h"

#include <cmath>
#include <string>
#include <utility>
#include <vector>

namespace rme::renderer {

namespace {

bool isFiniteMat3(const Mat3& m) {
    for (int c = 0; c < 3; ++c) {
        for (int r = 0; r < 3; ++r) {
            if (!std::isfinite(m[c][r])) return false;
        }
    }
    return true;
}

void setError(std::string* error, const std::string& message) {
    if (error) *error = message;
}

} // namespace

bool computeSnappedSelectionMove(const Model& model, const std::vector<PieceId>& ids,
                                 const Vec3& rawWorldDelta, const Mat3& basis,
                                 MoveConstraint constraint, float step,
                                 std::vector<PieceTransformChange>* out,
                                 std::string* error) {
    if (error) error->clear();
    if (!out) {
        setError(error, "Output transform list is null");
        return false;
    }
    if (ids.empty()) {
        setError(error, "No pieces selected");
        return false;
    }
    if (!isFinite(rawWorldDelta)) {
        setError(error, "Raw move delta is not finite");
        return false;
    }
    if (!isFiniteMat3(basis)) {
        setError(error, "Move basis is not finite");
        return false;
    }

    const Vec3 snapped = snapMoveDeltaWorld(rawWorldDelta, basis, constraint, step);
    if (!isFinite(snapped)) {
        setError(error, "Snapped move delta is not finite");
        return false;
    }

    std::vector<PieceTransformChange> changes;
    if (!computeSelectionMove(model, ids, snapped, changes, error)) return false;
    if (changes.empty()) {
        setError(error, "Selection move produced no changes");
        return false;
    }
    *out = std::move(changes);
    return true;
}

bool computeSnappedPivotChanges(const std::vector<PieceId>& ids,
                                const std::unordered_map<PieceId, Vec3>& startPivots,
                                const Vec3& rawWorldDelta, const Mat3& basis,
                                MoveConstraint constraint, float step,
                                std::vector<PiecePivotChange>* out,
                                std::string* error) {
    if (error) error->clear();
    if (!out) {
        setError(error, "Output pivot list is null");
        return false;
    }
    out->clear();
    if (ids.empty()) {
        setError(error, "No pieces selected");
        return false;
    }
    if (!isFinite(rawWorldDelta)) {
        setError(error, "Raw move delta is not finite");
        return false;
    }
    if (!isFiniteMat3(basis)) {
        setError(error, "Move basis is not finite");
        return false;
    }

    const Vec3 snapped = snapMoveDeltaWorld(rawWorldDelta, basis, constraint, step);
    if (!isFinite(snapped)) {
        setError(error, "Snapped move delta is not finite");
        return false;
    }

    std::vector<PiecePivotChange> changes;
    changes.reserve(ids.size());
    for (PieceId id : ids) {
        const auto it = startPivots.find(id);
        if (it == startPivots.end()) {
            setError(error, "Start pivot for piece " + std::to_string(id) + " is missing");
            return false;
        }
        if (!isFinite(it->second)) {
            setError(error, "Start pivot for piece " + std::to_string(id) + " is not finite");
            return false;
        }
        const Vec3 target = it->second + snapped;
        if (!isFinite(target)) {
            setError(error, "Snapped pivot for piece " + std::to_string(id) + " is not finite");
            return false;
        }
        changes.push_back({id, target});
    }
    *out = std::move(changes);
    return true;
}

bool computeSnappedCollisionMove(const CollisionVolume& startVolume, const Vec3& rawWorldDelta,
                                 const Mat3& invOwnerLinear, const Mat3& basis,
                                 MoveConstraint constraint, float step,
                                 CollisionVolume* out, std::string* error) {
    if (error) error->clear();
    if (!out) {
        setError(error, "Output collision volume is null");
        return false;
    }
    if (!startVolume.isFinite()) {
        setError(error, "Start collision volume is not finite");
        return false;
    }
    if (!isFinite(rawWorldDelta)) {
        setError(error, "Raw move delta is not finite");
        return false;
    }
    if (!isFiniteMat3(invOwnerLinear)) {
        setError(error, "Owner inverse linear transform is not finite");
        return false;
    }
    if (!isFiniteMat3(basis)) {
        setError(error, "Move basis is not finite");
        return false;
    }

    const Vec3 snappedWorld = snapMoveDeltaWorld(rawWorldDelta, basis, constraint, step);
    if (!isFinite(snappedWorld)) {
        setError(error, "Snapped move delta is not finite");
        return false;
    }
    const Vec3 localDelta = invOwnerLinear * snappedWorld;
    if (!isFinite(localDelta)) {
        setError(error, "Collision offset delta is not finite");
        return false;
    }

    CollisionVolume result = startVolume;
    result.offsets += localDelta;
    if (!result.isFinite()) {
        setError(error, "Resulting collision volume is not finite");
        return false;
    }
    *out = result;
    return true;
}

} // namespace rme::renderer
