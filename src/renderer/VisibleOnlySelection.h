#pragma once

#include "core/Types.h"
#include "renderer/Camera.h"
#include "renderer/SceneEval.h"

#include <vector>

namespace rme::renderer {

/// Selection rectangle in logical widget pixels (origin top-left). Normalized
/// rectangles satisfy x0 <= x1 and y0 <= y1.
struct VisibleBoxRect {
    float x0 = 0.0f;
    float y0 = 0.0f;
    float x1 = 0.0f;
    float y1 = 0.0f;
};

/// Returns the axis-aligned rectangle spanning both points with x0 <= x1,
/// y0 <= y1. Non-finite input yields an empty rect at the origin.
VisibleBoxRect normalizedVisibleBoxRect(const Vec2& a, const Vec2& b);

/// Software depth/ID rasterizer for "Visible Only" box selection.
///
/// Visible non-marker pieces are rasterized through the camera's view-
/// projection into the pixel grid of `rect` (clamped to the viewport, logical
/// pixels). Each pixel keeps the nearest piece id; a piece is returned if it
/// owns at least one pixel inside the rectangle after all pieces are drawn.
/// Fully occluded pieces are excluded, partially visible pieces are included.
/// Markers (`EvaluatedPiece::isEmptyMarker`) are treated as an on-top overlay
/// and included iff `includeMarkers` is true and their projected pivot lies
/// inside the clamped rectangle. Hidden pieces are always skipped. Results are
/// returned in SceneEval piece order with unique ids.
std::vector<PieceId> selectPiecesVisibleOnly(const SceneEval& eval, const Camera& camera,
                                             const VisibleBoxRect& rect, int viewportWidth,
                                             int viewportHeight, bool includeMarkers);

} // namespace rme::renderer
