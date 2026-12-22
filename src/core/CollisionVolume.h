#pragma once

#include "core/Types.h"
#include "core/Transform.h"

namespace rme {

/// Numeric values match Recoil's COLVOL_TYPE_* constants.
enum class CollisionType : int {
    Disabled = -1,
    Ellipsoid = 0,
    Cylinder = 1,
    Box = 2,
    Sphere = 3,
};

/// Numeric values match Recoil's COLVOL_AXIS_* constants.
enum class Axis : int { X = 0, Y = 1, Z = 2 };

/// Collision/selection volume as understood by Recoil Engine.
/// Scales are FULL extents (not half-extents), offsets are in the local
/// coordinate system of the owning unit or piece. Volumes cannot be rotated
/// arbitrarily; cylinders use primaryAxis, everything else is axis-aligned.
struct CollisionVolume {
    CollisionType type = CollisionType::Box;
    Axis axis = Axis::Y;
    Vec3 scales{1.0f, 1.0f, 1.0f};
    Vec3 offsets{0.0f, 0.0f, 0.0f};

    bool enabled() const noexcept { return type != CollisionType::Disabled; }
    bool isFinite() const;
};

} // namespace rme

namespace rme {
inline bool CollisionVolume::isFinite() const {
    return rme::isFinite(scales) && rme::isFinite(offsets);
}
} // namespace rme
