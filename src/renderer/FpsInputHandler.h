#pragma once

#include <QPointF>
#include <QPointer>
#include <Qt>

class QKeyEvent;
class QWidget;

namespace rme::renderer {

/// Keyboard state while RMB FPS navigation is active.
struct FpsKeyState {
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

/// Captures the pointer and keyboard for RMB free-fly navigation:
/// hides the cursor, grabs the mouse, recenters/warps the pointer where the
/// window system permits it, tracks held keys/modifiers and guarantees cleanup.
class FpsInputHandler {
public:
    FpsInputHandler();
    ~FpsInputHandler();

    FpsInputHandler(const FpsInputHandler&) = delete;
    FpsInputHandler& operator=(const FpsInputHandler&) = delete;

    bool isCapturing() const { return capturing_; }
    bool cursorHidden() const { return cursorHidden_; }
    const FpsKeyState& keyState() const { return keys_; }

    /// Starts pointer/keyboard capture. `localPos` is the press position in
    /// widget coordinates. Returns false if the widget is null.
    bool beginCapture(QWidget* widget, const QPointF& localPos);
    /// Releases the mouse grab, restores the cursor and clears held keys.
    void endCapture();

    /// Update held movement keys / Ctrl+Shift modifiers from key events.
    /// Returns true when the event belongs to FPS navigation and was consumed.
    bool handleKeyPress(const QKeyEvent* event);
    bool handleKeyRelease(const QKeyEvent* event);
    /// Updates Shift (sprint) and Ctrl (precision) from an event's modifiers.
    void syncModifiers(Qt::KeyboardModifiers modifiers);
    void clearKeys();

    /// Computes a look delta in logical pixels from an absolute widget-local
    /// position, recentering the pointer near window edges when supported.
    /// Returns true when a delta was produced (outDeltaPixels may be zero).
    bool handleMouseMove(QWidget* widget, const QPointF& localPos, QPointF* outDeltaPixels);

    static bool isMovementKey(int key);
    static bool isModifierKey(int key);

private:
    void restoreCursor();
    bool recenterPointer(QWidget* widget);

    bool capturing_ = false;
    QPointer<QWidget> widget_;
    FpsKeyState keys_;
    QPointF lastPos_{0.0, 0.0};
    QPointF pressPos_{0.0, 0.0};
    bool hasLastPos_ = false;
    Qt::CursorShape previousCursor_ = Qt::ArrowCursor;
    bool hasPreviousCursor_ = false;
    bool cursorHidden_ = false;
    bool pointerWarpSupported_ = true;
    bool grabbedMouse_ = false;
};

} // namespace rme::renderer
