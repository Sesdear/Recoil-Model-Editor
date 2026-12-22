#include "renderer/SelectionInteraction.h"

#include <algorithm>
#include <cmath>

namespace rme::renderer {

float selectionDragThreshold(float devicePixelRatio) {
    float dpr = devicePixelRatio;
    if (!std::isfinite(dpr) || dpr <= 0.0f) {
        dpr = 1.0f;
    }
    const float logical = 4.0f / std::max(1.0f, dpr);
    return std::max(1.0f, logical);
}

bool isDragBeyondThreshold(const Vec2& press, const Vec2& current, float devicePixelRatio) {
    if (!std::isfinite(press.x) || !std::isfinite(press.y) ||
        !std::isfinite(current.x) || !std::isfinite(current.y)) {
        return false;
    }
    const float dx = current.x - press.x;
    const float dy = current.y - press.y;
    const float threshold = selectionDragThreshold(devicePixelRatio);
    return dx * dx + dy * dy >= threshold * threshold;
}

SelectionBoxCombine selectionBoxCombine(bool shift, bool ctrl) {
    if (ctrl) {
        return SelectionBoxCombine::Subtract;
    }
    if (shift) {
        return SelectionBoxCombine::Add;
    }
    return SelectionBoxCombine::Replace;
}

} // namespace rme::renderer
