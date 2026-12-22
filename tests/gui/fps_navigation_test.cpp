#include "gui_tests.h"

#include "gui_test_support.h"

#include "app/EditorSettings.h"
#include "renderer/FpsInputHandler.h"
#include "scene/SceneOps.h"

#include <QAction>
#include <QApplication>
#include <QCoreApplication>
#include <QCursor>
#include <QEvent>
#include <QKeyEvent>
#include <QPointF>
#include <QSettings>
#include <QTest>
#include <QWheelEvent>
#include <QWidget>
#include <QTreeWidget>

#include <cmath>
#include <limits>

using namespace gui_test;

namespace {

struct SettingsRestoreGuard {
    rme::ui::EditorSettingsData original;
    ~SettingsRestoreGuard() { rme::ui::saveEditorSettings(original); }
};

rme::Model makeOriginModel(rme::PieceId* first = nullptr, rme::PieceId* second = nullptr) {
    rme::Model model = rme::Model::makeDefault("fps_origin");
    rme::Transform aTransform;
    aTransform.position = rme::Vec3(-1.5f, 0.0f, 0.0f);
    auto a = rme::addPiece(model, rme::kRootPieceId, "a",
                           makeQuadMesh(-0.5f, -0.5f, 0.5f, 0.5f), aTransform);
    rme::Transform bTransform;
    bTransform.position = rme::Vec3(1.5f, 0.0f, 0.0f);
    auto b = rme::addPiece(model, rme::kRootPieceId, "b",
                           makeQuadMesh(-0.5f, -0.5f, 0.5f, 0.5f), bTransform);
    if (!a.ok() || !b.ok()) return rme::Model::makeDefault("broken");
    if (first) *first = *a;
    if (second) *second = *b;
    return model;
}

QPointF projectOrFail(rme::renderer::ViewportWidget* viewport, const rme::Vec3& world) {
    if (!viewport) return QPointF();
    const rme::renderer::ScreenPoint sp = viewport->projectToScreen(world);
    const bool ok = sp.visible && std::isfinite(sp.x) && std::isfinite(sp.y);
    const QByteArray message =
        QStringLiteral("point not visible: %1").arg(formatVec(world)).toUtf8();
    if (!QTest::qVerify(ok, "projectPoint", message.constData(), __FILE__, __LINE__)) {
        return QPointF();
    }
    return QPointF(static_cast<qreal>(sp.x), static_cast<qreal>(sp.y));
}

double pixelDistance(const QPointF& a, const QPointF& b) {
    return std::hypot(a.x() - b.x(), a.y() - b.y());
}

void triggerTool(GuiFixture& f, rme::EditorTool tool) {
    QAction* action = toolAction(f.window(), tool);
    QVERIFY(action != nullptr);
    action->trigger();
    QCoreApplication::processEvents();
}

void sendKeyRelease(QWidget* widget, int key, Qt::KeyboardModifiers mods = Qt::NoModifier) {
    QKeyEvent event(QEvent::KeyRelease, key, mods);
    QApplication::sendEvent(widget, &event);
}

void sendWheel(QWidget* widget, const QPointF& pos, int angleY) {
    QWheelEvent event(pos, widget->mapToGlobal(pos.toPoint()), QPoint(), QPoint(0, angleY),
                      Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
    QApplication::sendEvent(widget, &event);
}

void pressRmb(rme::renderer::ViewportWidget* vp, const QPointF& pos) {
    sendMousePressButton(vp, pos, Qt::RightButton);
}

void releaseRmb(rme::renderer::ViewportWidget* vp, const QPointF& pos) {
    sendMouseReleaseButton(vp, pos, Qt::RightButton);
}

QPointF viewportCenter(const rme::renderer::ViewportWidget* vp) {
    return QPointF(static_cast<qreal>(vp->width()) * 0.5,
                   static_cast<qreal>(vp->height()) * 0.5);
}

void showStable(GuiFixture& f) {
    f.showAndActivate();
    // Let the window layout settle so viewport size and GL frame are deterministic
    // before taking projection measurements.
    QCoreApplication::processEvents();
}

} // namespace

void FpsNavigationTest::rmbCaptureLifecycle() {
    MainModelIds ids;
    GuiFixture f(makeMainModel(&ids));
    showStable(f);
    rme::renderer::ViewportWidget* vp = f.viewport();
    QVERIFY(vp != nullptr);
    QVERIFY(vp->width() > 100 && vp->height() > 100);

    triggerTool(f, rme::EditorTool::Move);
    QCOMPARE(static_cast<int>(f.context()->activeTool()),
             static_cast<int>(rme::EditorTool::Move));

    const QPointF center = viewportCenter(vp);
    const QPointF moveTo = center + QPointF(120.0, 50.0);
    const QPointF before = projectOrFail(vp, rme::Vec3(0.0f, 0.0f, 0.0f));
    const QPointF probeBefore = projectOrFail(vp, rme::Vec3(1.0f, 0.5f, 0.0f));
    const float fovBefore = vp->fovYDegrees();
    const bool orthoBefore = vp->isOrthographic();

    pressRmb(vp, center);
    QVERIFY2(vp->isFpsNavigationActive(), "RMB press must start FPS navigation");
    QVERIFY(vp->isDragging());
    QCOMPARE(vp->cursor().shape(), Qt::BlankCursor);
    QCOMPARE(static_cast<int>(f.context()->activeTool()),
             static_cast<int>(rme::EditorTool::Move));

    // Activating FPS navigation must not move the camera, change its
    // direction, zoom, FOV or projection mode before the mouse moves.
    QCOMPARE(vp->isOrthographic(), orthoBefore);
    QVERIFY2(std::fabs(vp->fovYDegrees() - fovBefore) < 1e-4f,
             "RMB press must not change FOV");
    const QPointF afterPress = projectOrFail(vp, rme::Vec3(0.0f, 0.0f, 0.0f));
    const QPointF probeAfterPress = projectOrFail(vp, rme::Vec3(1.0f, 0.5f, 0.0f));
    QVERIFY2(pixelDistance(before, afterPress) < 0.01,
             "RMB press must not jump the camera view");
    QVERIFY2(pixelDistance(probeBefore, probeAfterPress) < 0.01,
             "RMB press must not change camera orientation or scale");

    sendMouseMoveWithButtons(vp, moveTo, Qt::RightButton);
    QCoreApplication::processEvents();
    QVERIFY(vp->isFpsNavigationActive());
    const QPointF afterMove = projectOrFail(vp, rme::Vec3(0.0f, 0.0f, 0.0f));
    QVERIFY2(pixelDistance(before, afterMove) > 1.0,
             qPrintable(QStringLiteral("RMB look must rotate camera: moved=%1 px")
                            .arg(pixelDistance(before, afterMove))));

    releaseRmb(vp, moveTo);
    QCoreApplication::processEvents();
    QVERIFY(!vp->isFpsNavigationActive());
    QVERIFY(!vp->isDragging());
    QVERIFY2(vp->cursor().shape() != Qt::BlankCursor, "cursor must be restored after RMB release");
    QCOMPARE(static_cast<int>(f.context()->activeTool()),
             static_cast<int>(rme::EditorTool::Move));
    QVERIFY(QWidget::mouseGrabber() != vp);

    const QPointF afterRelease = projectOrFail(vp, rme::Vec3(0.0f, 0.0f, 0.0f));
    QVERIFY2(pixelDistance(afterMove, afterRelease) < 0.5,
             "RMB release must keep the new camera orientation");

    // A subsequent RMB press/release cycle must work cleanly.
    pressRmb(vp, center);
    QVERIFY(vp->isFpsNavigationActive());
    QCOMPARE(vp->cursor().shape(), Qt::BlankCursor);
    releaseRmb(vp, center);
    QCoreApplication::processEvents();
    QVERIFY(!vp->isFpsNavigationActive());
    QVERIFY(!vp->isDragging());
    QVERIFY(vp->cursor().shape() != Qt::BlankCursor);
    QVERIFY(QWidget::mouseGrabber() != vp);
}

void FpsNavigationTest::rmbFromFixedViewPreservesProjection() {
    GuiFixture f(makeOriginModel());
    showStable(f);
    rme::renderer::ViewportWidget* vp = f.viewport();
    triggerTool(f, rme::EditorTool::Move);

    QVERIFY(f.triggerAction("rmeFixedViewPosZ") != nullptr);
    QCoreApplication::processEvents();
    QVERIFY(vp->activeFixedView().has_value());
    QCOMPARE(static_cast<int>(*vp->activeFixedView()),
             static_cast<int>(rme::renderer::FixedView::PosZ));
    QVERIFY(vp->isOrthographic());
    const QPointF originBefore =
        projectOrFail(vp, rme::Vec3(0.0f, 0.0f, 0.0f));
    const float fovBefore = vp->fovYDegrees();

    const QPointF center = viewportCenter(vp);
    pressRmb(vp, center);
    QVERIFY2(!vp->activeFixedView().has_value(), "RMB must leave the axis-aligned fixed view");
    QVERIFY2(vp->isOrthographic(),
             "RMB must preserve the orthographic projection instead of forcing perspective");
    QVERIFY(vp->isFpsNavigationActive());
    QVERIFY(vp->isDragging());
    QCOMPARE(vp->cursor().shape(), Qt::BlankCursor);
    QCOMPARE(static_cast<int>(f.context()->activeTool()),
             static_cast<int>(rme::EditorTool::Move));
    QVERIFY2(std::fabs(vp->fovYDegrees() - fovBefore) < 1e-4f, "RMB press must keep FOV");
    const QPointF originAfterPress =
        projectOrFail(vp, rme::Vec3(0.0f, 0.0f, 0.0f));
    QVERIFY2(pixelDistance(originBefore, originAfterPress) < 0.01,
             "RMB press from fixed view must not jump camera orientation or scale");

    releaseRmb(vp, center);
    QCoreApplication::processEvents();
    QVERIFY(!vp->isFpsNavigationActive());
    QVERIFY(!vp->isDragging());
    QVERIFY(vp->isOrthographic());
    QVERIFY(vp->cursor().shape() != Qt::BlankCursor);
    QCOMPARE(static_cast<int>(f.context()->activeTool()),
             static_cast<int>(rme::EditorTool::Move));
}

void FpsNavigationTest::keyboardMovementAndNoStick() {
    GuiFixture f(makeOriginModel());
    showStable(f);
    rme::renderer::ViewportWidget* vp = f.viewport();
    QVERIFY(vp != nullptr);
    triggerTool(f, rme::EditorTool::Move);

    const QPointF center = viewportCenter(vp);
    const QPointF probeBefore = projectOrFail(vp, rme::Vec3(1.0f, 0.0f, 0.0f));

    pressRmb(vp, center);
    QVERIFY(vp->isFpsNavigationActive());
    sendKeyPress(vp, Qt::Key_W);
    QTest::qWait(200);
    QCoreApplication::processEvents();
    const QPointF probeAfter = projectOrFail(vp, rme::Vec3(1.0f, 0.0f, 0.0f));
    QVERIFY2(pixelDistance(probeBefore, probeAfter) > 1.0,
             qPrintable(QStringLiteral("W must move camera forward: delta=%1 px")
                            .arg(pixelDistance(probeBefore, probeAfter))));

    sendKeyRelease(vp, Qt::Key_W);
    QTest::qWait(50);
    QPointF settled = projectOrFail(vp, rme::Vec3(1.0f, 0.0f, 0.0f));
    QTest::qWait(150);
    QPointF afterWait = projectOrFail(vp, rme::Vec3(1.0f, 0.0f, 0.0f));
    QVERIFY2(pixelDistance(settled, afterWait) < 0.5,
             "camera must stop moving after W release");
    QVERIFY(vp->isFpsNavigationActive());

    releaseRmb(vp, center);
    QCoreApplication::processEvents();
    QVERIFY(!vp->isFpsNavigationActive());
    QVERIFY(!vp->isDragging());
    QVERIFY(vp->cursor().shape() != Qt::BlankCursor);

    // Re-entering FPS without pressing movement keys must not continue old motion.
    const QPointF released = projectOrFail(vp, rme::Vec3(1.0f, 0.0f, 0.0f));
    pressRmb(vp, center);
    QTest::qWait(150);
    const QPointF waited = projectOrFail(vp, rme::Vec3(1.0f, 0.0f, 0.0f));
    QVERIFY2(pixelDistance(released, waited) < 0.5,
             "movement keys must not remain stuck across FPS sessions");
    releaseRmb(vp, center);
    QCoreApplication::processEvents();
    QVERIFY(!vp->isFpsNavigationActive());
}

void FpsNavigationTest::verticalKeysQEOnViewport() {
    {
        GuiFixture f(makeOriginModel());
        showStable(f);
        rme::renderer::ViewportWidget* vp = f.viewport();
        triggerTool(f, rme::EditorTool::Move);
        const QPointF center = viewportCenter(vp);
        const QPointF originBefore = projectOrFail(vp, rme::Vec3(0.0f));

        pressRmb(vp, center);
        QVERIFY(vp->isFpsNavigationActive());
        sendKeyPress(vp, Qt::Key_E);
        QTest::qWait(180);
        const QPointF originAfter = projectOrFail(vp, rme::Vec3(0.0f));
        QVERIFY2(originAfter.y() > originBefore.y() + 0.5,
                 "E must move camera up (+Y), so a static origin moves down on screen");
        sendKeyRelease(vp, Qt::Key_E);
        releaseRmb(vp, center);
        QCoreApplication::processEvents();
        QVERIFY(!vp->isFpsNavigationActive());
        QCOMPARE(static_cast<int>(f.context()->activeTool()),
                 static_cast<int>(rme::EditorTool::Move));
    }
    {
        GuiFixture f(makeOriginModel());
        showStable(f);
        rme::renderer::ViewportWidget* vp = f.viewport();
        triggerTool(f, rme::EditorTool::Move);
        const QPointF center = viewportCenter(vp);
        const QPointF originBefore = projectOrFail(vp, rme::Vec3(0.0f));

        pressRmb(vp, center);
        QVERIFY(vp->isFpsNavigationActive());
        sendKeyPress(vp, Qt::Key_Q);
        QTest::qWait(180);
        const QPointF originAfter = projectOrFail(vp, rme::Vec3(0.0f));
        QVERIFY2(originAfter.y() < originBefore.y() - 0.5,
                 "Q must move camera down (-Y), so a static origin moves up on screen");
        sendKeyRelease(vp, Qt::Key_Q);
        releaseRmb(vp, center);
        QCoreApplication::processEvents();
        QVERIFY(!vp->isFpsNavigationActive());
    }
}

void FpsNavigationTest::wheelDuringFpsDoesNotZoom() {
    GuiFixture f(makeOriginModel());
    showStable(f);
    rme::renderer::ViewportWidget* vp = f.viewport();
    const QPointF center = viewportCenter(vp);

    int cameraChangedCount = 0;
    const QMetaObject::Connection conn = QObject::connect(
        vp, &rme::renderer::ViewportWidget::cameraChanged, vp,
        [&cameraChangedCount]() { ++cameraChangedCount; });

    const QPointF originBefore = projectOrFail(vp, rme::Vec3(0.0f));
    const QPointF probeBefore = projectOrFail(vp, rme::Vec3(1.0f, 0.0f, 0.0f));
    const double probeOffsetBefore = pixelDistance(originBefore, probeBefore);

    pressRmb(vp, center);
    QVERIFY(vp->isFpsNavigationActive());
    cameraChangedCount = 0;
    sendWheel(vp, center, 120);
    QCoreApplication::processEvents();
    QCOMPARE(cameraChangedCount, 0);
    const QPointF originDuring = projectOrFail(vp, rme::Vec3(0.0f));
    const QPointF probeDuring = projectOrFail(vp, rme::Vec3(1.0f, 0.0f, 0.0f));
    QVERIFY2(pixelDistance(originBefore, originDuring) < 0.01,
             "wheel during FPS navigation must not change camera orientation/position");
    QVERIFY2(std::fabs(pixelDistance(originDuring, probeDuring) - probeOffsetBefore) < 0.01,
             "wheel during FPS navigation must not zoom the camera");

    releaseRmb(vp, center);
    QCoreApplication::processEvents();
    QVERIFY(!vp->isFpsNavigationActive());
    cameraChangedCount = 0;
    sendWheel(vp, center, 120);
    QCoreApplication::processEvents();
    QVERIFY(cameraChangedCount >= 1);
    const QPointF originAfter = projectOrFail(vp, rme::Vec3(0.0f));
    const QPointF probeAfter = projectOrFail(vp, rme::Vec3(1.0f, 0.0f, 0.0f));
    QVERIFY2(std::fabs(pixelDistance(originAfter, probeAfter) - probeOffsetBefore) > 0.5,
             "wheel outside FPS navigation must still zoom the camera");
    QObject::disconnect(conn);
}

void FpsNavigationTest::escapeCancelsFpsAndPreservesTool() {
    // Direct viewport Escape path.
    {
        GuiFixture f(makeOriginModel());
        showStable(f);
        rme::renderer::ViewportWidget* vp = f.viewport();
        triggerTool(f, rme::EditorTool::Move);
        const QPointF center = viewportCenter(vp);

        int canceledCount = 0;
        QObject::connect(vp, &rme::renderer::ViewportWidget::interactionCanceled, f.window(),
                         [&canceledCount]() { ++canceledCount; });

        pressRmb(vp, center);
        QVERIFY(vp->isFpsNavigationActive());
        canceledCount = 0;
        sendKeyPress(vp, Qt::Key_Escape);
        QCoreApplication::processEvents();
        QVERIFY2(!vp->isFpsNavigationActive(), "Esc must cancel FPS navigation");
        QVERIFY(!vp->isDragging());
        QVERIFY(vp->cursor().shape() != Qt::BlankCursor);
        QVERIFY(QWidget::mouseGrabber() != vp);
        QCOMPARE(canceledCount, 1);
        QCOMPARE(static_cast<int>(f.context()->activeTool()),
                 static_cast<int>(rme::EditorTool::Move));

        // Second Escape outside a drag still returns to Select as before.
        sendKeyPress(vp, Qt::Key_Escape);
        QCoreApplication::processEvents();
        QCOMPARE(static_cast<int>(f.context()->activeTool()),
                 static_cast<int>(rme::EditorTool::Select));
    }

    // Window-level Escape action path (real keyboard shortcut behavior).
    {
        GuiFixture f(makeOriginModel());
        showStable(f);
        rme::renderer::ViewportWidget* vp = f.viewport();
        triggerTool(f, rme::EditorTool::Move);
        const QPointF center = viewportCenter(vp);
        QAction* escape = f.action("rmeActionEscape");
        QVERIFY(escape != nullptr);

        pressRmb(vp, center);
        QVERIFY(vp->isFpsNavigationActive());
        escape->trigger();
        QCoreApplication::processEvents();
        QVERIFY(!vp->isFpsNavigationActive());
        QVERIFY(!vp->isDragging());
        QVERIFY(vp->cursor().shape() != Qt::BlankCursor);
        QVERIFY(QWidget::mouseGrabber() != vp);
        QCOMPARE(static_cast<int>(f.context()->activeTool()),
                 static_cast<int>(rme::EditorTool::Move));

        escape->trigger();
        QCoreApplication::processEvents();
        QCOMPARE(static_cast<int>(f.context()->activeTool()),
                 static_cast<int>(rme::EditorTool::Select));
    }
}

void FpsNavigationTest::focusLossAndWindowDeactivateCancelFps() {
    // Moving focus to another widget triggers focusOutEvent cleanup.
    {
        GuiFixture f(makeOriginModel());
        showStable(f);
        rme::renderer::ViewportWidget* vp = f.viewport();
        triggerTool(f, rme::EditorTool::Move);
        const QPointF center = viewportCenter(vp);

        pressRmb(vp, center);
        QVERIFY(vp->isFpsNavigationActive());
        sendKeyPress(vp, Qt::Key_W);
        QTest::qWait(100);

        f.sceneTree()->setFocus(Qt::OtherFocusReason);
        QCoreApplication::processEvents();
        QVERIFY(f.sceneTree()->hasFocus());
        QVERIFY2(!vp->isFpsNavigationActive(), "focus loss must end FPS navigation");
        QVERIFY(!vp->isDragging());
        QVERIFY(vp->cursor().shape() != Qt::BlankCursor);
        QVERIFY(QWidget::mouseGrabber() != vp);
        QCOMPARE(static_cast<int>(f.context()->activeTool()),
                 static_cast<int>(rme::EditorTool::Move));

        const QPointF settled = projectOrFail(vp, rme::Vec3(1.0f, 0.0f, 0.0f));
        QTest::qWait(150);
        const QPointF later = projectOrFail(vp, rme::Vec3(1.0f, 0.0f, 0.0f));
        QVERIFY2(pixelDistance(settled, later) < 0.5,
                 "focus loss must clear held movement keys");
    }

    // Synthetic WindowDeactivate and ApplicationDeactivate events clean up too.
    {
        GuiFixture f(makeOriginModel());
        showStable(f);
        rme::renderer::ViewportWidget* vp = f.viewport();
        triggerTool(f, rme::EditorTool::Move);
        const QPointF center = viewportCenter(vp);

        pressRmb(vp, center);
        QVERIFY(vp->isFpsNavigationActive());
        sendKeyPress(vp, Qt::Key_W);
        QTest::qWait(80);
        QEvent windowDeactivate(QEvent::WindowDeactivate);
        QApplication::sendEvent(vp, &windowDeactivate);
        QCoreApplication::processEvents();
        QVERIFY(!vp->isFpsNavigationActive());
        QVERIFY(!vp->isDragging());
        QVERIFY(vp->cursor().shape() != Qt::BlankCursor);
        QCOMPARE(static_cast<int>(f.context()->activeTool()),
                 static_cast<int>(rme::EditorTool::Move));

        const QPointF settled = projectOrFail(vp, rme::Vec3(1.0f, 0.0f, 0.0f));
        QTest::qWait(120);
        const QPointF later = projectOrFail(vp, rme::Vec3(1.0f, 0.0f, 0.0f));
        QVERIFY(pixelDistance(settled, later) < 0.5);

        pressRmb(vp, center);
        QVERIFY(vp->isFpsNavigationActive());
        QEvent appDeactivate(QEvent::ApplicationDeactivate);
        QApplication::sendEvent(vp, &appDeactivate);
        QCoreApplication::processEvents();
        QVERIFY(!vp->isFpsNavigationActive());
        QVERIFY(vp->cursor().shape() != Qt::BlankCursor);
        QCOMPARE(static_cast<int>(f.context()->activeTool()),
                 static_cast<int>(rme::EditorTool::Move));
    }
}

void FpsNavigationTest::leftClickAndDoubleClickIgnoredDuringFps() {
    rme::PieceId first = rme::kInvalidPiece;
    rme::PieceId second = rme::kInvalidPiece;
    GuiFixture f(makeOriginModel(&first, &second));
    QVERIFY(first != rme::kInvalidPiece);
    QVERIFY(second != rme::kInvalidPiece);
    showStable(f);
    rme::renderer::ViewportWidget* vp = f.viewport();
    f.context()->setSelection({first}, first);
    triggerTool(f, rme::EditorTool::Move);
    const rme::Model before = f.context()->document().model();

    int doubleClickCount = 0;
    QObject::connect(vp, &rme::renderer::ViewportWidget::pieceDoubleClicked, f.window(),
                     [&doubleClickCount](rme::PieceId) { ++doubleClickCount; });

    const QPointF center = viewportCenter(vp);
    const QPointF piecePoint = projectOrFail(vp, rme::Vec3(-1.5f, 0.0f, 0.0f));

    pressRmb(vp, center);
    QVERIFY(vp->isFpsNavigationActive());
    sendMouseEvent(vp, QEvent::MouseButtonPress, piecePoint, Qt::LeftButton,
                   Qt::LeftButton | Qt::RightButton, Qt::NoModifier);
    QCoreApplication::processEvents();
    QVERIFY2(vp->isFpsNavigationActive(), "LMB during FPS must not start a gizmo/select drag");
    QVERIFY(vp->isDragging());
    QCOMPARE(static_cast<int>(f.context()->activeTool()),
             static_cast<int>(rme::EditorTool::Move));
    QVERIFY(f.context()->selection() == std::vector<rme::PieceId>{first});
    QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 0);
    QVERIFY(modelsEquivalent(f.context()->document().model(), before));

