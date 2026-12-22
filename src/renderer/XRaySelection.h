#pragma once

#include "renderer/Camera.h"
#include "renderer/SceneEval.h"

#include <vector>

namespace rme::renderer {

/// Screen-space rectangle in logical widget pixels with top-left origin.
/// Normalized form has x0 <= x1 and y0 <= y1.
struct ScreenRect {
    float x0 = 0.0f;
    float y0 = 0.0f;
    float x1 = 0.0f;
    float y1 = 0.0f;
};

ScreenRect normalizedScreenRect(const Vec2& a, const Vec2& b);

/// X-ray box selection against the posed scene. Every visible non-marker piece
/// with rendered geometry overlapping the rectangle is selected regardless of
/// occlusion by other pieces. Visible empty/marker pieces are selected when
/// includeMarkers is true and their projected pivot lies in the rectangle.
/// Results contain unique piece IDs in SceneEval piece order.
std::vector<PieceId> selectPiecesXRay(const SceneEval& eval, const Camera& camera, const ScreenRect& rect,
                                      int viewportWidth, int viewportHeight, bool includeMarkers);

} // namespace rme::renderer
