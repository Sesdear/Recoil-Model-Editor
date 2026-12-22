#include "renderer/FpsCameraController.h"

#include "renderer/Camera.h"

#include <algorithm>
#include <cmath>

namespace rme::renderer {

namespace {

constexpr float kMaxMovementSpeed = 10000.0f;
constexpr float kMaxMouseSensitivity = 10.0f;
constexpr float kMinSprintMultiplier = 1.0f;
constexpr float kMaxSprintMultiplier = 100.0f;
constexpr float kMinPrecisionMultiplier = 0.01f;
constexpr float kMaxPrecisionMultiplier = 1.0f;
constexpr float kMinSpeedScale = 0.1f;
constexpr float kMaxSpeedScale = 100.0f;
constexpr float kWheelSpeedFactor = 1.1f;
constexpr float kDegreesToRadians = kPi / 180.0f;

bool isFiniteVec3(const Vec3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

} // namespace

FpsCameraSettings sanitizeFpsCameraSettings(const FpsCameraSettings& settings) {
    const FpsCameraSettings defaults;
    FpsCameraSettings out = settings;
    if (!std::isfinite(out.movementSpeed) || out.movementSpeed <= 0.0f) {
        out.movementSpeed = defaults.movementSpeed;
    } else {
        out.movementSpeed = std::min(out.movementSpeed, kMaxMovementSpeed);
    }
    if (!std::isfinite(out.mouseSensitivity) || out.mouseSensitivity <= 0.0f) {
        out.mouseSensitivity = defaults.mouseSensitivity;
    } else {
        out.mouseSensitivity = std::min(out.mouseSensitivity, kMaxMouseSensitivity);
    }
    if (!std::isfinite(out.sprintMultiplier) || out.sprintMultiplier <= 0.0f) {
        out.sprintMultiplier = defaults.sprintMultiplier;
    } else {
        out.sprintMultiplier =
            std::clamp(out.sprintMultiplier, kMinSprintMultiplier, kMaxSprintMultiplier);
    }
    if (!std::isfinite(out.precisionMultiplier) || out.precisionMultiplier <= 0.0f) {
        out.precisionMultiplier = defaults.precisionMultiplier;
    } else {
        out.precisionMultiplier =
            std::clamp(out.precisionMultiplier, kMinPrecisionMultiplier, kMaxPrecisionMultiplier);
    }
    return out;
}

FpsCameraController::FpsCameraController()
    : settings_(sanitizeFpsCameraSettings(FpsCameraSettings{})) {}

void FpsCameraController::setSettings(const FpsCameraSettings& settings) {
    settings_ = sanitizeFpsCameraSettings(settings);
}

void FpsCameraController::resetSpeed() {
    speedScale_ = 1.0f;
}

bool FpsCameraController::adjustSpeedByWheel(float steps) {
    if (!std::isfinite(steps) || steps == 0.0f) return false;
    const float safeSteps = std::clamp(steps, -100.0f, 100.0f);
    const float factor = std::pow(kWheelSpeedFactor, safeSteps);
    if (!std::isfinite(factor)) return false;
    const float nextScale = std::clamp(speedScale_ * factor, kMinSpeedScale, kMaxSpeedScale);
    if (nextScale == speedScale_) return false;
    speedScale_ = nextScale;
    return true;
}

float FpsCameraController::currentMovementSpeed(bool sprint, bool precision) const {
    float speed = settings_.movementSpeed * speedScale_;
    if (precision) {
        speed *= settings_.precisionMultiplier;
    } else if (sprint) {
        speed *= settings_.sprintMultiplier;
    }
    return speed;
}

void FpsCameraController::applyMouseLook(Camera& camera, float dxPixels, float dyPixels) const {
    if (!std::isfinite(dxPixels) || !std::isfinite(dyPixels)) return;
    if (dxPixels == 0.0f && dyPixels == 0.0f) return;
    const float radiansPerPixel = settings_.mouseSensitivity * kDegreesToRadians;
    const float yawDelta = -dxPixels * radiansPerPixel;
    const float vertical = settings_.invertY ? -dyPixels : dyPixels;
    const float pitchDelta = vertical * radiansPerPixel;
    if (!std::isfinite(yawDelta) || !std::isfinite(pitchDelta)) return;
    camera.rotateInPlace(yawDelta, pitchDelta);
}

Vec3 FpsCameraController::movementDirection(const Camera& camera,
                                            const FpsMovementInput& input) const {
    Vec3 direction(0.0f);
    if (input.forward) direction += camera.forward();
    if (input.back) direction -= camera.forward();
    if (input.right) direction += camera.right();
    if (input.left) direction -= camera.right();
    if (input.up) direction.y += 1.0f;
    if (input.down) direction.y -= 1.0f;
    if (!isFiniteVec3(direction)) return Vec3(0.0f);
    const float length = glm::length(direction);
    if (!std::isfinite(length) || length <= 1e-8f) return Vec3(0.0f);
    return direction / length;
}

bool FpsCameraController::moveCamera(Camera& camera, const FpsMovementInput& input,
                                     float dtSeconds) const {
    if (!std::isfinite(dtSeconds) || dtSeconds <= 0.0f) return false;
    if (!input.anyMovement()) return false;
    const Vec3 direction = movementDirection(camera, input);
    const float directionLength = glm::length(direction);
    if (!std::isfinite(directionLength) || directionLength <= 0.0f) return false;
    const float speed = currentMovementSpeed(input.sprint, input.precision);
    const float distance = speed * dtSeconds;
    if (!std::isfinite(speed) || !std::isfinite(distance) || distance <= 0.0f) return false;
    const Vec3 delta = direction * distance;
    if (!isFiniteVec3(delta)) return false;
    if (delta.x == 0.0f && delta.y == 0.0f && delta.z == 0.0f) return false;
    camera.fly(delta);
    return true;
}

} // namespace rme::renderer