    sendMouseEvent(vp, QEvent::MouseButtonDblClick, piecePoint, Qt::LeftButton,
                   Qt::LeftButton | Qt::RightButton, Qt::NoModifier);
    QCoreApplication::processEvents();
    QCOMPARE(doubleClickCount, 0);
    QVERIFY(vp->isFpsNavigationActive());
    QCOMPARE(static_cast<int>(f.context()->activeTool()),
             static_cast<int>(rme::EditorTool::Move));
    QVERIFY(f.context()->selection() == std::vector<rme::PieceId>{first});
    QVERIFY(modelsEquivalent(f.context()->document().model(), before));

    sendMouseEvent(vp, QEvent::MouseButtonRelease, piecePoint, Qt::LeftButton,
                   Qt::RightButton, Qt::NoModifier);
    QCoreApplication::processEvents();
    QVERIFY2(vp->isFpsNavigationActive(), "LMB release during FPS must not end FPS navigation");
    QVERIFY(f.context()->selection() == std::vector<rme::PieceId>{first});
    QVERIFY(modelsEquivalent(f.context()->document().model(), before));
    QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 0);

    releaseRmb(vp, center);
    QCoreApplication::processEvents();
    QVERIFY(!vp->isFpsNavigationActive());
    QVERIFY(!vp->isDragging());
    QVERIFY(vp->cursor().shape() != Qt::BlankCursor);
    QVERIFY(f.context()->selection() == std::vector<rme::PieceId>{first});
    QVERIFY(modelsEquivalent(f.context()->document().model(), before));

    // A lost RMB release is detected on the next press without RightButton:
    // FPS navigation must end instead of swallowing subsequent input forever.
    pressRmb(vp, center);
    QVERIFY(vp->isFpsNavigationActive());
    sendMouseEvent(vp, QEvent::MouseButtonPress, piecePoint, Qt::LeftButton, Qt::LeftButton,
                   Qt::NoModifier);
    QCoreApplication::processEvents();
    QVERIFY2(!vp->isFpsNavigationActive(),
             "press without held RMB must end stale FPS navigation");
    QVERIFY(vp->cursor().shape() != Qt::BlankCursor);
    sendMouseEvent(vp, QEvent::MouseButtonRelease, piecePoint, Qt::LeftButton, Qt::NoButton,
                   Qt::NoModifier);
    QCoreApplication::processEvents();
    QVERIFY(!vp->isFpsNavigationActive());
    QVERIFY(!vp->isDragging());
    QCOMPARE(static_cast<int>(f.context()->activeTool()),
             static_cast<int>(rme::EditorTool::Move));
    QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 0);
    QVERIFY(modelsEquivalent(f.context()->document().model(), before));
}

