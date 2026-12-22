#include <gtest/gtest.h>

#include "renderer/RotateSnap.h"

#include <cmath>
#include <limits>

namespace rme::renderer {
namespace {

TEST(RotateSnapTest, ResolveRotateSnapModePriority) {
    EXPECT_EQ(static_cast<int>(resolveRotateSnapMode(false, false)),
              static_cast<int>(RotateSnapMode::Free));
    EXPECT_EQ(static_cast<int>(resolveRotateSnapMode(true, false)),
              static_cast<int>(RotateSnapMode::Standard));
    EXPECT_EQ(static_cast<int>(resolveRotateSnapMode(false, true)),
              static_cast<int>(RotateSnapMode::Fine));
    EXPECT_EQ(static_cast<int>(resolveRotateSnapMode(true, true)),
              static_cast<int>(RotateSnapMode::Fine));
}

TEST(RotateSnapTest, RotateSnapStepDegreesDefaultsCustomAndInvalidFallback) {
    const RotateSnapSettings defaults;
    EXPECT_NEAR(defaults.standardStepDegrees, 1.0f, 1e-6f);
    EXPECT_NEAR(defaults.fineStepDegrees, 0.1f, 1e-6f);
    EXPECT_NEAR(rotateSnapStepDegrees(RotateSnapMode::Standard, defaults), 1.0f, 1e-6f);
    EXPECT_NEAR(rotateSnapStepDegrees(RotateSnapMode::Fine, defaults), 0.1f, 1e-6f);
    EXPECT_EQ(rotateSnapStepDegrees(RotateSnapMode::Free, defaults), 0.0f);

    RotateSnapSettings custom;
    custom.standardStepDegrees = 2.5f;
    custom.fineStepDegrees = 0.25f;
    EXPECT_NEAR(rotateSnapStepDegrees(RotateSnapMode::Standard, custom), 2.5f, 1e-6f);
    EXPECT_NEAR(rotateSnapStepDegrees(RotateSnapMode::Fine, custom), 0.25f, 1e-6f);
    EXPECT_EQ(rotateSnapStepDegrees(RotateSnapMode::Free, custom), 0.0f);

    RotateSnapSettings bad;
    bad.standardStepDegrees = 0.0f;
    bad.fineStepDegrees = -0.5f;
    EXPECT_NEAR(rotateSnapStepDegrees(RotateSnapMode::Standard, bad), 1.0f, 1e-6f);
    EXPECT_NEAR(rotateSnapStepDegrees(RotateSnapMode::Fine, bad), 0.1f, 1e-6f);

    bad.standardStepDegrees = std::numeric_limits<float>::quiet_NaN();
    bad.fineStepDegrees = std::numeric_limits<float>::infinity();
    EXPECT_NEAR(rotateSnapStepDegrees(RotateSnapMode::Standard, bad), 1.0f, 1e-6f);
    EXPECT_NEAR(rotateSnapStepDegrees(RotateSnapMode::Fine, bad), 0.1f, 1e-6f);

    bad.standardStepDegrees = std::numeric_limits<float>::infinity();
    bad.fineStepDegrees = std::numeric_limits<float>::quiet_NaN();
    EXPECT_NEAR(rotateSnapStepDegrees(RotateSnapMode::Standard, bad), 1.0f, 1e-6f);
    EXPECT_NEAR(rotateSnapStepDegrees(RotateSnapMode::Fine, bad), 0.1f, 1e-6f);
}

TEST(RotateSnapTest, SnapRotationAngleDegreesRoundsRelativeToZero) {
    EXPECT_NEAR(snapRotationAngleDegrees(0.4f, 1.0f), 0.0f, 1e-6f);
    EXPECT_NEAR(snapRotationAngleDegrees(0.6f, 1.0f), 1.0f, 1e-6f);
    EXPECT_NEAR(snapRotationAngleDegrees(0.5f, 1.0f), 1.0f, 1e-6f);
    EXPECT_NEAR(snapRotationAngleDegrees(1.4f, 1.0f), 1.0f, 1e-6f);
    EXPECT_NEAR(snapRotationAngleDegrees(-0.6f, 1.0f), -1.0f, 1e-6f);
    EXPECT_NEAR(snapRotationAngleDegrees(-0.5f, 1.0f), -1.0f, 1e-6f);
    EXPECT_NEAR(snapRotationAngleDegrees(-0.4f, 1.0f), 0.0f, 1e-6f);

    EXPECT_NEAR(snapRotationAngleDegrees(0.04f, 0.1f), 0.0f, 1e-5f);
    EXPECT_NEAR(snapRotationAngleDegrees(0.06f, 0.1f), 0.1f, 1e-5f);
    EXPECT_NEAR(snapRotationAngleDegrees(0.15f, 0.1f), 0.2f, 1e-5f);
    EXPECT_NEAR(snapRotationAngleDegrees(0.16f, 0.1f), 0.2f, 1e-5f);
    EXPECT_NEAR(snapRotationAngleDegrees(-0.06f, 0.1f), -0.1f, 1e-5f);
    EXPECT_NEAR(snapRotationAngleDegrees(-0.04f, 0.1f), 0.0f, 1e-5f);
}

TEST(RotateSnapTest, SnapRotationAngleDegreesInvalidInputs) {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();

    EXPECT_NEAR(snapRotationAngleDegrees(0.37f, 0.0f), 0.37f, 1e-6f);
    EXPECT_NEAR(snapRotationAngleDegrees(0.37f, -1.0f), 0.37f, 1e-6f);
    EXPECT_NEAR(snapRotationAngleDegrees(0.37f, nan), 0.37f, 1e-6f);
    EXPECT_NEAR(snapRotationAngleDegrees(0.37f, inf), 0.37f, 1e-6f);

    EXPECT_EQ(snapRotationAngleDegrees(nan, 1.0f), 0.0f);
    EXPECT_EQ(snapRotationAngleDegrees(inf, 1.0f), 0.0f);
    EXPECT_EQ(snapRotationAngleDegrees(-inf, 1.0f), 0.0f);
    EXPECT_EQ(snapRotationAngleDegrees(nan, 0.0f), 0.0f);
    EXPECT_EQ(snapRotationAngleDegrees(inf, nan), 0.0f);
    EXPECT_TRUE(std::isfinite(snapRotationAngleDegrees(inf, 0.1f)));
}

TEST(RotateSnapTest, SnapRotationAngleRadiansMatchesDegrees) {
    constexpr float degToRad = kPi / 180.0f;

    EXPECT_NEAR(snapRotationAngleRadians(1.2f * degToRad, 1.0f), 1.0f * degToRad, 1e-5f);
    EXPECT_NEAR(snapRotationAngleRadians(1.6f * degToRad, 1.0f), 2.0f * degToRad, 1e-5f);
    EXPECT_NEAR(snapRotationAngleRadians(-1.6f * degToRad, 1.0f), -2.0f * degToRad, 1e-5f);
    EXPECT_NEAR(snapRotationAngleRadians(0.06f * degToRad, 0.1f), 0.1f * degToRad, 1e-6f);
    EXPECT_NEAR(snapRotationAngleRadians(0.04f * degToRad, 0.1f), 0.0f, 1e-6f);

    const float raw = 0.37f;
    EXPECT_NEAR(snapRotationAngleRadians(raw, 0.0f), raw, 1e-6f);
    EXPECT_NEAR(snapRotationAngleRadians(raw, -1.0f), raw, 1e-6f);
    EXPECT_NEAR(snapRotationAngleRadians(raw, std::numeric_limits<float>::quiet_NaN()), raw,
                1e-6f);
}

TEST(RotateSnapTest, SnapRotationAngleRadiansInvalidInputs) {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();

    EXPECT_EQ(snapRotationAngleRadians(nan, 1.0f), 0.0f);
    EXPECT_EQ(snapRotationAngleRadians(inf, 1.0f), 0.0f);
    EXPECT_EQ(snapRotationAngleRadians(-inf, 1.0f), 0.0f);
    EXPECT_EQ(snapRotationAngleRadians(nan, 0.0f), 0.0f);
    EXPECT_EQ(snapRotationAngleRadians(inf, nan), 0.0f);
}

TEST(RotateSnapTest, RotationAngleRadiansCardinalAngles) {
    const Vec3 x(1.0f, 0.0f, 0.0f);
    const Vec3 y(0.0f, 1.0f, 0.0f);
    const Vec3 z(0.0f, 0.0f, 1.0f);

    EXPECT_NEAR(rotationAngleRadians(x, x, z), 0.0f, 1e-5f);
    EXPECT_NEAR(rotationAngleRadians(x, y, z), kPi * 0.5f, 1e-5f);
    EXPECT_NEAR(rotationAngleRadians(x, -y, z), -kPi * 0.5f, 1e-5f);
    EXPECT_NEAR(rotationAngleRadians(y, x, z), -kPi * 0.5f, 1e-5f);

    const float halfTurn = rotationAngleRadians(x, -x, z);
    EXPECT_TRUE(std::isfinite(halfTurn));
    EXPECT_NEAR(std::abs(halfTurn), kPi, 1e-4f);
}

TEST(RotateSnapTest, RotationAngleRadiansNonUnitAndArbitraryAxis) {
    EXPECT_NEAR(rotationAngleRadians(Vec3(2.0f, 0.0f, 0.0f), Vec3(0.0f, 3.0f, 0.0f),
                                     Vec3(0.0f, 0.0f, 5.0f)),
                kPi * 0.5f, 1e-5f);

    const Vec3 axis(1.0f, 1.0f, 1.0f);
    const Vec3 ref(1.0f, 0.0f, 0.0f);
    const Quat q = glm::angleAxis(kPi * 0.25f, glm::normalize(axis));
    const Vec3 cur = q * ref;
    EXPECT_NEAR(rotationAngleRadians(ref, cur, axis), kPi * 0.25f, 1e-5f);
    EXPECT_NEAR(rotationAngleRadians(ref * 4.0f, cur * 0.5f, axis * 7.0f), kPi * 0.25f,
                1e-5f);
    EXPECT_NEAR(rotationAngleRadians(ref, cur, -axis), -kPi * 0.25f, 1e-5f);
}

TEST(RotateSnapTest, RotationAngleRadiansInvalidOrDegenerateInputs) {
    const Vec3 x(1.0f, 0.0f, 0.0f);
    const Vec3 y(0.0f, 1.0f, 0.0f);
    const Vec3 z(0.0f, 0.0f, 1.0f);
    const Vec3 zero(0.0f);
    const Vec3 nanVec(std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f);
    const Vec3 infVec(0.0f, std::numeric_limits<float>::infinity(), 0.0f);

    EXPECT_EQ(rotationAngleRadians(zero, y, z), 0.0f);
    EXPECT_EQ(rotationAngleRadians(x, zero, z), 0.0f);
    EXPECT_EQ(rotationAngleRadians(x, y, zero), 0.0f);
    EXPECT_EQ(rotationAngleRadians(nanVec, y, z), 0.0f);
    EXPECT_EQ(rotationAngleRadians(x, infVec, z), 0.0f);
    EXPECT_EQ(rotationAngleRadians(x, y, nanVec), 0.0f);
    EXPECT_EQ(rotationAngleRadians(x, y, infVec), 0.0f);
    EXPECT_TRUE(std::isfinite(rotationAngleRadians(nanVec, infVec, zero)));
}

} // namespace
} // namespace rme::renderer
