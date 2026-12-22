#include <gtest/gtest.h>

#include "renderer/FpsInputHandler.h"

#include <QKeyEvent>
#include <QPointF>

namespace rme::renderer {
namespace {

TEST(FpsInputHandlerTest, KeyClassification) {
    EXPECT_TRUE(FpsInputHandler::isMovementKey(Qt::Key_W));
    EXPECT_TRUE(FpsInputHandler::isMovementKey(Qt::Key_A));
    EXPECT_TRUE(FpsInputHandler::isMovementKey(Qt::Key_S));
    EXPECT_TRUE(FpsInputHandler::isMovementKey(Qt::Key_D));
    EXPECT_TRUE(FpsInputHandler::isMovementKey(Qt::Key_Q));
    EXPECT_TRUE(FpsInputHandler::isMovementKey(Qt::Key_E));

    // Case-sensitive key codes: lowercase ASCII keys are not movement keys.
    EXPECT_FALSE(FpsInputHandler::isMovementKey('w'));
    EXPECT_FALSE(FpsInputHandler::isMovementKey('a'));
    EXPECT_FALSE(FpsInputHandler::isMovementKey(Qt::Key_Escape));
    EXPECT_FALSE(FpsInputHandler::isMovementKey(Qt::Key_Shift));
    EXPECT_FALSE(FpsInputHandler::isMovementKey(Qt::Key_Control));

    EXPECT_TRUE(FpsInputHandler::isModifierKey(Qt::Key_Shift));
    EXPECT_TRUE(FpsInputHandler::isModifierKey(Qt::Key_Control));
    EXPECT_FALSE(FpsInputHandler::isModifierKey(Qt::Key_Alt));
    EXPECT_FALSE(FpsInputHandler::isModifierKey(Qt::Key_Meta));
    EXPECT_FALSE(FpsInputHandler::isModifierKey(Qt::Key_W));
    EXPECT_FALSE(FpsInputHandler::isModifierKey(Qt::Key_Escape));
}

TEST(FpsInputHandlerTest, InactiveHandlerDoesNotConsumeInput) {
    FpsInputHandler handler;
    EXPECT_FALSE(handler.isCapturing());
    EXPECT_FALSE(handler.cursorHidden());
    EXPECT_FALSE(handler.keyState().anyMovement());

    EXPECT_FALSE(handler.beginCapture(nullptr, QPointF(1.0, 2.0)));
    EXPECT_FALSE(handler.isCapturing());

    QKeyEvent press(QEvent::KeyPress, Qt::Key_W, Qt::NoModifier);
    QKeyEvent release(QEvent::KeyRelease, Qt::Key_W, Qt::NoModifier);
    EXPECT_FALSE(handler.handleKeyPress(&press));
    EXPECT_FALSE(handler.handleKeyRelease(&release));
    EXPECT_FALSE(handler.handleKeyPress(nullptr));
    EXPECT_FALSE(handler.handleKeyRelease(nullptr));

    QPointF delta(5.0, 5.0);
    EXPECT_FALSE(handler.handleMouseMove(nullptr, QPointF(3.0, 4.0), &delta));
    EXPECT_DOUBLE_EQ(delta.x(), 5.0);
    EXPECT_DOUBLE_EQ(delta.y(), 5.0);

    // Idempotent cleanup on an inactive handler.
    handler.endCapture();
    handler.endCapture();
    EXPECT_FALSE(handler.isCapturing());
}

TEST(FpsInputHandlerTest, ModifierSyncAndClearKeys) {
    FpsInputHandler handler;
    handler.syncModifiers(Qt::ShiftModifier | Qt::ControlModifier);
    EXPECT_TRUE(handler.keyState().sprint);
    EXPECT_TRUE(handler.keyState().precision);

    handler.syncModifiers(Qt::ShiftModifier);
    EXPECT_TRUE(handler.keyState().sprint);
    EXPECT_FALSE(handler.keyState().precision);

    handler.syncModifiers(Qt::NoModifier);
    EXPECT_FALSE(handler.keyState().sprint);
    EXPECT_FALSE(handler.keyState().precision);

    handler.syncModifiers(Qt::ControlModifier);
    EXPECT_FALSE(handler.keyState().sprint);
    EXPECT_TRUE(handler.keyState().precision);

    handler.clearKeys();
    EXPECT_FALSE(handler.keyState().anyMovement());
    EXPECT_FALSE(handler.keyState().sprint);
    EXPECT_FALSE(handler.keyState().precision);
}

} // namespace
} // namespace rme::renderer
