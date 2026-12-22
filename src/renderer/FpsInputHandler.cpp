#include "renderer/FpsInputHandler.h"

#include <QCursor>
#include <QKeyEvent>
#include <QPoint>
#include <QString>
#include <QWidget>

#include <cmath>

namespace rme::renderer {
namespace {

constexpr qreal kEdgeMargin = 24.0;
constexpr int kWarpTolerancePixels = 4;

bool isFinitePoint(const QPointF& point) {
    return std::isfinite(point.x()) && std::isfinite(point.y());
}

QPoint widgetCenter(const QWidget& widget) {
    return QPoint(widget.width() / 2, widget.height() / 2);
}

bool applyMovementKey(FpsKeyState& keys, int key, bool pressed) {
    switch (key) {
    case Qt::Key_W:
        keys.forward = pressed;
        return true;
    case Qt::Key_S:
        keys.back = pressed;
        return true;
    case Qt::Key_A:
        keys.left = pressed;
        return true;
    case Qt::Key_D:
        keys.right = pressed;
        return true;
    case Qt::Key_Q:
        keys.down = pressed;
        return true;
    case Qt::Key_E:
        keys.up = pressed;
        return true;
    default:
        return false;
    }
}

} // namespace

FpsInputHandler::FpsInputHandler() = default;

FpsInputHandler::~FpsInputHandler() {
    endCapture();
}

bool FpsInputHandler::beginCapture(QWidget* widget, const QPointF& localPos) {
    if (!widget) return false;

    if (capturing_) endCapture();

    widget_ = widget;
    pressPos_ = isFinitePoint(localPos) ? localPos : QPointF(0.0, 0.0);
    lastPos_ = pressPos_;
    hasLastPos_ = true;

    // Remember the current cursor and hide it while captured.
    previousCursor_ = widget->cursor().shape();
    hasPreviousCursor_ = true;
    widget->setCursor(Qt::BlankCursor);
    cursorHidden_ = true;

    // Mouse grab is best-effort. Keep the implicit grab alive while RMB is
    // held; if the platform refuses the explicit grab the events still arrive
    // through Qt's normal mouse delivery.
    grabbedMouse_ = false;
    if (widget_->isVisible()) {
        widget_->grabMouse();
        grabbedMouse_ = (QWidget::mouseGrabber() == widget_);
    }

    keys_.clear();
    // Pointer recentering is attempted lazily on the first mouse move near an
    // edge. If the platform rejects the warp (some Wayland compositors), we
    // fall back to regular in-window deltas without any extra jump.
    pointerWarpSupported_ = true;
    capturing_ = true;
    return true;
}

void FpsInputHandler::endCapture() {
    clearKeys();
    restoreCursor();

    if (grabbedMouse_) {
        if (widget_ && QWidget::mouseGrabber() == widget_) {
            widget_->releaseMouse();
        }
        grabbedMouse_ = false;
    }

    capturing_ = false;
    widget_.clear();
    hasLastPos_ = false;
}

void FpsInputHandler::restoreCursor() {
    if (widget_ && cursorHidden_ && hasPreviousCursor_) {
        widget_->setCursor(previousCursor_);
    }
    cursorHidden_ = false;
    hasPreviousCursor_ = false;
}

void FpsInputHandler::syncModifiers(Qt::KeyboardModifiers modifiers) {
    keys_.sprint = modifiers.testFlag(Qt::ShiftModifier);
    keys_.precision = modifiers.testFlag(Qt::ControlModifier);
}

void FpsInputHandler::clearKeys() {
    keys_.clear();
}

bool FpsInputHandler::isMovementKey(int key) {
    switch (key) {
    case Qt::Key_W:
    case Qt::Key_A:
    case Qt::Key_S:
    case Qt::Key_D:
    case Qt::Key_Q:
    case Qt::Key_E:
        return true;
    default:
        return false;
    }
}

bool FpsInputHandler::isModifierKey(int key) {
    return key == Qt::Key_Control || key == Qt::Key_Shift;
}

bool FpsInputHandler::handleKeyPress(const QKeyEvent* event) {
    if (!capturing_ || !event) return false;

    const int key = event->key();
    syncModifiers(event->modifiers());
    if (applyMovementKey(keys_, key, true)) return true;

    if (isModifierKey(key)) {
        if (key == Qt::Key_Control) keys_.precision = true;
        if (key == Qt::Key_Shift) keys_.sprint = true;
        return true;
    }
    return false;
}

bool FpsInputHandler::handleKeyRelease(const QKeyEvent* event) {
    if (!capturing_ || !event) return false;

    const int key = event->key();
    syncModifiers(event->modifiers());
    if (applyMovementKey(keys_, key, false)) return true;

    if (isModifierKey(key)) {
        syncModifiers(event->modifiers());
        // Release events may already have the released modifier cleared from
        // modifiers(); clear the matching flag explicitly by key code.
        if (key == Qt::Key_Control) keys_.precision = false;
        if (key == Qt::Key_Shift) keys_.sprint = false;
        return true;
    }
    return false;
}

bool FpsInputHandler::recenterPointer(QWidget* widget) {
    if (!widget) return false;

    const QPoint center = widgetCenter(*widget);
    const QPoint globalCenter = widget->mapToGlobal(center);
    QCursor::setPos(globalCenter);

    const QPoint actual = QCursor::pos();
    const bool success = std::abs(actual.x() - globalCenter.x()) <= kWarpTolerancePixels &&
                         std::abs(actual.y() - globalCenter.y()) <= kWarpTolerancePixels;
    return success;
}

bool FpsInputHandler::handleMouseMove(QWidget* widget, const QPointF& localPos,
                                      QPointF* outDeltaPixels) {
    if (!capturing_ || !widget) return false;
    if (!widget_) {
        endCapture();
        return false;
    }

    QPointF delta(0.0, 0.0);
    if (!isFinitePoint(localPos)) {
        if (outDeltaPixels) *outDeltaPixels = delta;
        return true;
    }

    if (hasLastPos_) {
        delta = localPos - lastPos_;
        if (!isFinitePoint(delta)) delta = QPointF(0.0, 0.0);
    }
    if (outDeltaPixels) *outDeltaPixels = delta;

    lastPos_ = localPos;
    hasLastPos_ = true;

    if (pointerWarpSupported_) {
        const qreal width = widget->width();
        const qreal height = widget->height();
        const bool largeEnough = width > 2.0 * kEdgeMargin && height > 2.0 * kEdgeMargin;
        const bool nearEdge = localPos.x() <= kEdgeMargin || localPos.x() >= width - kEdgeMargin ||
                              localPos.y() <= kEdgeMargin || localPos.y() >= height - kEdgeMargin;

        if (largeEnough && nearEdge) {
            if (recenterPointer(widget)) {
                // The pointer is now at/near the widget center; align lastPos_
                // with the actual local pointer position so the synthetic move
                // event after the warp yields a zero delta even at fractional DPI.
                lastPos_ = QPointF(widget->mapFromGlobal(QCursor::pos()));
            } else {
                // Platform refused the warp (Wayland/GNOME/XWayland): keep
                // tracking regular in-window deltas without pointer jumps.
                pointerWarpSupported_ = false;
            }
        }
    }

    return true;
}

} // namespace rme::renderer
