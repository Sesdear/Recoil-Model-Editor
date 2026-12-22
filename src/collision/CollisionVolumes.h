#pragma once

#include "core/Model.h"

#include <string>
#include <vector>

namespace rme {

/// Full-extent collision volume matching a bounding box (type Box by default).
CollisionVolume collisionFromBounds(const BoundingBox& bounds, CollisionType type = CollisionType::Box);
/// Collision volume covering the piece's local mesh, in piece-local coordinates
/// (offsets = bounds center, scales = bounds size).
CollisionVolume autoPieceCollision(const Model& model, PieceId id, CollisionType type = CollisionType::Box);
/// Collision volume for the whole unit in model space, built from
/// effectiveBounds(model) (manual override or geometric bounds).
CollisionVolume autoUnitCollision(const Model& model, CollisionType type = CollisionType::Box);
CollisionVolume autoSelectionVolume(const Model& model, CollisionType type = CollisionType::Box);

/// Replaces scales/offsets to fit bounds, keeping type and primary axis.
CollisionVolume fitCollisionToBounds(const CollisionVolume& volume, const BoundingBox& bounds);

/// Auto-generates piece volumes (all unlocked pieces with geometry) and,
/// optionally, the unit collision and selection volumes.
bool generateAllCollisions(Model& model, CollisionType pieceType = CollisionType::Box,
                           bool unit = true, bool selection = true);
/// Sets per-piece collision on all unlocked pieces with geometry.
size_t resetPieceCollisions(Model& model, CollisionType type = CollisionType::Box);
inline void resetUnitCollision(Model& model) { model.unitCollision = CollisionVolume{}; model.unitCollision.type = CollisionType::Disabled; }
inline void resetSelectionVolume(Model& model) { model.selectionCollision = CollisionVolume{}; model.selectionCollision.type = CollisionType::Disabled; }
void resetAllCollisions(Model& model);

bool copyCollisionToPiece(Model& model, PieceId target, const CollisionVolume& volume);
bool copyCollisionBetweenPieces(Model& model, PieceId source, PieceId target);

/// Validates/clamps a volume for editing: non-finite -> failure, scales below
/// 0.01 -> 0.01. Disabled volumes keep their numeric fields untouched.
bool sanitizeCollisionVolume(CollisionVolume& volume, std::string* error = nullptr);

/// Wireframe line list (pairs of points) of the collision volume in its local
/// coordinate system, including offsets. Disabled volumes return no lines.
/// Type-specific shapes: Box, Sphere, Ellipsoid, Cylinder along primary axis.
std::vector<Vec3> collisionWireframeLines(const CollisionVolume& volume, int segments = 24);

/// UnitDef string ("Box", "Sphere", "Ellipsoid", "CylinderX/Y/Z", "Disabled").
std::string collisionTypeDisplayName(const CollisionVolume& volume);
/// UnitDef string without axis suffix ("Box", "Sphere", "Ellipsoid", "Cylinder").
std::string collisionTypeBaseName(const CollisionVolume& volume);
/// Integer code for Spring.SetUnitPieceCollisionVolumeData: -1 disabled,
/// 0 ellipsoid, 1 cylinder, 2 box, 3 sphere.
int collisionTypeCode(const CollisionVolume& volume);
int collisionAxisCode(const CollisionVolume& volume);
/// Parses UI / UnitDef strings ("Box", "CylinderX", "ellipsoid", ...).
bool parseCollisionTypeName(const std::string& name, CollisionVolume& out);

} // namespace rme
