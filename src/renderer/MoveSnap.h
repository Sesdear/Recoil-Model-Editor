#pragma once

#include "core/Types.h"

namespace rme::renderer {

enum class MoveSnapMode {
    Free,     // no modifier and grid snap disabled
    Standard, // Ctrl: standardMoveStep (default 1.00)
    Fine,     // Shift: fineMoveStep (default 0.10); Shift wins over Ctrl
    Grid,     // legacy grid snap toggle without modifier
};

struct MoveSnapSettings {
    float standardStep = 1.0f;
    float fineStep = 0.10f;
    float gridStep = 1.0f;
    bool gridSnapEnabled = false;
};

/// Constraint in terms of basis axes: AxisX/Y/Z are single basis columns,
/// PlaneXY/XZ/YZ combine two basis columns, Free snaps all three components.
enum class MoveConstraint { Free, AxisX, AxisY, AxisZ, PlaneXY, PlaneXZ, PlaneYZ };

/// Shared modifier-only resolver: Shift => Fine, otherwise Ctrl => Standard,
/// otherwise Free. Both move and rotate snapping use this priority.
MoveSnapMode resolveModifierSnapMode(bool ctrl, bool shift);

/// Shift has priority over Ctrl. Without modifiers, Grid is returned when the
/// legacy grid snap toggle is on, otherwise Free.
MoveSnapMode resolveMoveSnapMode(bool ctrl, bool shift, const MoveSnapSettings& settings);

/// Resolved step for a mode (0 for Free). Invalid/non-finite steps fall back to
/// 1.0 (Standard), 0.1 (Fine) or gridStep (Grid).
float moveSnapStep(MoveSnapMode mode, const MoveSnapSettings& settings);

/// Snaps a scalar delta relative to the drag start: round(delta / step) * step.
/// A non-positive step returns the raw delta unchanged.
float snapMoveDeltaComponent(float rawDelta, float step);

/// Snaps a raw world-space delta along the given basis constraint. For Axis
/// handles only the corresponding basis component is preserved/snapped; for
/// plane handles the two plane components are snapped and other components
/// dropped; for Free all three components of the basis are snapped.
Vec3 snapMoveDeltaWorld(const Vec3& rawDelta, const Mat3& basis, MoveConstraint constraint, float step);

} // namespace rme::renderer
