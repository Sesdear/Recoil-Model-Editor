#pragma once

#include "core/Model.h"

#include <optional>
#include <string>
#include <vector>

namespace rme {

Mat4 localMatrix(const Piece& piece);
/// Full editor-space world matrix (includes rotation/scale of all ancestors).
Mat4 worldMatrix(const Model& model, PieceId id);
/// World-space location of the piece origin/pivot (translation of worldMatrix).
Vec3 worldPivot(const Model& model, PieceId id);
/// Matrix mapping a child's parent-space to world space (identity if no parent).
Mat4 parentWorldMatrix(const Model& model, PieceId id);

/// Depth-first pre-order of pieces starting at the root, using children order.
/// This is the numbering Recoil uses for S3DModel::pieceObjects; piece index
/// for Lua APIs (SetUnitPieceCollisionVolumeData, Move, Turn, ...) is 1-based
/// index in this list. Unreachable pieces are not included.
std::vector<PieceId> preorderPieces(const Model& model);
/// 1-based Lua piece index, or 0 if the piece is not reachable from the root.
uint32_t pieceLuaIndex(const Model& model, PieceId id);

BoundingBox localBounds(const Mesh& mesh);
/// World-space AABB of the piece's own mesh (not including children).
std::optional<BoundingBox> pieceWorldBounds(const Model& model, PieceId id);
/// World-space AABB of the piece's own mesh and all descendants.
BoundingBox subtreeWorldBounds(const Model& model, PieceId id);
/// World-space AABB of the whole model. Hidden pieces are included by default;
/// the export/auto-fit paths use includeHidden=true.
BoundingBox modelBounds(const Model& model, bool includeHidden = true);
BoundingBox effectiveBounds(const Model& model); // declared in Model.h; override or geometric

/// Area-weighted smooth normal recomputation. Degenerate triangles are ignored.
void recomputeNormals(Mesh& mesh);
void recomputeNormals(Model& model);
void recomputePieceNormals(Model& model, PieceId id);

/// Computes S3O header parameters from geometry: mid = center of geometric
/// bounds, radius = farthest vertex distance from mid, height = vertical extent.
S3OProperties computeAutoS3O(const Model& model);
/// Recomputes and stores auto-fit parameters, setting autoFit=true.
void applyAutoS3O(Model& model);

struct ModelStats {
    size_t pieces = 0;
    size_t meshPieces = 0;
    size_t markerPieces = 0;
    size_t hiddenPieces = 0;
    size_t vertices = 0;
    size_t triangles = 0;
    size_t materials = 0;
    size_t textures = 0;
    size_t animations = 0;
    size_t keyframes = 0;
    size_t estimatedS3OBytes = 0;
    size_t estimatedMemoryBytes = 0;
};

ModelStats computeStats(const Model& model);
std::string formatByteSize(size_t bytes);

} // namespace rme
