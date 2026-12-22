#pragma once

#include "animation/Animation.h"
#include "core/Model.h"
#include "core/Transform.h"
#include "renderer/Camera.h"

#include <optional>
#include <unordered_map>
#include <vector>

namespace rme::renderer {

/// Preview overrides owned by the viewport while a gizmo drag is in flight or
/// right after it (until the application calls setModel() again). The model
/// itself is never modified.
struct PoseOverrides {
    bool hasTransform = false;
    PieceId transformPiece = kInvalidPiece;
    Transform transform;

    bool hasPivot = false;
    PieceId pivotPiece = kInvalidPiece;
    Vec3 pivotWorld{0.0f};

    // Multi-piece preview overrides. A transform entry takes precedence over
    // the legacy single-piece transform fields for the same piece. Pivot
    // entries take precedence over the legacy pivot fields.
    std::unordered_map<PieceId, Transform> transformOverrides;
    std::unordered_map<PieceId, Vec3> pivotOverrides;
};

struct EvaluatedPiece {
    const Piece* piece = nullptr;
    PieceId id = kInvalidPiece;
    Transform transform; // effective local transform (base/override + pose deltas)
    Mat4 localMatrix{1.0f};
    Mat4 worldMatrix{1.0f};
    Mat3 normalMatrix{1.0f};
    bool visible = true;       // own visibility && ancestors && pose visibility
    bool isEmptyMarker = false; // marker flag or no renderable triangles
};

/// Flattened, posed snapshot of the model for one render/pick/drag operation.
struct SceneEval {
    std::vector<EvaluatedPiece> pieces;
    std::unordered_map<PieceId, size_t> indexById;

    const EvaluatedPiece* find(PieceId id) const;
    EvaluatedPiece* find(PieceId id);
};

struct PickResult {
    PieceId piece = kInvalidPiece;
    bool hit = false;
    bool isMarker = false;
    float t = 0.0f; // world distance along the ray for mesh hits
};

/// Non-finite safe transform normalisation.
Transform sanitizeTransform(const Transform& t);
Quat normalizeQuatSafe(const Quat& q);
Quat rotationFromMatrix(const Mat4& m);
Mat3 normalMatrixFor(const Mat4& world);
/// Unit axis directions taken from the columns of the world matrix (includes
/// mirroring/scale sign). Falls back to world axes for degenerate columns.
Mat3 basisFromMatrixColumns(const Mat4& world, bool* ok = nullptr);

/// Applies a piece's stored transform (or the drag override), then the
/// additive animation pose deltas (position add, euler rotation add, scale
/// multiply). The stored model is never mutated.
Transform effectiveLocalTransform(const Piece& piece, const AnimationPose* pose, const PoseOverrides& overrides);
Mat4 localMatrixFromTransform(const Transform& t);
/// World-space pivot for a piece: multi-piece pivot override, then legacy
/// single-piece pivot override, then the evaluated world translation.
Vec3 evaluatedPiecePivotWorld(const SceneEval& eval, const PoseOverrides& overrides, PieceId piece);

/// Convenience helpers for one-off queries (parent matrices, gizmo placement).
Mat4 effectiveWorldMatrix(const Model& model, PieceId id, const AnimationPose* pose = nullptr,
                          const PoseOverrides& overrides = {});
Mat4 effectiveParentWorldMatrix(const Model& model, PieceId id, const AnimationPose* pose = nullptr,
                                const PoseOverrides& overrides = {});

/// Evaluates every piece of the model. Visibility and transforms inherit down
/// the hierarchy; cycle-safe.
SceneEval evaluateScene(const Model& model, const AnimationPose* pose = nullptr,
                        const PoseOverrides& overrides = {});

/// World-space AABB of a single piece's own mesh.
std::optional<BoundingBox> evaluatedOwnBounds(const EvaluatedPiece& ep);
/// World-space AABB of a piece's own mesh and all descendants.
BoundingBox evaluatedSubtreeBounds(const SceneEval& eval, PieceId root, bool onlyVisible = false);
/// World-space AABB of the whole model.
BoundingBox evaluatedModelBounds(const SceneEval& eval, bool onlyVisible = false);

/// CPU ray pick against posed, visible piece triangles (Moller-Trumbore,
/// two-sided) plus screen-space marker hits (within 10 px of the projected
/// marker pivot) when pickMarkers is true. Markers win over mesh hits because
/// they are drawn as an on-top overlay symbol.
PickResult pickInScene(const SceneEval& eval, const Camera& camera, float mouseX, float mouseY,
                       int viewportWidth, int viewportHeight, bool pickMarkers);

} // namespace rme::renderer
