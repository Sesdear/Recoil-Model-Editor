#include <gtest/gtest.h>

#include "TestUtils.h"
#include "core/Transform.h"
#include "renderer/MoveSnap.h"

#include <cmath>
#include <limits>

namespace rme::renderer {
namespace {

using namespace rme::test;

Mat3 rotatedBasis90Z() {
    const Mat4 rotation = glm::rotate(Mat4(1.0f), kPi * 0.5f, Vec3(0.0f, 0.0f, 1.0f));
    return Mat3(rotation);
}

TEST(MoveSnapTest, ResolveMoveSnapModePriority) {
    MoveSnapSettings settings;
    settings.gridSnapEnabled = false;
    EXPECT_EQ(static_cast<int>(resolveMoveSnapMode(false, false, settings)),
              static_cast<int>(MoveSnapMode::Free));
    EXPECT_EQ(static_cast<int>(resolveMoveSnapMode(true, false, settings)),
              static_cast<int>(MoveSnapMode::Standard));
    EXPECT_EQ(static_cast<int>(resolveMoveSnapMode(false, true, settings)),
              static_cast<int>(MoveSnapMode::Fine));
    EXPECT_EQ(static_cast<int>(resolveMoveSnapMode(true, true, settings)),
              static_cast<int>(MoveSnapMode::Fine));

    settings.gridSnapEnabled = true;
    EXPECT_EQ(static_cast<int>(resolveMoveSnapMode(false, false, settings)),
              static_cast<int>(MoveSnapMode::Grid));
    EXPECT_EQ(static_cast<int>(resolveMoveSnapMode(true, false, settings)),
              static_cast<int>(MoveSnapMode::Standard));
    EXPECT_EQ(static_cast<int>(resolveMoveSnapMode(false, true, settings)),
              static_cast<int>(MoveSnapMode::Fine));
    EXPECT_EQ(static_cast<int>(resolveMoveSnapMode(true, true, settings)),
              static_cast<int>(MoveSnapMode::Fine));
}

TEST(MoveSnapTest, MoveSnapStepDefaultsCustomAndInvalidFallback) {
    const MoveSnapSettings defaults;
    EXPECT_NEAR(defaults.standardStep, 1.0f, 1e-6f);
    EXPECT_NEAR(defaults.fineStep, 0.1f, 1e-6f);
    EXPECT_NEAR(moveSnapStep(MoveSnapMode::Standard, defaults), 1.0f, 1e-6f);
    EXPECT_NEAR(moveSnapStep(MoveSnapMode::Fine, defaults), 0.1f, 1e-6f);
    EXPECT_NEAR(moveSnapStep(MoveSnapMode::Grid, defaults), 1.0f, 1e-6f);
    EXPECT_EQ(moveSnapStep(MoveSnapMode::Free, defaults), 0.0f);

    MoveSnapSettings custom;
    custom.standardStep = 2.5f;
    custom.fineStep = 0.25f;
    custom.gridStep = 0.5f;
    custom.gridSnapEnabled = true;
    EXPECT_NEAR(moveSnapStep(MoveSnapMode::Standard, custom), 2.5f, 1e-6f);
    EXPECT_NEAR(moveSnapStep(MoveSnapMode::Fine, custom), 0.25f, 1e-6f);
    EXPECT_NEAR(moveSnapStep(MoveSnapMode::Grid, custom), 0.5f, 1e-6f);
    EXPECT_EQ(moveSnapStep(MoveSnapMode::Free, custom), 0.0f);

    MoveSnapSettings bad;
    bad.standardStep = 0.0f;
    bad.fineStep = -0.5f;
    bad.gridStep = std::numeric_limits<float>::quiet_NaN();
    EXPECT_NEAR(moveSnapStep(MoveSnapMode::Standard, bad), 1.0f, 1e-6f);
    EXPECT_NEAR(moveSnapStep(MoveSnapMode::Fine, bad), 0.1f, 1e-6f);
    const float gridStep = moveSnapStep(MoveSnapMode::Grid, bad);
    EXPECT_TRUE(std::isfinite(gridStep));
    EXPECT_GT(gridStep, 0.0f);

    bad.standardStep = std::numeric_limits<float>::quiet_NaN();
    bad.fineStep = std::numeric_limits<float>::infinity();
    EXPECT_NEAR(moveSnapStep(MoveSnapMode::Standard, bad), 1.0f, 1e-6f);
    EXPECT_NEAR(moveSnapStep(MoveSnapMode::Fine, bad), 0.1f, 1e-6f);
}

TEST(MoveSnapTest, SnapMoveDeltaComponentRoundsRelativeToZero) {
    EXPECT_NEAR(snapMoveDeltaComponent(0.4f, 1.0f), 0.0f, 1e-6f);
    EXPECT_NEAR(snapMoveDeltaComponent(0.6f, 1.0f), 1.0f, 1e-6f);
    EXPECT_NEAR(snapMoveDeltaComponent(0.7f, 1.0f), 1.0f, 1e-6f);
    EXPECT_NEAR(snapMoveDeltaComponent(-0.6f, 1.0f), -1.0f, 1e-6f);

    EXPECT_NEAR(snapMoveDeltaComponent(0.04f, 0.1f), 0.0f, 1e-5f);
    EXPECT_NEAR(snapMoveDeltaComponent(0.06f, 0.1f), 0.1f, 1e-5f);
    EXPECT_NEAR(snapMoveDeltaComponent(0.16f, 0.1f), 0.2f, 1e-5f);
    EXPECT_NEAR(snapMoveDeltaComponent(-0.06f, 0.1f), -0.1f, 1e-5f);
}

TEST(MoveSnapTest, SnapMoveDeltaComponentInvalidInputs) {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();

    EXPECT_NEAR(snapMoveDeltaComponent(0.37f, 0.0f), 0.37f, 1e-6f);
    EXPECT_NEAR(snapMoveDeltaComponent(0.37f, -1.0f), 0.37f, 1e-6f);
    EXPECT_NEAR(snapMoveDeltaComponent(0.37f, nan), 0.37f, 1e-6f);

    EXPECT_EQ(snapMoveDeltaComponent(nan, 1.0f), 0.0f);
    EXPECT_EQ(snapMoveDeltaComponent(inf, 1.0f), 0.0f);
    EXPECT_EQ(snapMoveDeltaComponent(-inf, 1.0f), 0.0f);
    EXPECT_EQ(snapMoveDeltaComponent(nan, 0.0f), 0.0f);
    EXPECT_EQ(snapMoveDeltaComponent(inf, nan), 0.0f);
    EXPECT_TRUE(std::isfinite(snapMoveDeltaComponent(inf, 0.1f)));
}

TEST(MoveSnapTest, SnapMoveDeltaWorldIdentityConstraints) {
    const Mat3 identity(1.0f);
    const Vec3 raw(0.6f, 1.4f, -1.6f);

    EXPECT_VEC3_NEAR(snapMoveDeltaWorld(raw, identity, MoveConstraint::AxisX, 1.0f),
                     Vec3(1.0f, 0.0f, 0.0f), 1e-5f);
    EXPECT_VEC3_NEAR(snapMoveDeltaWorld(raw, identity, MoveConstraint::AxisY, 1.0f),
                     Vec3(0.0f, 1.0f, 0.0f), 1e-5f);
    EXPECT_VEC3_NEAR(snapMoveDeltaWorld(raw, identity, MoveConstraint::AxisZ, 1.0f),
                     Vec3(0.0f, 0.0f, -2.0f), 1e-5f);
    EXPECT_VEC3_NEAR(snapMoveDeltaWorld(raw, identity, MoveConstraint::PlaneXY, 1.0f),
                     Vec3(1.0f, 1.0f, 0.0f), 1e-5f);
    EXPECT_VEC3_NEAR(snapMoveDeltaWorld(raw, identity, MoveConstraint::PlaneXZ, 1.0f),
                     Vec3(1.0f, 0.0f, -2.0f), 1e-5f);
    EXPECT_VEC3_NEAR(snapMoveDeltaWorld(raw, identity, MoveConstraint::PlaneYZ, 1.0f),
                     Vec3(0.0f, 1.0f, -2.0f), 1e-5f);
    EXPECT_VEC3_NEAR(snapMoveDeltaWorld(raw, identity, MoveConstraint::Free, 1.0f),
                     Vec3(1.0f, 1.0f, -2.0f), 1e-5f);
}

TEST(MoveSnapTest, SnapMoveDeltaWorldRotatedBasis) {
    const Mat3 basis = rotatedBasis90Z();
    const Vec3 coefficients(0.6f, 1.4f, -1.6f);
    const Vec3 raw = basis * coefficients;

    auto expected = [&basis](const Vec3& c) { return basis * c; };
    EXPECT_VEC3_NEAR(snapMoveDeltaWorld(raw, basis, MoveConstraint::AxisX, 1.0f),
                     expected(Vec3(1.0f, 0.0f, 0.0f)), 1e-4f);
    EXPECT_VEC3_NEAR(snapMoveDeltaWorld(raw, basis, MoveConstraint::AxisY, 1.0f),
                     expected(Vec3(0.0f, 1.0f, 0.0f)), 1e-4f);
    EXPECT_VEC3_NEAR(snapMoveDeltaWorld(raw, basis, MoveConstraint::AxisZ, 1.0f),
                     expected(Vec3(0.0f, 0.0f, -2.0f)), 1e-4f);
    EXPECT_VEC3_NEAR(snapMoveDeltaWorld(raw, basis, MoveConstraint::PlaneXY, 1.0f),
                     expected(Vec3(1.0f, 1.0f, 0.0f)), 1e-4f);
    EXPECT_VEC3_NEAR(snapMoveDeltaWorld(raw, basis, MoveConstraint::PlaneXZ, 1.0f),
                     expected(Vec3(1.0f, 0.0f, -2.0f)), 1e-4f);
    EXPECT_VEC3_NEAR(snapMoveDeltaWorld(raw, basis, MoveConstraint::PlaneYZ, 1.0f),
                     expected(Vec3(0.0f, 1.0f, -2.0f)), 1e-4f);
    EXPECT_VEC3_NEAR(snapMoveDeltaWorld(raw, basis, MoveConstraint::Free, 1.0f),
                     expected(Vec3(1.0f, 1.0f, -2.0f)), 1e-4f);
}

TEST(MoveSnapTest, SnapMoveDeltaWorldInvalidStepKeepsUnroundedProjection) {
    const Mat3 identity(1.0f);
    const Vec3 raw(0.35f, 0.45f, 0.55f);
    const float nan = std::numeric_limits<float>::quiet_NaN();
    for (float step : {0.0f, -1.0f, nan}) {
        SCOPED_TRACE(step);
        EXPECT_VEC3_NEAR(snapMoveDeltaWorld(raw, identity, MoveConstraint::AxisX, step),
                         Vec3(raw.x, 0.0f, 0.0f), 1e-5f);
        EXPECT_VEC3_NEAR(snapMoveDeltaWorld(raw, identity, MoveConstraint::AxisY, step),
                         Vec3(0.0f, raw.y, 0.0f), 1e-5f);
        EXPECT_VEC3_NEAR(snapMoveDeltaWorld(raw, identity, MoveConstraint::AxisZ, step),
                         Vec3(0.0f, 0.0f, raw.z), 1e-5f);
        EXPECT_VEC3_NEAR(snapMoveDeltaWorld(raw, identity, MoveConstraint::PlaneXY, step),
                         Vec3(raw.x, raw.y, 0.0f), 1e-5f);
        EXPECT_VEC3_NEAR(snapMoveDeltaWorld(raw, identity, MoveConstraint::PlaneXZ, step),
                         Vec3(raw.x, 0.0f, raw.z), 1e-5f);
        EXPECT_VEC3_NEAR(snapMoveDeltaWorld(raw, identity, MoveConstraint::PlaneYZ, step),
                         Vec3(0.0f, raw.y, raw.z), 1e-5f);
        EXPECT_VEC3_NEAR(snapMoveDeltaWorld(raw, identity, MoveConstraint::Free, step), raw,
                         1e-5f);
    }

    const Mat3 basis = rotatedBasis90Z();
    const Vec3 coefficients(0.35f, 0.45f, 0.55f);
    const Vec3 rawRotated = basis * coefficients;
    EXPECT_VEC3_NEAR(snapMoveDeltaWorld(rawRotated, basis, MoveConstraint::PlaneXZ, 0.0f),
                     basis * Vec3(coefficients.x, 0.0f, coefficients.z), 1e-4f);
    EXPECT_VEC3_NEAR(snapMoveDeltaWorld(rawRotated, basis, MoveConstraint::AxisY, nan),
                     basis * Vec3(0.0f, coefficients.y, 0.0f), 1e-4f);
}

TEST(MoveSnapTest, SnapMoveDeltaWorldNonFiniteInputProducesFiniteOutput) {
    const Mat3 identity(1.0f);
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    const Vec3 raws[] = {
        Vec3(nan, 0.0f, 0.0f),
        Vec3(0.0f, inf, 0.0f),
        Vec3(-inf, nan, inf),
    };
    const MoveConstraint constraints[] = {
        MoveConstraint::Free, MoveConstraint::AxisX, MoveConstraint::PlaneXY,
    };
    for (const Vec3& raw : raws) {
        for (MoveConstraint constraint : constraints) {
            SCOPED_TRACE(static_cast<int>(constraint));
            EXPECT_TRUE(rme::isFinite(snapMoveDeltaWorld(raw, identity, constraint, 1.0f)));
            EXPECT_TRUE(rme::isFinite(snapMoveDeltaWorld(raw, identity, constraint, nan)));
        }
    }
}

} // namespace
} // namespace rme::renderer
