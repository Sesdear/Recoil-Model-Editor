#pragma once

#include "core/Types.h"

namespace rme::renderer {

enum class RotateSnapMode {
    Free,     // no modifier
    Standard, // Ctrl: standardStepDegrees (default 1.0)
    Fine,     // Shift: fineStepDegrees (default 0.1); Shift wins over Ctrl
};

struct RotateSnapSettings {
    float standardStepDegrees = 1.0f;
    float fineStepDegrees = 0.1f;
};

/// Shared modifier resolver without grid snap: Shift wins over Ctrl.
RotateSnapMode resolveRotateSnapMode(bool ctrl, bool shift);

/// Resolved angular step in degrees (0 for Free). Invalid/non-finite/non-positive
/// steps fall back to 1.0 (Standard) or 0.1 (Fine).
float rotateSnapStepDegrees(RotateSnapMode mode, const RotateSnapSettings& settings);

/// Snaps a rotation delta in degrees relative to the rotation start:
/// round(rawDelta / step) * step. Non-finite raw returns 0; non-finite or
/// non-positive step returns raw unchanged.
float snapRotationAngleDegrees(float rawDeltaDegrees, float stepDegrees);

/// Same as snapRotationAngleDegrees but in radians. Non-finite raw returns 0.
float snapRotationAngleRadians(float rawDeltaRadians, float stepDegrees);

/// Signed angle from refDir to curDir around axis: both vectors are projected
/// onto the plane perpendicular to the normalized axis, then
/// atan2(dot(cross(ref, cur), axis), dot(ref, cur)) is evaluated. Non-finite,
/// degenerate or axis-parallel inputs produce 0.
float rotationAngleRadians(const Vec3& refDir, const Vec3& curDir, const Vec3& axis);

} // namespace rme::renderer
