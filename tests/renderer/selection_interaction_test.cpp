#include <gtest/gtest.h>

#include "TestUtils.h"
#include "renderer/SelectionInteraction.h"

#include <cmath>
#include <limits>

namespace rme::renderer {
namespace {

using namespace rme::test;

TEST(SelectionInteractionTest, DragThresholdScalesWithDevicePixelRatio) {
    const float dpr1 = selectionDragThreshold(1.0f);
    const float dpr2 = selectionDragThreshold(2.0f);
    const float dpr3 = selectionDragThreshold(3.0f);
    EXPECT_TRUE(std::isfinite(dpr1));
    EXPECT_GT(dpr1, 0.0f);
    EXPECT_TRUE(std::isfinite(dpr2));
    EXPECT_GT(dpr2, 0.0f);
    EXPECT_TRUE(std::isfinite(dpr3));
    EXPECT_GT(dpr3, 0.0f);
    EXPECT_LE(dpr2, dpr1);
    EXPECT_LE(dpr3, dpr2);

    const float invalidInputs[] = {
        0.0f,
        -0.5f,
        -100.0f,
        std::numeric_limits<float>::quiet_NaN(),
        std::numeric_limits<float>::infinity(),
        -std::numeric_limits<float>::infinity(),
    };
    for (float invalid : invalidInputs) {
        const float threshold = selectionDragThreshold(invalid);
        EXPECT_TRUE(std::isfinite(threshold)) << invalid;
        EXPECT_GT(threshold, 0.0f) << invalid;
    }
}

TEST(SelectionInteractionTest, IsDragBeyondThresholdTinyLargeDiagonalAndBoundary) {
    const float threshold = selectionDragThreshold(1.0f);
    const Vec2 press(100.0f, 100.0f);

    EXPECT_FALSE(isDragBeyondThreshold(press, Vec2(100.5f, 100.5f), 1.0f));
    EXPECT_FALSE(isDragBeyondThreshold(press, Vec2(100.0f, 100.5f), 1.0f));
    EXPECT_FALSE(isDragBeyondThreshold(press, press + Vec2(threshold * 0.5f, 0.0f), 1.0f));
    EXPECT_FALSE(isDragBeyondThreshold(press, press + Vec2(threshold * 0.99f, 0.0f), 1.0f));

    // Boundary: exactly at the threshold counts as a drag.
    EXPECT_TRUE(isDragBeyondThreshold(press, press + Vec2(threshold, 0.0f), 1.0f));
    EXPECT_TRUE(isDragBeyondThreshold(press, press + Vec2(threshold * 1.01f, 0.0f), 1.0f));

    // Diagonal distance is measured as Euclidean length.
    EXPECT_FALSE(isDragBeyondThreshold(press, press + Vec2(threshold * 0.5f, threshold * 0.5f),
                                       1.0f));
    EXPECT_TRUE(isDragBeyondThreshold(
        press, press + Vec2(threshold * 0.75f, threshold * 0.75f), 1.0f));
    EXPECT_TRUE(isDragBeyondThreshold(press, press + Vec2(threshold, threshold), 1.0f));
    EXPECT_TRUE(isDragBeyondThreshold(Vec2(10.0f, 10.0f), Vec2(40.0f, 50.0f), 1.0f));

    // Negative direction works the same way.
    EXPECT_TRUE(isDragBeyondThreshold(press, press - Vec2(threshold * 2.0f, 0.0f), 1.0f));
    EXPECT_FALSE(isDragBeyondThreshold(press, press - Vec2(threshold * 0.5f, 0.0f), 1.0f));

    // DPR 2 threshold behaves consistently at its own threshold.
    const float threshold2 = selectionDragThreshold(2.0f);
    EXPECT_FALSE(isDragBeyondThreshold(Vec2(20.0f, 20.0f),
                                       Vec2(20.0f + threshold2 * 0.5f, 20.0f), 2.0f));
    EXPECT_TRUE(isDragBeyondThreshold(Vec2(20.0f, 20.0f), Vec2(20.0f + threshold2, 20.0f), 2.0f));
}

TEST(SelectionInteractionTest, SelectionBoxCombinePolicy) {
    EXPECT_EQ(static_cast<int>(selectionBoxCombine(false, false)),
              static_cast<int>(SelectionBoxCombine::Replace));
    EXPECT_EQ(static_cast<int>(selectionBoxCombine(true, false)),
              static_cast<int>(SelectionBoxCombine::Add));
    EXPECT_EQ(static_cast<int>(selectionBoxCombine(false, true)),
              static_cast<int>(SelectionBoxCombine::Subtract));
    // Ctrl subtracts and takes precedence over Shift.
    EXPECT_EQ(static_cast<int>(selectionBoxCombine(true, true)),
              static_cast<int>(SelectionBoxCombine::Subtract));
}

} // namespace
} // namespace rme::renderer
