#include "renderer/RotateSnap.h"

#include "renderer/MoveSnap.h"

#include <cmath>

namespace rme::renderer {

namespace {

constexpr float kDegreesToRadians = kPi / 180.0f;
constexpr float kRadiansToDegrees = 180.0f / kPi;
constexpr float kMinDirectionLength = 1e-8f;

bool isFiniteVec3(const Vec3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

bool isValidDegreeStep(float step) {
    return std::isfinite(step) && step > 0.0f;
}

} // namespace

RotateSnapMode resolveRotateSnapMode(bool ctrl, bool shift) {
    switch (resolveModifierSnapMode(ctrl, shift)) {
    case MoveSnapMode::Free:
        return RotateSnapMode::Free;
    case MoveSnapMode::Standard:
        return RotateSnapMode::Standard;
    case MoveSnapMode::Fine:
        return RotateSnapMode::Fine;
    case MoveSnapMode::Grid:
        return RotateSnapMode::Free;
    }
    return RotateSnapMode::Free;
}

float rotateSnapStepDegrees(RotateSnapMode mode, const RotateSnapSettings& settings) {
    switch (mode) {
    case RotateSnapMode::Free:
        return 0.0f;
    case RotateSnapMode::Standard:
        return isValidDegreeStep(settings.standardStepDegrees) ? settings.standardStepDegrees : 1.0f;
    case RotateSnapMode::Fine:
        return isValidDegreeStep(settings.fineStepDegrees) ? settings.fineStepDegrees : 0.1f;
    }
    return 0.0f;
}

float snapRotationAngleDegrees(float rawDeltaDegrees, float stepDegrees) {
    return snapMoveDeltaComponent(rawDeltaDegrees, stepDegrees);
}

float snapRotationAngleRadians(float rawDeltaRadians, float stepDegrees) {
    if (!std::isfinite(rawDeltaRadians)) {
        return 0.0f;
    }
    const float snappedDegrees =
        snapRotationAngleDegrees(rawDeltaRadians * kRadiansToDegrees, stepDegrees);
    const float result = snappedDegrees * kDegreesToRadians;
    return std::isfinite(result) ? result : 0.0f;
}

float rotationAngleRadians(const Vec3& refDir, const Vec3& curDir, const Vec3& axis) {
    if (!isFiniteVec3(refDir) || !isFiniteVec3(curDir) || !isFiniteVec3(axis)) {
        return 0.0f;
    }

    const float refLen = glm::length(refDir);
    const float curLen = glm::length(curDir);
    const float axisLen = glm::length(axis);
    if (!std::isfinite(refLen) || !std::isfinite(curLen) || !std::isfinite(axisLen)
        || refLen < kMinDirectionLength || curLen < kMinDirectionLength
        || axisLen < kMinDirectionLength) {
        return 0.0f;
    }

    const Vec3 ref = refDir / refLen;
    const Vec3 cur = curDir / curLen;
    const Vec3 unitAxis = axis / axisLen;
    const Vec3 refPerp = ref - unitAxis * glm::dot(ref, unitAxis);
    const Vec3 curPerp = cur - unitAxis * glm::dot(cur, unitAxis);
    const float refPerpLen = glm::length(refPerp);
    const float curPerpLen = glm::length(curPerp);
    if (!std::isfinite(refPerpLen) || !std::isfinite(curPerpLen)
        || refPerpLen < kMinDirectionLength || curPerpLen < kMinDirectionLength) {
        return 0.0f;
    }
    const Vec3 refInPlane = refPerp / refPerpLen;
    const Vec3 curInPlane = curPerp / curPerpLen;
    const float sine = glm::dot(glm::cross(refInPlane, curInPlane), unitAxis);
    const float cosine = glm::dot(refInPlane, curInPlane);
    const float angle = std::atan2(sine, cosine);
    return std::isfinite(angle) ? angle : 0.0f;
}

} // namespace rme::renderer