void FpsNavigationTest::shortcutOverrideBlocksToolAndSelectionChanges() {
    rme::PieceId first = rme::kInvalidPiece;
    rme::PieceId second = rme::kInvalidPiece;
    GuiFixture f(makeOriginModel(&first, &second));
    QVERIFY(first != rme::kInvalidPiece);
    QVERIFY(second != rme::kInvalidPiece);
    showStable(f);
    rme::renderer::ViewportWidget* vp = f.viewport();
    f.context()->setSelection({first}, first);
    triggerTool(f, rme::EditorTool::EditPivot);
    QCOMPARE(static_cast<int>(f.context()->activeTool()),
             static_cast<int>(rme::EditorTool::EditPivot));

    const QPointF center = viewportCenter(vp);
    pressRmb(vp, center);
    QVERIFY(vp->isFpsNavigationActive());
    QVERIFY(vp->cursor().shape() == Qt::BlankCursor);

    QKeyEvent overrideEvent(QEvent::ShortcutOverride, Qt::Key_W, Qt::NoModifier);
    QCoreApplication::sendEvent(vp, &overrideEvent);
    QVERIFY2(overrideEvent.isAccepted(),
             "FPS navigation must accept ShortcutOverride for movement keys");

    // Real key delivery through Qt's shortcut machinery must reach FPS input,
    // not trigger tool/selection actions.
    const QPointF probeBefore = projectOrFail(vp, rme::Vec3(1.0f, 0.0f, 0.0f));
    QTest::keyPress(vp, Qt::Key_W);
    QTest::qWait(120);
    QTest::keyRelease(vp, Qt::Key_W);
    QCoreApplication::processEvents();
    const QPointF probeAfter = projectOrFail(vp, rme::Vec3(1.0f, 0.0f, 0.0f));
    QVERIFY2(pixelDistance(probeBefore, probeAfter) > 0.5,
             "W through QTest/shortcut path must move the FPS camera");
    QCOMPARE(static_cast<int>(f.context()->activeTool()),
             static_cast<int>(rme::EditorTool::EditPivot));
    QVERIFY(f.context()->selection() == std::vector<rme::PieceId>{first});

    QTest::keyClick(vp, Qt::Key_Q);
    QTest::keyClick(vp, Qt::Key_E);
    QTest::keyClick(vp, Qt::Key_A);
    QTest::keyClick(vp, Qt::Key_A, Qt::ControlModifier | Qt::ShiftModifier);
    QCoreApplication::processEvents();
    QVERIFY(vp->isFpsNavigationActive());
    QCOMPARE(static_cast<int>(f.context()->activeTool()),
             static_cast<int>(rme::EditorTool::EditPivot));
    QVERIFY(f.context()->selection() == std::vector<rme::PieceId>{first});

    releaseRmb(vp, center);
    QCoreApplication::processEvents();
    QVERIFY(!vp->isFpsNavigationActive());
    QVERIFY(!vp->isDragging());
    QVERIFY(vp->cursor().shape() != Qt::BlankCursor);
    QCOMPARE(static_cast<int>(f.context()->activeTool()),
             static_cast<int>(rme::EditorTool::EditPivot));
    QVERIFY(f.context()->selection() == std::vector<rme::PieceId>{first});

    // Normal window shortcuts work again after leaving FPS navigation.
    QTest::keyClick(f.window(), Qt::Key_W);
    QCoreApplication::processEvents();
    QCOMPARE(static_cast<int>(f.context()->activeTool()),
             static_cast<int>(rme::EditorTool::Move));
    QTest::keyClick(f.window(), Qt::Key_A);
    QCoreApplication::processEvents();
    QCOMPARE(static_cast<int>(f.context()->selection().size()),
             static_cast<int>(f.context()->document().model().pieces.size()));
}

