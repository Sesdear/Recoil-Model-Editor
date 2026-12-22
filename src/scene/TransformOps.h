#pragma once

#include "core/Model.h"

#include <string>
#include <vector>

namespace rme {

struct TransformEditResult {
    bool ok = false;
    std::string error;
    explicit operator bool() const noexcept { return ok; }
};

enum class PivotPreset {
    GeometryCenter, // surface-area weighted centroid of the piece's own mesh
    BoundsCenter,   // center of the piece's own mesh bounds, moved to that world point
    WorldOrigin,    // world (0,0,0)
    ParentOrigin,   // parent's origin in world space
};

enum class RotationMode {
    IndividualOrigins, // each selected piece rotates around its own world pivot
    MedianPoint,       // arithmetic mean of selected pieces' world pivots
    ActiveObject,      // world pivot of the active selected piece (first selected as fallback)
    WorldOrigin,       // world (0,0,0)
};

struct PieceTransformChange {
    PieceId id = kInvalidPiece;
    Transform transform;
};

struct PiecePivotChange {
    PieceId piece = kInvalidPiece;
    Vec3 worldPivot{0.0f, 0.0f, 0.0f};
};

/// Transform editing. All operations refuse locked/missing pieces.
bool setPiecePosition(Model& model, PieceId id, const Vec3& position);
bool setPieceRotationEuler(Model& model, PieceId id, const Vec3& eulerDegrees);
bool setPieceScale(Model& model, PieceId id, const Vec3& scale);
bool setPieceTransform(Model& model, PieceId id, const Transform& transform);
/// Resets position to 0, rotation to identity and scale to 1.
bool resetPieceTransform(Model& model, PieceId id);

/// Bakes rotation and scale into the piece's geometry and resets them, while
/// keeping the visual result of the piece and of its whole subtree unchanged.
/// Position/pivot is kept. Returns false for locked pieces, zero scale or bad data.
TransformEditResult applyPieceTransform(Model& model, PieceId id);

/// Moves the world-space pivot while keeping geometry visually in place:
/// vertices, rest origin, collision offset and direct children are re-expressed
/// relative to the new origin. Rotation/scale are preserved. Works with parent
/// rotation/scale. Fails atomically for locked pieces/children or bad data.
bool setWorldPivotKeepGeometry(Model& model, PieceId id, const Vec3& newWorldPivot);
bool movePivotKeepGeometry(Model& model, PieceId id, const Vec3& worldDelta);
/// Computes the target pivot world position for a preset and moves the pivot
/// there without moving geometry.
bool applyPivotPreset(Model& model, PieceId id, PivotPreset preset);

/// Pivot target helpers. Missing pieces return a zero/current pivot where noted.
/// GeometryCenter falls back to vertex average, then current pivot for
/// degenerate/empty meshes. BoundsCenter falls back to current pivot if empty.
Vec3 pieceGeometryCenterWorld(const Model& model, PieceId id);
Vec3 pieceBoundsCenterWorld(const Model& model, PieceId id);
Vec3 pieceParentOriginWorld(const Model& model, PieceId id);

/// Restores the pivot to the piece's tracked rest origin (restOriginLocal).
bool resetPivot(Model& model, PieceId id);
/// Moves the pivot to the world position of the given piece-local vertex.
bool setPivotToVertex(Model& model, PieceId id, uint32_t vertexIndex);

/// Atomic multi-piece pivot operations. Ids are deduplicated; empty, missing
/// or locked selections are rejected and failures leave the model unchanged.
bool movePivotsKeepGeometry(Model& model, const std::vector<PieceId>& ids,
                            const Vec3& worldDelta);
bool applyPivotPresetToPieces(Model& model, const std::vector<PieceId>& ids,
                              PivotPreset preset);

/// Rotation pivot for the selection. For IndividualOrigins there is no single
/// center; returns the active/first selected world pivot as a representative.
Vec3 selectionRotationCenter(const Model& model, const std::vector<PieceId>& ids,
                             PieceId active, RotationMode mode);

/// Compute resulting local transforms for a multi-piece transform without
/// modifying the model. The world matrix of each selected piece is transformed
/// as W' = M * W(old); local transforms are re-derived top-down in preorder,
/// with unselected pieces following their parents and selected descendants
/// handled without double transformation. Returns false atomically on invalid
/// selections, locked pieces, shear, singular matrices or non-finite data.
bool computeSelectionMove(const Model& model, const std::vector<PieceId>& ids,
                          const Vec3& worldDelta, std::vector<PieceTransformChange>& out,
                          std::string* error = nullptr);
bool computeSelectionRotate(const Model& model, const std::vector<PieceId>& ids, PieceId active,
                            RotationMode mode, const Vec3& worldAxis, float angleRadians,
                            std::vector<PieceTransformChange>& out,
                            std::string* error = nullptr);
bool computeSelectionScale(const Model& model, const std::vector<PieceId>& ids, const Vec3& center,
                           const Mat3& worldBasis, const Vec3& factors,
                           std::vector<PieceTransformChange>& out, std::string* error = nullptr);

/// Validates all changes (existing unlocked pieces, finite valid transforms,
/// normalized rotations) before applying them; no partial mutation on failure.
bool applyTransformChanges(Model& model, const std::vector<PieceTransformChange>& changes);

/// Mirrors the piece geometry around its local pivot across the chosen local
/// axis: positions and normals flip sign, triangle winding is reversed.
bool mirrorPieceGeometry(Model& model, PieceId id, Axis axis);

/// Translates the whole model by worldDelta in world space. Every top-level
/// piece (no parent or a missing parent) has worldDelta added to its position;
/// descendants keep their local transforms, pivots and geometry, so the whole
/// hierarchy moves rigidly. Enabled unit/selection collision offsets and finite
/// S3O mid/manual bounds are shifted too; piece collision volumes stay local
/// and unchanged. Refuses non-finite deltas/results, missing top-level pieces
/// or locked top-level pieces (locked descendants do not block). Atomic:
/// failures leave the model unchanged.
bool translateModelWorld(Model& model, const Vec3& worldDelta);

/// Moves the model so the center of its geometric world bounds lies at the
/// world origin. Returns false for empty/invalid bounds or if translation is
/// refused; leaves the model unchanged on failure.
bool centerModelToOrigin(Model& model);

/// Moves the model so its bounds center lies on the world Y axis (X=Z=0) and
/// the lowest point touches Y=0. Returns false for empty/invalid bounds or if
/// translation is refused; leaves the model unchanged on failure.
bool placeModelOnGround(Model& model);

/// Recomputes S3O radius, height and mid from the model's geometric world
/// bounds; when manualBounds is enabled, also updates boundsOverride. Does not
/// change autoFit. Returns false for empty/invalid bounds or non-finite results,
/// leaving the model unchanged.
bool recalculateModelBoundingBox(Model& model);

} // namespace rme
