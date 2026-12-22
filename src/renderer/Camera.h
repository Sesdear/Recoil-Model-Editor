#pragma once

#include "core/Mesh.h"
#include "core/Types.h"

namespace rme::renderer {

/// Six fixed axis-aligned views. The name denotes the axis position of the
/// camera: e.g. PosX places the camera on +X looking along -X.
enum class FixedView { PosX, NegX, PosY, NegY, PosZ, NegZ };

/// "+X", "-X", "+Y", "-Y", "+Z", "-Z".
const char* fixedViewName(FixedView view);
/// Unit world-space direction from the target towards the camera eye.
Vec3 fixedViewDirection(FixedView view);

/// World-space picking ray. The origin lies on the near plane (or its
/// orthographic equivalent) and the direction is normalized.
struct Ray {
    Vec3 origin{0.0f};
    Vec3 direction{0.0f, 0.0f, -1.0f};
};

/// Result of projecting a world point to widget pixels (logical coordinates,
/// origin in the top-left corner). `visible` is false when the point is behind
/// the camera; x/y may still lie outside the widget while visible is true.
struct ScreenPoint {
    float x = 0.0f;
    float y = 0.0f;
    float ndcZ = 0.0f;
    bool visible = false;
};

/// Orbit / free-fly camera. Y is up.
///
/// State is spherical around `target`: yaw rotates around +Y, pitch raises the
/// camera towards the zenith. yaw = 0, pitch = 0 puts the camera at +Z looking
/// along -Z (Front view); yaw = 90deg puts it at +X looking along -X (Right).
class Camera {
public:
    Camera();

    Vec3 target() const { return target_; }
    void setTarget(const Vec3& target);

    float distance() const { return distance_; }
    void setDistance(float distance);

    float yaw() const { return yaw_; }
    float pitch() const { return pitch_; }

    Vec3 eye() const;
    Vec3 forward() const; // eye -> target
    Vec3 right() const;
    Vec3 up() const;

    Mat4 view() const;
    Mat4 projection(float aspect) const;
    Mat4 viewProjection(float aspect) const;
    float nearPlane() const;
    float farPlane() const;

    bool orthographic() const { return orthographic_; }
    void setOrthographic(bool orthographic) { orthographic_ = orthographic; }

    float fovYRadians() const { return fovYRadians_; }
    float fovYDegrees() const;
    /// Vertical field of view in degrees. Non-positive/non-finite values reset
    /// to the 45 degree default; finite values are clamped to [10, 120].
    void setFovYDegrees(float degrees);
    void setFovYRadians(float radians);
    void resetFov();

    /// Direct camera placement (presets).
    void setOrbit(const Vec3& target, float distance, float yaw, float pitch);
    void setYawPitch(float yaw, float pitch);
    /// Restores the natural front-right three-quarter orientation without
    /// changing target, distance, projection or FOV.
    void setNaturalThreeQuarterView();
    /// Exact axis-aligned orientation for a fixed view (zero tilt). Does not
    /// alter target, distance or projection mode.
    void setFixedView(FixedView view);

    // --- interactive navigation (deltas in logical widget pixels) ---
    void orbit(float dxPixels, float dyPixels);
    /// Rotates in place by arbitrary yaw/pitch deltas in radians. The eye stays
    /// fixed and pitch is clamped to avoid pole flips.
    void rotateInPlace(float yawDeltaRadians, float pitchDeltaRadians);
    void freeLook(float dxPixels, float dyPixels); // rotates in place, eye stays fixed
    void pan(float dxPixels, float dyPixels, int viewportHeight);
    void zoomByFactor(float factor); // < 1 zooms in
    void zoomSteps(float steps);      // positive zooms in
    void fly(const Vec3& worldDelta); // moves eye and target together

    /// Frames a world-space sphere. `aspect` = width / height.
    void frameSphere(const Vec3& center, float radius, float aspect);
    /// Frames a world-space AABB exactly for the current orientation/projection:
    /// target = box center, all corners fit inside the frame with `margin`
    /// linear padding, and the camera stays outside the box for perspective.
    void frameBounds(const BoundingBox& bounds, float aspect, float margin = 1.12f);

    /// Approximate world units covered by one logical pixel at `atPoint`.
    float worldPerPixel(const Vec3& atPoint, int viewportHeight) const;

    Ray rayThroughPixel(float px, float py, int width, int height) const;
    ScreenPoint project(const Vec3& world, int width, int height) const;

private:
    Vec3 eyeOffsetDirection() const;
    Vec3 upHint() const;

    Vec3 target_{0.0f, 0.0f, 0.0f};
    float distance_ = 12.0f;
    float yaw_ = 0.6f;   // 3/4 front-right view by default
    float pitch_ = 0.42f; // ~24 degrees above the horizon
    float fovYRadians_ = 0.78539816339f; // 45 degrees
    bool orthographic_ = false;
};

/// Intersects a ray with an infinite plane. Returns false when nearly parallel.
bool intersectRayPlane(const Ray& ray, const Vec3& planePoint, const Vec3& planeNormal, Vec3* hit);

/// Signed world-space distance along the normalized line direction
/// (lineOrigin + normalize(lineDir) * t) of the point on the infinite line
/// closest to the ray. Returns false when the ray and the line are nearly
/// parallel.
bool closestRayLineParam(const Ray& ray, const Vec3& lineOrigin, const Vec3& lineDir, float* tLine);

} // namespace rme::renderer