void FpsNavigationTest::toolSwitchFrameAllAndFixedViewCancelFps() {
    // Tool switch while capturing.
    {
        GuiFixture f(makeOriginModel());
        showStable(f);
        rme::renderer::ViewportWidget* vp = f.viewport();
        triggerTool(f, rme::EditorTool::Move);
        const QPointF center = viewportCenter(vp);

        pressRmb(vp, center);
        QVERIFY(vp->isFpsNavigationActive());
        sendKeyPress(vp, Qt::Key_W);
        QTest::qWait(80);
        triggerTool(f, rme::EditorTool::EditPivot);
        QVERIFY2(!vp->isFpsNavigationActive(), "tool switch must end FPS navigation");
        QVERIFY(!vp->isDragging());
        QVERIFY(vp->cursor().shape() != Qt::BlankCursor);
        QVERIFY(QWidget::mouseGrabber() != vp);
        QCOMPARE(static_cast<int>(f.context()->activeTool()),
                 static_cast<int>(rme::EditorTool::EditPivot));

        const QPointF settled = projectOrFail(vp, rme::Vec3(1.0f, 0.0f, 0.0f));
        QTest::qWait(120);
        const QPointF later = projectOrFail(vp, rme::Vec3(1.0f, 0.0f, 0.0f));
        QVERIFY(pixelDistance(settled, later) < 0.5);
    }

    // frameAll() while capturing.
    {
        GuiFixture f(makeOriginModel());
        showStable(f);
        rme::renderer::ViewportWidget* vp = f.viewport();
        const QPointF center = viewportCenter(vp);

        pressRmb(vp, center);
        QVERIFY(vp->isFpsNavigationActive());
        sendKeyPress(vp, Qt::Key_W);
        QTest::qWait(80);
        vp->frameAll();
        QCoreApplication::processEvents();
        QVERIFY(!vp->isFpsNavigationActive());
        QVERIFY(!vp->isDragging());
        QVERIFY(vp->cursor().shape() != Qt::BlankCursor);
        QVERIFY(QWidget::mouseGrabber() != vp);

        const QPointF settled = projectOrFail(vp, rme::Vec3(1.0f, 0.0f, 0.0f));
        QTest::qWait(120);
        const QPointF later = projectOrFail(vp, rme::Vec3(1.0f, 0.0f, 0.0f));
        QVERIFY(pixelDistance(settled, later) < 0.5);
    }

    // setFixedView() while capturing.
    {
        GuiFixture f(makeOriginModel());
        showStable(f);
        rme::renderer::ViewportWidget* vp = f.viewport();
        triggerTool(f, rme::EditorTool::Move);
        const QPointF center = viewportCenter(vp);

        pressRmb(vp, center);
        QVERIFY(vp->isFpsNavigationActive());
        vp->setFixedView(rme::renderer::FixedView::PosX);
        QCoreApplication::processEvents();
        QVERIFY(!vp->isFpsNavigationActive());
        QVERIFY(!vp->isDragging());
        QVERIFY(vp->cursor().shape() != Qt::BlankCursor);
        QVERIFY(QWidget::mouseGrabber() != vp);
        QVERIFY(vp->activeFixedView().has_value());
        QCOMPARE(static_cast<int>(*vp->activeFixedView()),
                 static_cast<int>(rme::renderer::FixedView::PosX));
        QVERIFY(vp->isOrthographic());
        QCOMPARE(static_cast<int>(f.context()->activeTool()),
                 static_cast<int>(rme::EditorTool::Move));

        const QPointF settled = projectOrFail(vp, rme::Vec3(0.0f));
        QTest::qWait(120);
        const QPointF later = projectOrFail(vp, rme::Vec3(0.0f));
        QVERIFY(pixelDistance(settled, later) < 0.5);
    }
}

