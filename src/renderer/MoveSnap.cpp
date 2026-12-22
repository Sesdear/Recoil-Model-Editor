#include "renderer/MoveSnap.h"

#include <cmath>

namespace rme::renderer {

namespace {

constexpr float kMinStep = 1e-6f;
constexpr float kMinAxisLength = 1e-8f;

bool isFiniteVec3(const Vec3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

bool isValidStep(float step) {
    return std::isfinite(step) && step > kMinStep;
}

Vec3 safeBasisAxis(const Mat3& basis, int index) {
    Vec3 axis = basis[index];
    if (!isFiniteVec3(axis)) {
        axis = Vec3(0.0f);
    }
    const float len = glm::length(axis);
    if (!std::isfinite(len) || len < kMinAxisLength) {
        Vec3 fallback(0.0f);
        fallback[index] = 1.0f;
        return fallback;
    }
    return axis / len;
}

} // namespace

MoveSnapMode resolveModifierSnapMode(bool ctrl, bool shift) {
    if (shift) {
        return MoveSnapMode::Fine;
    }
    if (ctrl) {
        return MoveSnapMode::Standard;
    }
    return MoveSnapMode::Free;
}

MoveSnapMode resolveMoveSnapMode(bool ctrl, bool shift, const MoveSnapSettings& settings) {
    const MoveSnapMode mode = resolveModifierSnapMode(ctrl, shift);
    if (mode == MoveSnapMode::Free && settings.gridSnapEnabled) {
        return MoveSnapMode::Grid;
    }
    return mode;
}

float moveSnapStep(MoveSnapMode mode, const MoveSnapSettings& settings) {
    switch (mode) {
    case MoveSnapMode::Free:
        return 0.0f;
    case MoveSnapMode::Standard:
        return isValidStep(settings.standardStep) ? settings.standardStep : 1.0f;
    case MoveSnapMode::Fine:
        return isValidStep(settings.fineStep) ? settings.fineStep : 0.10f;
    case MoveSnapMode::Grid:
        return isValidStep(settings.gridStep) ? settings.gridStep : 1.0f;
    }
    return 0.0f;
}

float snapMoveDeltaComponent(float rawDelta, float step) {
    if (!std::isfinite(rawDelta)) {
        return 0.0f;
    }
    if (!std::isfinite(step) || step <= 0.0f) {
        return rawDelta;
    }
    return std::round(rawDelta / step) * step;
}

Vec3 snapMoveDeltaWorld(const Vec3& rawDelta, const Mat3& basis, MoveConstraint constraint, float step) {
    if (!isFiniteVec3(rawDelta)) {
        return Vec3(0.0f);
    }

    bool useX = true;
    bool useY = true;
    bool useZ = true;
    switch (constraint) {
    case MoveConstraint::Free:
        break;
    case MoveConstraint::AxisX:
        useY = false;
        useZ = false;
        break;
    case MoveConstraint::AxisY:
        useX = false;
        useZ = false;
        break;
    case MoveConstraint::AxisZ:
        useX = false;
        useY = false;
        break;
    case MoveConstraint::PlaneXY:
        useZ = false;
        break;
    case MoveConstraint::PlaneXZ:
        useY = false;
        break;
    case MoveConstraint::PlaneYZ:
        useX = false;
        break;
    }

    const bool snap = std::isfinite(step) && step > 0.0f;
    const Vec3 axes[3] = {
        safeBasisAxis(basis, 0),
        safeBasisAxis(basis, 1),
        safeBasisAxis(basis, 2),
    };
    const bool useAxis[3] = {useX, useY, useZ};

    Vec3 result(0.0f);
    for (int i = 0; i < 3; ++i) {
        if (!useAxis[i]) {
            continue;
        }
        const float component = glm::dot(rawDelta, axes[i]);
        const float snapped = snap ? snapMoveDeltaComponent(component, step) : component;
        result += axes[i] * snapped;
    }
    return result;
}

} // namespace rme::renderer
