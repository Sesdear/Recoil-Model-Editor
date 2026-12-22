#pragma once

#include "core/Model.h"
#include "renderer/MoveSnap.h"
#include "scene/TransformOps.h"

#include <string>
#include <unordered_map>
#include <vector>

namespace rme::renderer {

/// Snaps the raw world delta and computes local transforms for moving pieces.
/// Returns false (and leaves out untouched) when snapping/transform fails.
bool computeSnappedSelectionMove(const Model& model, const std::vector<PieceId>& ids,
                                 const Vec3& rawWorldDelta, const Mat3& basis,
                                 MoveConstraint constraint, float step,
                                 std::vector<PieceTransformChange>* out,
                                 std::string* error = nullptr);

/// Snaps the raw world delta and adds it to each start pivot. Works for Pivot
/// Points, empty markers and any other world-position target.
bool computeSnappedPivotChanges(const std::vector<PieceId>& ids,
                                const std::unordered_map<PieceId, Vec3>& startPivots,
                                const Vec3& rawWorldDelta, const Mat3& basis,
                                MoveConstraint constraint, float step,
                                std::vector<PiecePivotChange>* out,
                                std::string* error = nullptr);

/// Moves a collision volume: snaps the raw world delta along `basis`, converts
/// it into the owner's local space with `invOwnerLinear`, and adds it to the
/// start offsets. Scales and other fields are preserved.
bool computeSnappedCollisionMove(const CollisionVolume& startVolume, const Vec3& rawWorldDelta,
                                 const Mat3& invOwnerLinear, const Mat3& basis,
                                 MoveConstraint constraint, float step,
                                 CollisionVolume* out, std::string* error = nullptr);

} // namespace rme::renderer