void FpsNavigationTest::fpsInputHandlerWASDQEMappingAndCursor() {
    QWidget widget;
    widget.resize(320, 240);
    widget.setCursor(Qt::CrossCursor);
    rme::renderer::FpsInputHandler handler;
    QVERIFY(!handler.isCapturing());
    QVERIFY(!handler.beginCapture(nullptr, QPointF(10.0, 10.0)));

    QVERIFY(handler.beginCapture(&widget, QPointF(160.0, 120.0)));
    QVERIFY(handler.isCapturing());
    QVERIFY(handler.cursorHidden());
    QCOMPARE(widget.cursor().shape(), Qt::BlankCursor);

    struct KeyExpectation {
        int key;
        bool rme::renderer::FpsKeyState::*flag;
    };
    const KeyExpectation mapping[] = {
        {Qt::Key_W, &rme::renderer::FpsKeyState::forward},
        {Qt::Key_S, &rme::renderer::FpsKeyState::back},
        {Qt::Key_A, &rme::renderer::FpsKeyState::left},
        {Qt::Key_D, &rme::renderer::FpsKeyState::right},
        {Qt::Key_Q, &rme::renderer::FpsKeyState::down},
        {Qt::Key_E, &rme::renderer::FpsKeyState::up},
    };
    for (const KeyExpectation& entry : mapping) {
        QKeyEvent press(QEvent::KeyPress, entry.key, Qt::NoModifier);
        QVERIFY2(handler.handleKeyPress(&press), qPrintable(QStringLiteral("key %1").arg(entry.key)));
        QVERIFY(handler.keyState().anyMovement());
        QVERIFY(handler.keyState().*entry.flag);
        if (entry.key == Qt::Key_Q) {
            QVERIFY(!handler.keyState().up);
        } else if (entry.key == Qt::Key_E) {
            QVERIFY(!handler.keyState().down);
        }
        QKeyEvent release(QEvent::KeyRelease, entry.key, Qt::NoModifier);
        QVERIFY(handler.handleKeyRelease(&release));
        QVERIFY(!(handler.keyState().*entry.flag));
        QVERIFY(!handler.keyState().anyMovement());
    }

    // Modifier synchronization (Shift sprint / Ctrl precision) via key events.
    QKeyEvent wWithMods(QEvent::KeyPress, Qt::Key_W,
                        Qt::ShiftModifier | Qt::ControlModifier);
    QVERIFY(handler.handleKeyPress(&wWithMods));
    QVERIFY(handler.keyState().forward);
    QVERIFY(handler.keyState().sprint);
    QVERIFY(handler.keyState().precision);
    handler.syncModifiers(Qt::NoModifier);
    QVERIFY(!handler.keyState().sprint);
    QVERIFY(!handler.keyState().precision);
    QVERIFY(handler.keyState().forward);

    // Mouse delta computation from absolute local positions.
    QPointF delta;
    QVERIFY(handler.handleMouseMove(&widget, QPointF(172.0, 125.0), &delta));
    QVERIFY(std::fabs(delta.x() - 12.0) < 1e-6);
    QVERIFY(std::fabs(delta.y() - 5.0) < 1e-6);

    handler.endCapture();
    QVERIFY(!handler.isCapturing());
    QVERIFY(!handler.cursorHidden());
    QCOMPARE(widget.cursor().shape(), Qt::CrossCursor);
    QVERIFY(!handler.keyState().anyMovement());
    QVERIFY(!handler.keyState().sprint);
    QVERIFY(!handler.keyState().precision);
    handler.endCapture();
    QVERIFY(!handler.isCapturing());
}

