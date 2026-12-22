#pragma once

#include "core/Types.h"

namespace rme::renderer {

/// Click-vs-drag threshold in logical widget pixels, scaled by the device
/// pixel ratio so the physical threshold stays consistent on HiDPI screens.
float selectionDragThreshold(float devicePixelRatio);

/// True when the cursor moved from press to current by at least the threshold.
bool isDragBeyondThreshold(const Vec2& press, const Vec2& current, float devicePixelRatio);

enum class SelectionBoxCombine { Replace, Add, Subtract };

/// Modifier policy for box selection: Ctrl subtracts (takes precedence over
/// Shift), Shift adds, otherwise the hits replace the current selection.
SelectionBoxCombine selectionBoxCombine(bool shift, bool ctrl);

} // namespace rme::renderer
