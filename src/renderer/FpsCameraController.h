#pragma once

#include "core/Types.h"

namespace rme::renderer {

class Camera;

/// Persistent FPS / free-fly navigation settings.
struct FpsCameraSettings {
    float movementSpeed = 10.0f;        // world units per second
    float mouseSensitivity = 0.35f;     // degrees per logical mouse pixel
    float sprintMultiplier = 2.0f;      // Shift
    float precisionMultiplier = 0.25f;  // Ctrl
    bool invertY = false;
};

/// State of movement keys and speed modifiers during FPS navigation.
struct FpsMovementInput {
    bool forward = false;
    bool back = false;
    bool left = false;
    bool right = false;
    bool up = false;
    bool down = false;
    bool sprint = false;
    bool precision = false;

    bool anyMovement() const {
        return forward || back || left || right || up || down;
    }
    void clear() {
        forward = back = left = right = up = down = false;
        sprint = precision = false;
    }
};

/// Replaces non-finite or non-positive values with defaults and clamps ranges.
FpsCameraSettings sanitizeFpsCameraSettings(const FpsCameraSettings& settings);

/// GUI-independent FPS camera math: mouse look, view-relative WASD/QE movement,
/// delta-time independent speed, diagonal normalization and speed scaling.
class FpsCameraController {
public:
    FpsCameraController();

    void setSettings(const FpsCameraSettings& settings);
    const FpsCameraSettings& settings() const { return settings_; }

    /// Resets wheel-adjusted speed scale to 1.0.
    void resetSpeed();
    /// Mouse wheel while FPS navigation is active. Positive steps increase speed.
    /// Returns true if the scale changed.
    bool adjustSpeedByWheel(float steps);
    float speedScale() const { return speedScale_; }

    /// Effective movement speed in world units per second. When both modifiers
    /// are active, precision takes priority over sprint.
    float currentMovementSpeed(bool sprint, bool precision) const;

    /// Rotates the camera in place (eye stays fixed). Sensitivity is in degrees
    /// per pixel; invertY flips vertical look.
    void applyMouseLook(Camera& camera, float dxPixels, float dyPixels) const;

    /// Normalized world-space movement direction for the given camera orientation.
    /// W/S along camera forward, A/D along camera right, Q/E along world -Y/+Y.
    Vec3 movementDirection(const Camera& camera, const FpsMovementInput& input) const;

    /// Moves the camera by direction * speed * dt. Returns true if it moved.
    bool moveCamera(Camera& camera, const FpsMovementInput& input, float dtSeconds) const;

private:
    FpsCameraSettings settings_;
    float speedScale_ = 1.0f;
};

} // namespace rme::renderer