void FpsNavigationTest::invalidStoredCameraSettingsFallback() {
    const rme::ui::EditorSettingsData original = rme::ui::loadEditorSettings();
    SettingsRestoreGuard restoreGuard{original};

    const rme::ui::EditorSettingsData defaults;
    {
        QSettings store;
        store.setValue(QStringLiteral("editor/standardMoveStep"), -4.0);
        store.setValue(QStringLiteral("editor/fineMoveStep"), 0.0);
        store.setValue(QStringLiteral("camera/movementSpeed"), -1.0);
        store.setValue(QStringLiteral("camera/mouseSensitivity"), 0.0);
        store.setValue(QStringLiteral("camera/sprintMultiplier"), -2.0);
        store.setValue(QStringLiteral("camera/precisionMultiplier"),
                       QStringLiteral("not-a-number"));
        store.setValue(QStringLiteral("camera/invertY"), true);
        store.setValue(QStringLiteral("camera/fovDegrees"), -10.0);
        store.sync();
    }
    const rme::ui::EditorSettingsData loaded = rme::ui::loadEditorSettings();
    QVERIFY(std::fabs(loaded.standardMoveStep - defaults.standardMoveStep) < 1e-9);
    QVERIFY(std::fabs(loaded.fineMoveStep - defaults.fineMoveStep) < 1e-9);
    QVERIFY(std::fabs(loaded.cameraMovementSpeed - defaults.cameraMovementSpeed) < 1e-9);
    QVERIFY(std::fabs(loaded.cameraMouseSensitivity - defaults.cameraMouseSensitivity) < 1e-9);
    QVERIFY(std::fabs(loaded.cameraSprintMultiplier - defaults.cameraSprintMultiplier) < 1e-9);
    QVERIFY(std::fabs(loaded.cameraPrecisionMultiplier - defaults.cameraPrecisionMultiplier) <
            1e-9);
    QVERIFY(loaded.cameraInvertY);
    QVERIFY(std::fabs(loaded.cameraFovDegrees - defaults.cameraFovDegrees) < 1e-9);

    rme::ui::EditorSettingsData invalid;
    invalid.standardMoveStep = std::numeric_limits<double>::quiet_NaN();
    invalid.fineMoveStep = std::numeric_limits<double>::infinity();
    invalid.cameraMovementSpeed = -1.0;
    invalid.cameraMouseSensitivity = std::numeric_limits<double>::quiet_NaN();
    invalid.cameraSprintMultiplier = 0.0;
    invalid.cameraPrecisionMultiplier = std::numeric_limits<double>::infinity();
    invalid.cameraInvertY = true;
    invalid.cameraFovDegrees = std::numeric_limits<double>::quiet_NaN();
    const rme::ui::EditorSettingsData sanitized = rme::ui::sanitizeEditorSettings(invalid);
    QVERIFY(std::fabs(sanitized.standardMoveStep - defaults.standardMoveStep) < 1e-9);
    QVERIFY(std::fabs(sanitized.fineMoveStep - defaults.fineMoveStep) < 1e-9);
    QVERIFY(std::fabs(sanitized.cameraMovementSpeed - defaults.cameraMovementSpeed) < 1e-9);
    QVERIFY(std::fabs(sanitized.cameraMouseSensitivity - defaults.cameraMouseSensitivity) < 1e-9);
    QVERIFY(std::fabs(sanitized.cameraSprintMultiplier - defaults.cameraSprintMultiplier) < 1e-9);
    QVERIFY(std::fabs(sanitized.cameraPrecisionMultiplier -
                      defaults.cameraPrecisionMultiplier) < 1e-9);
    QVERIFY(sanitized.cameraInvertY);
    QVERIFY(std::fabs(sanitized.cameraFovDegrees - defaults.cameraFovDegrees) < 1e-9);
}
