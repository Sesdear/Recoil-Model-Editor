#pragma once

#include "core/Model.h"
#include "core/Result.h"

#include <string>
#include <vector>

namespace rme {

/// Normalizes a piece name: trims, lowercases, replaces whitespace and control
/// characters with '_' and removes NULs. Empty input becomes "piece".
std::string normalizePieceName(const std::string& rawName);
/// Generates a unique (case-insensitive) piece name: base, base_2, base_3, ...
std::string uniquePieceName(const Model& model, const std::string& base, PieceId ignore = kInvalidPiece);

bool isDescendantOf(const Model& model, PieceId candidate, PieceId ancestor);
bool canReparentPiece(const Model& model, PieceId child, PieceId newParent);

/// Filters a selection to existing, reachable pieces that have no selected
/// ancestor, in model DFS preorder order. Duplicate input ids are ignored.
/// The root may be returned if selected; callers decide whether to exclude it.
std::vector<PieceId> topLevelSelectedPieces(const Model& model, const std::vector<PieceId>& ids);

/// Adds an empty piece under parent. If name is empty a unique "piece" name is
/// generated. Fails for a missing parent or a locked parent.
Result<PieceId> addPiece(Model& model, PieceId parent, const std::string& name = {},
                         const Mesh& mesh = {}, const Transform& localTransform = {});
/// Adds an empty marker object (piece with marker=true).
Result<PieceId> addMarker(Model& model, PieceId parent, const std::string& name,
                          const Vec3& localPosition = {});
/// Removes the piece and its whole subtree. Fails for the root, locked pieces
/// or a subtree containing locked pieces. Removes dangling animation tracks.
bool removePiece(Model& model, PieceId id);
/// Deep-copies a piece (optionally with descendants) as a sibling or under
/// newParent. Copied pieces are unlocked. Name gets a unique suffix.
Result<PieceId> duplicatePiece(Model& model, PieceId id, bool recursive = true,
                               PieceId newParent = kInvalidPiece, bool preserveWorld = true);
bool renamePiece(Model& model, PieceId id, const std::string& newName, bool ensureUnique = true);
/// Changes parent. With keepWorldTransform the piece keeps its editor-space
/// transform (rotation/scale are decomposed). Cyclic relationships are rejected.
bool reparentPiece(Model& model, PieceId child, PieceId newParent, bool keepWorldTransform = true);
/// Atomically moves the top-level selected pieces under newParent. Selected
/// descendants stay nested under their selected ancestors. Fails without
/// modifying the model if newParent is missing/locked, no candidate remains,
/// or any candidate is locked or cannot be reparented. With keepWorldTransform
/// moved pieces (and their subtrees) keep their world transforms.
bool reparentPieces(Model& model, const std::vector<PieceId>& ids, PieceId newParent,
                    bool keepWorldTransform = true);
bool setPieceVisible(Model& model, PieceId id, bool visible);
bool setPieceLocked(Model& model, PieceId id, bool locked);

/// Merges the triangles of several pieces into a new piece in targetParent
/// space (default: parent of the first piece). Sources must not be ancestors
/// of each other, must be unlocked and must use the same material. Geometry
/// is baked to world space, so rotation/scale/pivot offsets are preserved.
/// Existing children of merged pieces are reparented keeping world transforms.
Result<PieceId> mergePieces(Model& model, const std::vector<PieceId>& ids,
                            PieceId targetParent = kInvalidPiece,
                            const std::string& resultName = {});

/// Splits a mesh into connected components (shared vertex indices) and makes
/// every component after the first a new sibling piece. Returns the new ids.
Result<std::vector<PieceId>> splitPieceByLooseParts(Model& model, PieceId id);

} // namespace rme
