#include <gtest/gtest.h>

#include "TestUtils.h"
#include "renderer/Camera.h"
#include "renderer/FpsCameraController.h"

#include <cmath>
#include <limits>

namespace rme::renderer {
namespace {

using namespace rme::test;

constexpr float kDegreesToRadians = kPi / 180.0f;
constexpr float kCameraPitchLimit = 1.5620697f; // 89.5 degrees

bool isFiniteVec3(const Vec3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

Camera makeCamera(float yaw, float pitch, const Vec3& target = Vec3(0.0f),
                  float distance = 10.0f) {
    Camera camera;
    camera.setOrbit(target, distance, yaw, pitch);
    return camera;
}

TEST(FpsCameraControllerTest, DefaultSettingsAndSanitize) {
    const FpsCameraSettings defaults;
    FpsCameraController controller;
    EXPECT_FLOAT_EQ(controller.settings().movementSpeed, defaults.movementSpeed);
    EXPECT_FLOAT_EQ(controller.settings().mouseSensitivity, defaults.mouseSensitivity);
    EXPECT_FLOAT_EQ(controller.settings().sprintMultiplier, defaults.sprintMultiplier);
    EXPECT_FLOAT_EQ(controller.settings().precisionMultiplier, defaults.precisionMultiplier);
    EXPECT_FALSE(controller.settings().invertY);

    FpsCameraSettings invalid;
    invalid.movementSpeed = std::numeric_limits<float>::quiet_NaN();
    invalid.mouseSensitivity = std::numeric_limits<float>::infinity();
    invalid.sprintMultiplier = 0.0f;
    invalid.precisionMultiplier = -1.0f;
    invalid.invertY = true;
    const FpsCameraSettings sanitized = sanitizeFpsCameraSettings(invalid);
    EXPECT_FLOAT_EQ(sanitized.movementSpeed, defaults.movementSpeed);
    EXPECT_FLOAT_EQ(sanitized.mouseSensitivity, defaults.mouseSensitivity);
    EXPECT_FLOAT_EQ(sanitized.sprintMultiplier, defaults.sprintMultiplier);
    EXPECT_FLOAT_EQ(sanitized.precisionMultiplier, defaults.precisionMultiplier);
    EXPECT_TRUE(sanitized.invertY);

    controller.setSettings(invalid);
    EXPECT_FLOAT_EQ(controller.settings().movementSpeed, defaults.movementSpeed);
    EXPECT_FLOAT_EQ(controller.settings().mouseSensitivity, defaults.mouseSensitivity);
    EXPECT_FLOAT_EQ(controller.settings().sprintMultiplier, defaults.sprintMultiplier);
    EXPECT_FLOAT_EQ(controller.settings().precisionMultiplier, defaults.precisionMultiplier);
    EXPECT_TRUE(controller.settings().invertY);
}

TEST(FpsCameraControllerTest, SanitizeClampsMultipliersAndKeepsValidValues) {
    FpsCameraSettings settings;
    settings.movementSpeed = 25.0f;
    settings.mouseSensitivity = 0.4f;
    settings.sprintMultiplier = 1000.0f;
    settings.precisionMultiplier = 0.0001f;
    settings.invertY = true;

    FpsCameraSettings out = sanitizeFpsCameraSettings(settings);
    EXPECT_FLOAT_EQ(out.movementSpeed, 25.0f);
    EXPECT_FLOAT_EQ(out.mouseSensitivity, 0.4f);
    EXPECT_GE(out.sprintMultiplier, 1.0f);
    EXPECT_LE(out.sprintMultiplier, 100.0f);
    EXPECT_GE(out.precisionMultiplier, 0.01f);
    EXPECT_LE(out.precisionMultiplier, 1.0f);
    EXPECT_TRUE(out.invertY);

    settings.sprintMultiplier = 0.25f;
    settings.precisionMultiplier = 5.0f;
    out = sanitizeFpsCameraSettings(settings);
    EXPECT_GE(out.sprintMultiplier, 1.0f);
    EXPECT_LE(out.precisionMultiplier, 1.0f);

    settings.movementSpeed = -3.0f;
    settings.mouseSensitivity = std::numeric_limits<float>::quiet_NaN();
    settings.sprintMultiplier = std::numeric_limits<float>::infinity();
    settings.precisionMultiplier = 0.0f;
    out = sanitizeFpsCameraSettings(settings);
    const FpsCameraSettings defaults;
    EXPECT_FLOAT_EQ(out.movementSpeed, defaults.movementSpeed);
    EXPECT_FLOAT_EQ(out.mouseSensitivity, defaults.mouseSensitivity);
    EXPECT_FLOAT_EQ(out.sprintMultiplier, defaults.sprintMultiplier);
    EXPECT_FLOAT_EQ(out.precisionMultiplier, defaults.precisionMultiplier);
}

TEST(FpsCameraControllerTest, MouseLookRotatesInExpectedDirectionsAndPreservesEye) {
    FpsCameraSettings settings;
    settings.mouseSensitivity = 0.5f;
    FpsCameraController controller;
    controller.setSettings(settings);

    Camera camera = makeCamera(0.0f, 0.0f, Vec3(1.0f, 2.0f, 3.0f), 8.0f);
    const Vec3 eyeBefore = camera.eye();

    controller.applyMouseLook(camera, 100.0f, 0.0f);
    EXPECT_TRUE(isFiniteVec3(camera.forward()));
    EXPECT_VEC3_NEAR(camera.eye(), eyeBefore, 1e-4f);
    EXPECT_LT(camera.yaw(), 0.0f);
    EXPECT_GT(camera.forward().x, 0.5f);
    EXPECT_NEAR(camera.pitch(), 0.0f, 1e-5f);

    Camera other = makeCamera(0.0f, 0.0f);
    controller.applyMouseLook(other, -100.0f, 0.0f);
    EXPECT_GT(other.yaw(), 0.0f);
    EXPECT_LT(other.forward().x, -0.5f);

    Camera down = makeCamera(0.0f, 0.0f);
    controller.applyMouseLook(down, 0.0f, 100.0f);
    EXPECT_GT(down.pitch(), 0.0f);
    EXPECT_LT(down.forward().y, -0.5f);

    Camera up = makeCamera(0.0f, 0.0f);
    controller.applyMouseLook(up, 0.0f, -100.0f);
    EXPECT_LT(up.pitch(), 0.0f);
    EXPECT_GT(up.forward().y, 0.5f);
}

TEST(FpsCameraControllerTest, InvertYFlipsVerticalLookOnly) {
    FpsCameraSettings settings;
    settings.mouseSensitivity = 0.5f;
    FpsCameraController normal;
    normal.setSettings(settings);
    settings.invertY = true;
    FpsCameraController inverted;
    inverted.setSettings(settings);

    Camera a = makeCamera(0.3f, 0.1f);
    Camera b = a;
    normal.applyMouseLook(a, 40.0f, 60.0f);
    inverted.applyMouseLook(b, 40.0f, 60.0f);

    EXPECT_NEAR(a.yaw(), b.yaw(), 1e-5f);
    EXPECT_NEAR(a.pitch(), 0.1f + 60.0f * 0.5f * kDegreesToRadians, 1e-4f);
    EXPECT_NEAR(b.pitch(), 0.1f - 60.0f * 0.5f * kDegreesToRadians, 1e-4f);
    EXPECT_NEAR(a.pitch() + b.pitch(), 0.2f, 1e-4f);
    EXPECT_VEC3_NEAR(a.eye(), b.eye(), 1e-4f);
}

TEST(FpsCameraControllerTest, MouseSensitivityScalesRotation) {
    FpsCameraController slow;
    FpsCameraSettings slowSettings;
    slowSettings.mouseSensitivity = 0.25f;
    slow.setSettings(slowSettings);
    FpsCameraController fast;
    FpsCameraSettings fastSettings;
    fastSettings.mouseSensitivity = 0.5f;
    fast.setSettings(fastSettings);

    Camera a = makeCamera(0.2f, 0.1f);
    Camera b = a;
    slow.applyMouseLook(a, 80.0f, -40.0f);
    fast.applyMouseLook(b, 80.0f, -40.0f);

    const float dyawA = a.yaw() - 0.2f;
    const float dyawB = b.yaw() - 0.2f;
    const float dpitchA = a.pitch() - 0.1f;
    const float dpitchB = b.pitch() - 0.1f;
    EXPECT_NEAR(dyawB, 2.0f * dyawA, 1e-4f);
    EXPECT_NEAR(dpitchB, 2.0f * dpitchA, 1e-4f);
}

TEST(FpsCameraControllerTest, MouseLookIsContinuousAndClampsPitch) {
    FpsCameraSettings settings;
    settings.mouseSensitivity = 1.0f;
    FpsCameraController controller;
    controller.setSettings(settings);

    Camera oneStep = makeCamera(0.0f, 0.0f, Vec3(2.0f, -1.0f, 0.5f), 9.0f);
    Camera twoSteps = oneStep;
    controller.applyMouseLook(oneStep, 90.0f, 0.0f);
    controller.applyMouseLook(twoSteps, 45.0f, 0.0f);
    controller.applyMouseLook(twoSteps, 45.0f, 0.0f);
    EXPECT_VEC3_NEAR(oneStep.forward(), twoSteps.forward(), 1e-4f);
    EXPECT_VEC3_NEAR(oneStep.eye(), twoSteps.eye(), 1e-4f);

    Camera wrapped = makeCamera(0.0f, 0.0f);
    const Vec3 forwardBefore = wrapped.forward();
    controller.applyMouseLook(wrapped, 360.0f, 0.0f);
    EXPECT_LE(std::fabs(wrapped.yaw()), kPi + 1e-4f);
    EXPECT_VEC3_NEAR(wrapped.forward(), forwardBefore, 1e-4f);

    controller.applyMouseLook(wrapped, 0.0f, 100000.0f);
    EXPECT_LE(wrapped.pitch(), kCameraPitchLimit + 1e-5f);
    EXPECT_GE(wrapped.pitch(), -kCameraPitchLimit - 1e-5f);
    EXPECT_GT(wrapped.forward().y, -1.0f);
    EXPECT_TRUE(isFiniteVec3(wrapped.forward()));
    EXPECT_TRUE(isFiniteVec3(wrapped.right()));
    EXPECT_TRUE(isFiniteVec3(wrapped.up()));
    EXPECT_NEAR(glm::length(wrapped.right()), 1.0f, 1e-4f);
    EXPECT_NEAR(glm::length(wrapped.up()), 1.0f, 1e-4f);
    EXPECT_NEAR(glm::dot(wrapped.right(), wrapped.forward()), 0.0f, 1e-4f);

    controller.applyMouseLook(wrapped, 0.0f, -100000.0f);
    EXPECT_NEAR(wrapped.pitch(), -kCameraPitchLimit, 1e-4f);
    EXPECT_TRUE(isFiniteVec3(wrapped.forward()));

    const Vec3 eyeBeforeInvalid = wrapped.eye();
    const float yawBeforeInvalid = wrapped.yaw();
    const float pitchBeforeInvalid = wrapped.pitch();
    controller.applyMouseLook(wrapped, std::numeric_limits<float>::quiet_NaN(), 0.0f);
    controller.applyMouseLook(wrapped, 0.0f, std::numeric_limits<float>::infinity());
    EXPECT_FLOAT_EQ(wrapped.yaw(), yawBeforeInvalid);
    EXPECT_FLOAT_EQ(wrapped.pitch(), pitchBeforeInvalid);
    EXPECT_VEC3_NEAR(wrapped.eye(), eyeBeforeInvalid, 1e-6f);
}

TEST(FpsCameraControllerTest, MovementDirectionsAreCameraRelative) {
    FpsCameraController controller;
    FpsMovementInput input;
    Camera front = makeCamera(0.0f, 0.0f);

    input.forward = true;
    EXPECT_VEC3_NEAR(controller.movementDirection(front, input), Vec3(0.0f, 0.0f, -1.0f),
                     1e-5f);
    input = {};
    input.back = true;
    EXPECT_VEC3_NEAR(controller.movementDirection(front, input), Vec3(0.0f, 0.0f, 1.0f), 1e-5f);
    input = {};
    input.right = true;
    EXPECT_VEC3_NEAR(controller.movementDirection(front, input), Vec3(1.0f, 0.0f, 0.0f), 1e-5f);
    input = {};
    input.left = true;
    EXPECT_VEC3_NEAR(controller.movementDirection(front, input), Vec3(-1.0f, 0.0f, 0.0f), 1e-5f);
    input = {};
    input.up = true;
    EXPECT_VEC3_NEAR(controller.movementDirection(front, input), Vec3(0.0f, 1.0f, 0.0f), 1e-5f);
    input = {};
    input.down = true;
    EXPECT_VEC3_NEAR(controller.movementDirection(front, input), Vec3(0.0f, -1.0f, 0.0f), 1e-5f);

    const Camera pitched = makeCamera(1.1f, 0.45f, Vec3(1.0f, 2.0f, 3.0f), 7.0f);
    input = {};
    input.forward = true;
    EXPECT_VEC3_NEAR(controller.movementDirection(pitched, input), pitched.forward(), 1e-5f);
    input = {};
    input.back = true;
    EXPECT_VEC3_NEAR(controller.movementDirection(pitched, input), -pitched.forward(), 1e-5f);
    input = {};
    input.right = true;
    EXPECT_VEC3_NEAR(controller.movementDirection(pitched, input), pitched.right(), 1e-5f);
    input = {};
    input.left = true;
    EXPECT_VEC3_NEAR(controller.movementDirection(pitched, input), -pitched.right(), 1e-5f);
    input = {};
    input.up = true;
    EXPECT_VEC3_NEAR(controller.movementDirection(pitched, input), Vec3(0.0f, 1.0f, 0.0f), 1e-5f);
    input = {};
    input.down = true;
    EXPECT_VEC3_NEAR(controller.movementDirection(pitched, input), Vec3(0.0f, -1.0f, 0.0f),
                     1e-5f);

    const Camera turned = makeCamera(kPi * 0.5f, 0.0f);
    input = {};
    input.forward = true;
    EXPECT_VEC3_NEAR(controller.movementDirection(turned, input), Vec3(-1.0f, 0.0f, 0.0f), 1e-5f);
    input = {};
    input.right = true;
    EXPECT_VEC3_NEAR(controller.movementDirection(turned, input), Vec3(0.0f, 0.0f, -1.0f), 1e-5f);
}

TEST(FpsCameraControllerTest, DiagonalMovementIsNormalized) {
    FpsCameraController controller;
    const Camera camera = makeCamera(0.7f, 0.35f);

    FpsMovementInput forward;
    forward.forward = true;
    const Vec3 w = controller.movementDirection(camera, forward);

    FpsMovementInput diagonal;
    diagonal.forward = true;
    diagonal.right = true;
    const Vec3 wd = controller.movementDirection(camera, diagonal);

    EXPECT_NEAR(glm::length(w), 1.0f, 1e-5f);
    EXPECT_NEAR(glm::length(wd), 1.0f, 1e-5f);
    EXPECT_NEAR(glm::length(wd), glm::length(w), 1e-5f);
    EXPECT_VEC3_NEAR(wd, glm::normalize(camera.forward() + camera.right()), 1e-5f);

    FpsMovementInput combo;
    combo.forward = true;
    combo.right = true;
    combo.up = true;
    combo.down = true;
    EXPECT_NEAR(glm::length(controller.movementDirection(camera, combo)), 1.0f, 1e-5f);

    FpsMovementInput threeAxis;
    threeAxis.forward = true;
    threeAxis.right = true;
    threeAxis.up = true;
    EXPECT_NEAR(glm::length(controller.movementDirection(camera, threeAxis)), 1.0f, 1e-5f);

    FpsMovementInput opposite;
    opposite.forward = true;
    opposite.back = true;
    EXPECT_VEC3_NEAR(controller.movementDirection(camera, opposite), Vec3(0.0f), 1e-6f);

    FpsMovementInput none;
    EXPECT_VEC3_NEAR(controller.movementDirection(camera, none), Vec3(0.0f), 1e-6f);
    EXPECT_FALSE(none.anyMovement());
    threeAxis.clear();
    EXPECT_FALSE(threeAxis.anyMovement());
}

TEST(FpsCameraControllerTest, MoveCameraScalesWithDeltaTimeAndUsesForward) {
    FpsCameraSettings settings;
    settings.movementSpeed = 10.0f;
    FpsCameraController controller;
    controller.setSettings(settings);

    FpsMovementInput forward;
    forward.forward = true;

    Camera shortStep = makeCamera(0.4f, 0.2f, Vec3(1.0f, 2.0f, 3.0f), 6.0f);
    Camera longStep = shortStep;
    const Vec3 shortEye = shortStep.eye();
    const Vec3 shortTarget = shortStep.target();
    const Vec3 direction = shortStep.forward();

    EXPECT_TRUE(controller.moveCamera(shortStep, forward, 0.1f));
    EXPECT_TRUE(controller.moveCamera(longStep, forward, 0.2f));

    const Vec3 shortDelta = shortStep.target() - shortTarget;
    const Vec3 longDelta = longStep.target() - shortTarget;
    EXPECT_VEC3_NEAR(shortDelta, direction * 1.0f, 1e-4f);
    EXPECT_VEC3_NEAR(longDelta, direction * 2.0f, 1e-4f);
    EXPECT_NEAR(glm::length(longDelta), 2.0f * glm::length(shortDelta), 1e-4f);
    EXPECT_VEC3_NEAR(shortStep.eye() - shortEye, direction * 1.0f, 1e-4f);
    EXPECT_VEC3_NEAR(shortStep.forward(), direction, 1e-5f);
}

TEST(FpsCameraControllerTest, MovementIsIndependentOfFrameRate) {
    FpsCameraController controller;
    FpsMovementInput input;
    input.forward = true;
    input.right = true;
    input.sprint = true;

    Camera fine = makeCamera(0.8f, -0.25f, Vec3(-2.0f, 1.0f, 4.0f), 12.0f);
    Camera coarse = fine;
    const Vec3 startTarget = fine.target();
    EXPECT_TRUE(controller.moveCamera(fine, input, 0.1f));
    EXPECT_TRUE(controller.moveCamera(fine, input, 0.1f));
    EXPECT_TRUE(controller.moveCamera(coarse, input, 0.2f));
    EXPECT_VEC3_NEAR(fine.target() - startTarget, coarse.target() - startTarget, 1e-4f);
    EXPECT_VEC3_NEAR(fine.eye(), coarse.eye(), 1e-4f);
    EXPECT_VEC3_NEAR(fine.forward(), coarse.forward(), 1e-5f);
}

TEST(FpsCameraControllerTest, SprintAndPrecisionModifySpeedWithPrecisionPriority) {
    FpsCameraSettings settings;
    settings.movementSpeed = 12.0f;
    settings.sprintMultiplier = 2.5f;
    settings.precisionMultiplier = 0.2f;
    FpsCameraController controller;
    controller.setSettings(settings);

    EXPECT_NEAR(controller.currentMovementSpeed(false, false), 12.0f, 1e-5f);
    EXPECT_NEAR(controller.currentMovementSpeed(true, false), 30.0f, 1e-5f);
    EXPECT_NEAR(controller.currentMovementSpeed(false, true), 2.4f, 1e-5f);
    EXPECT_NEAR(controller.currentMovementSpeed(true, true), 2.4f, 1e-5f);

    FpsMovementInput input;
    input.forward = true;
    input.sprint = true;
    input.precision = true;
    Camera camera = makeCamera(0.0f, 0.0f);
    const Vec3 before = camera.target();
    EXPECT_TRUE(controller.moveCamera(camera, input, 0.5f));
    EXPECT_NEAR(glm::length(camera.target() - before), 2.4f * 0.5f, 1e-4f);
}

TEST(FpsCameraControllerTest, WheelAdjustsSpeedScaleAndClamps) {
    FpsCameraSettings settings;
    settings.movementSpeed = 10.0f;
    FpsCameraController controller;
    controller.setSettings(settings);

    EXPECT_FLOAT_EQ(controller.speedScale(), 1.0f);
    EXPECT_FALSE(controller.adjustSpeedByWheel(0.0f));
    EXPECT_FALSE(controller.adjustSpeedByWheel(std::numeric_limits<float>::quiet_NaN()));
    EXPECT_FALSE(controller.adjustSpeedByWheel(std::numeric_limits<float>::infinity()));
    EXPECT_FLOAT_EQ(controller.speedScale(), 1.0f);

    EXPECT_TRUE(controller.adjustSpeedByWheel(1.0f));
    const float faster = controller.speedScale();
    EXPECT_GT(faster, 1.0f);
    EXPECT_NEAR(controller.currentMovementSpeed(false, false), 10.0f * faster, 1e-4f);
    EXPECT_TRUE(controller.adjustSpeedByWheel(2.0f));
    const float fastest = controller.speedScale();
    EXPECT_GT(fastest, faster);

    FpsMovementInput input;
    input.forward = true;
    Camera camera = makeCamera(0.0f, 0.0f);
    const Vec3 before = camera.target();
    ASSERT_TRUE(controller.moveCamera(camera, input, 0.5f));
    const float moved = glm::length(camera.target() - before);
    EXPECT_NEAR(moved, 10.0f * fastest * 0.5f, 1e-4f);

    EXPECT_TRUE(controller.adjustSpeedByWheel(-1.0f));
    EXPECT_LT(controller.speedScale(), fastest);

    for (int i = 0; i < 200; ++i) controller.adjustSpeedByWheel(10.0f);
    EXPECT_FLOAT_EQ(controller.speedScale(), 100.0f);
    EXPECT_FALSE(controller.adjustSpeedByWheel(1.0f));
    for (int i = 0; i < 400; ++i) controller.adjustSpeedByWheel(-10.0f);
    EXPECT_FLOAT_EQ(controller.speedScale(), 0.1f);
    EXPECT_FALSE(controller.adjustSpeedByWheel(-1.0f));

    controller.resetSpeed();
    EXPECT_FLOAT_EQ(controller.speedScale(), 1.0f);
    EXPECT_NEAR(controller.currentMovementSpeed(false, false), 10.0f, 1e-5f);
}

TEST(FpsCameraControllerTest, MoveCameraRejectsInvalidDeltaTimeAndNoInput) {
    FpsCameraController controller;
    FpsMovementInput input;
    Camera camera = makeCamera(0.3f, 0.2f, Vec3(1.0f, 2.0f, 3.0f));
    const Vec3 eyeBefore = camera.eye();
    const Vec3 targetBefore = camera.target();

    EXPECT_FALSE(controller.moveCamera(camera, input, 0.1f));
    input.forward = true;
    EXPECT_FALSE(controller.moveCamera(camera, input, 0.0f));
    EXPECT_FALSE(controller.moveCamera(camera, input, -0.1f));
    EXPECT_FALSE(controller.moveCamera(camera, input, std::numeric_limits<float>::quiet_NaN()));
    EXPECT_FALSE(controller.moveCamera(camera, input, std::numeric_limits<float>::infinity()));
    EXPECT_VEC3_NEAR(camera.eye(), eyeBefore, 1e-6f);
    EXPECT_VEC3_NEAR(camera.target(), targetBefore, 1e-6f);

    FpsMovementInput cancel;
    cancel.forward = true;
    cancel.back = true;
    EXPECT_FALSE(controller.moveCamera(camera, cancel, 0.1f));
    EXPECT_VEC3_NEAR(camera.target(), targetBefore, 1e-6f);
}

TEST(FpsCameraControllerTest, ZeroMouseDeltaAtPolesDoesNotClampOrDrift) {
    FpsCameraSettings settings;
    settings.mouseSensitivity = 0.5f;
    FpsCameraController controller;
    controller.setSettings(settings);

    for (FixedView view : {FixedView::PosY, FixedView::NegY}) {
        SCOPED_TRACE(fixedViewName(view));
        Camera camera;
        camera.setOrbit(Vec3(1.0f, -2.0f, 3.0f), 8.0f, 0.0f, 0.0f);
        camera.setFixedView(view);
        const Vec3 eyeBefore = camera.eye();
        const Vec3 targetBefore = camera.target();
        const float pitchBefore = camera.pitch();
        for (int i = 0; i < 100; ++i) {
            controller.applyMouseLook(camera, 0.0f, 0.0f);
            camera.rotateInPlace(0.0f, 0.0f);
        }
        EXPECT_FLOAT_EQ(camera.pitch(), pitchBefore);
        EXPECT_VEC3_NEAR(camera.eye(), eyeBefore, 1e-6f);
        EXPECT_VEC3_NEAR(camera.target(), targetBefore, 1e-6f);
        EXPECT_TRUE(std::isfinite(camera.right().x) && std::isfinite(camera.up().y));
    }
}

TEST(CameraRotateInPlaceTest, PoleUpHintIsContinuousForArbitraryYaw) {
    Camera top;
    top.setYawPitch(0.7f, kPi * 0.5f);
    EXPECT_VEC3_NEAR(top.forward(), Vec3(0.0f, -1.0f, 0.0f), 1e-5f);
    EXPECT_VEC3_NEAR(top.right(), Vec3(std::cos(0.7f), 0.0f, -std::sin(0.7f)), 1e-4f);
    EXPECT_TRUE(isFiniteVec3(top.up()));
    EXPECT_NEAR(glm::length(top.up()), 1.0f, 1e-4f);
    EXPECT_NEAR(glm::dot(top.up(), top.forward()), 0.0f, 1e-4f);

    Camera bottom;
    bottom.setYawPitch(-0.4f, -kPi * 0.5f);
    EXPECT_VEC3_NEAR(bottom.forward(), Vec3(0.0f, 1.0f, 0.0f), 1e-5f);
    EXPECT_VEC3_NEAR(bottom.right(), Vec3(std::cos(-0.4f), 0.0f, -std::sin(-0.4f)), 1e-4f);
    EXPECT_TRUE(isFiniteVec3(bottom.up()));
    EXPECT_NEAR(glm::length(bottom.up()), 1.0f, 1e-4f);
    EXPECT_NEAR(glm::dot(bottom.up(), bottom.forward()), 0.0f, 1e-4f);
}

TEST(CameraRotateInPlaceTest, RotatesWithClampAndPreservesEye) {
    Camera camera;
    camera.setOrbit(Vec3(2.0f, -1.0f, 4.0f), 9.0f, 0.5f, 0.2f);
    const Vec3 eyeBefore = camera.eye();
    const float yawBefore = camera.yaw();
    const float pitchBefore = camera.pitch();

    camera.rotateInPlace(0.3f, -0.1f);
    EXPECT_NEAR(camera.yaw(), yawBefore + 0.3f, 1e-5f);
    EXPECT_NEAR(camera.pitch(), pitchBefore - 0.1f, 1e-5f);
    EXPECT_VEC3_NEAR(camera.eye(), eyeBefore, 1e-4f);
    EXPECT_TRUE(isFiniteVec3(camera.forward()));

    camera.rotateInPlace(10.0f, 100.0f);
    EXPECT_LE(std::fabs(camera.yaw()), kPi + 1e-4f);
    EXPECT_NEAR(camera.pitch(), kCameraPitchLimit, 1e-5f);
    EXPECT_VEC3_NEAR(camera.eye(), eyeBefore, 1e-4f);
    camera.rotateInPlace(0.0f, -100.0f);
    EXPECT_NEAR(camera.pitch(), -kCameraPitchLimit, 1e-5f);
    EXPECT_VEC3_NEAR(camera.eye(), eyeBefore, 1e-4f);
    EXPECT_TRUE(isFiniteVec3(camera.right()));
    EXPECT_TRUE(isFiniteVec3(camera.up()));
    EXPECT_NEAR(glm::length(camera.right()), 1.0f, 1e-4f);
    EXPECT_NEAR(glm::length(camera.up()), 1.0f, 1e-4f);

    const float yawBeforeInvalid = camera.yaw();
    const float pitchBeforeInvalid = camera.pitch();
    camera.rotateInPlace(std::numeric_limits<float>::quiet_NaN(), 0.0f);
    camera.rotateInPlace(0.0f, std::numeric_limits<float>::infinity());
    EXPECT_FLOAT_EQ(camera.yaw(), yawBeforeInvalid);
    EXPECT_FLOAT_EQ(camera.pitch(), pitchBeforeInvalid);
    EXPECT_VEC3_NEAR(camera.eye(), eyeBefore, 1e-4f);
}

TEST(CameraRotateInPlaceTest, HorizontalLookFromPoleDoesNotSnapPitch) {
    FpsCameraSettings settings;
    settings.mouseSensitivity = 0.5f;
    FpsCameraController controller;
    controller.setSettings(settings);

    for (FixedView view : {FixedView::PosY, FixedView::NegY}) {
        SCOPED_TRACE(fixedViewName(view));
        Camera camera;
        camera.setOrbit(Vec3(1.0f, 2.0f, 3.0f), 8.0f, 0.0f, 0.0f);
        camera.setFixedView(view);
        const Vec3 eyeBefore = camera.eye();
        const float pitchBefore = camera.pitch();
        const float yawBefore = camera.yaw();
        controller.applyMouseLook(camera, 80.0f, 0.0f);
        EXPECT_NEAR(camera.pitch(), pitchBefore, 1e-6f);
        EXPECT_NEAR(camera.yaw(), yawBefore - 80.0f * 0.5f * kDegreesToRadians, 1e-4f);
        EXPECT_VEC3_NEAR(camera.eye(), eyeBefore, 1e-4f);
        EXPECT_VEC3_NEAR(camera.forward(), -fixedViewDirection(view), 1e-4f);
        EXPECT_TRUE(isFiniteVec3(camera.right()));
        EXPECT_TRUE(isFiniteVec3(camera.up()));
    }
}

TEST(CameraRotateInPlaceTest, NonFiniteSettersPreserveFiniteState) {
    Camera camera;
    camera.setOrbit(Vec3(1.0f, 2.0f, 3.0f), 8.0f, 0.4f, -0.2f);
    const Vec3 target = camera.target();
    const float distance = camera.distance();
    const float yaw = camera.yaw();
    const float pitch = camera.pitch();
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();

    camera.setDistance(nan);
    camera.setDistance(inf);
    camera.setYawPitch(nan, inf);
    camera.setOrbit(Vec3(nan), nan, nan, nan);
    EXPECT_TRUE(isFiniteVec3(camera.target()));
    EXPECT_TRUE(std::isfinite(camera.distance()) && camera.distance() > 0.0f);
    EXPECT_TRUE(std::isfinite(camera.yaw()));
    EXPECT_TRUE(std::isfinite(camera.pitch()));
    EXPECT_GT(camera.distance(), camera.nearPlane() * 0.1f);

    camera.setOrbit(target, distance, yaw, pitch);
    EXPECT_VEC3_NEAR(camera.target(), target, 1e-6f);
    EXPECT_NEAR(camera.distance(), distance, 1e-6f);
    EXPECT_NEAR(camera.yaw(), yaw, 1e-6f);
    EXPECT_NEAR(camera.pitch(), pitch, 1e-6f);
}

TEST(CameraRotateInPlaceTest, FreeLookUsesRotateInPlace) {
    Camera freeLookCamera;
    freeLookCamera.setOrbit(Vec3(1.0f, 2.0f, 3.0f), 8.0f, 0.4f, -0.2f);
    Camera rotateCamera = freeLookCamera;
    const Vec3 eyeBefore = freeLookCamera.eye();

    freeLookCamera.freeLook(50.0f, -20.0f);
    constexpr float kFreeLookSensitivity = 0.006f;
    rotateCamera.rotateInPlace(-50.0f * kFreeLookSensitivity, -20.0f * kFreeLookSensitivity);
    EXPECT_VEC3_NEAR(freeLookCamera.forward(), rotateCamera.forward(), 1e-5f);
    EXPECT_VEC3_NEAR(freeLookCamera.eye(), rotateCamera.eye(), 1e-4f);
    EXPECT_VEC3_NEAR(freeLookCamera.eye(), eyeBefore, 1e-4f);

    Camera front;
    front.setOrbit(Vec3(0.0f), 10.0f, 0.0f, 0.0f);
    const Vec3 frontEye = front.eye();
    front.freeLook(100.0f, 100.0f);
    EXPECT_GT(front.forward().x, 0.0f);
    EXPECT_LT(front.forward().y, 0.0f);
    EXPECT_VEC3_NEAR(front.eye(), frontEye, 1e-4f);

    const float yawBeforeInvalid = front.yaw();
    const float pitchBeforeInvalid = front.pitch();
    front.freeLook(std::numeric_limits<float>::quiet_NaN(), 0.0f);
    front.freeLook(0.0f, std::numeric_limits<float>::infinity());
    EXPECT_FLOAT_EQ(front.yaw(), yawBeforeInvalid);
    EXPECT_FLOAT_EQ(front.pitch(), pitchBeforeInvalid);
}

} // namespace
} // namespace rme::renderer
