#include "gui_tests.h"

#include "gui_test_support.h"

#include "core/Geometry.h"

#include <QAction>
#include <QApplication>
#include <QCoreApplication>
#include <QDialog>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QTest>
#include <QTimer>

#include <algorithm>
#include <vector>

using namespace gui_test;

namespace {

void triggerTool(GuiFixture& f, rme::EditorTool tool) {
    QAction* action = toolAction(f.window(), tool);
    QVERIFY(action != nullptr);
    action->trigger();
}

QPointF projectedWorld(rme::renderer::ViewportWidget* vp, const rme::Vec3& world) {
    const rme::renderer::ScreenPoint sp = vp->projectToScreen(world);
    return QPointF(static_cast<qreal>(sp.x), static_cast<qreal>(sp.y));
}

bool boxDragPoints(rme::renderer::ViewportWidget* vp, QPointF* start, QPointF* end) {
    const rme::renderer::ScreenPoint a = vp->projectToScreen(rme::Vec3(-2.5f, 2.5f, 1.0f));
    const rme::renderer::ScreenPoint b = vp->projectToScreen(rme::Vec3(2.5f, -2.5f, 1.0f));
    if (!a.visible || !b.visible) return false;
    *start = QPointF(static_cast<qreal>(a.x), static_cast<qreal>(a.y));
    *end = QPointF(static_cast<qreal>(b.x), static_cast<qreal>(b.y));
    return true;
}

bool containsPiece(const std::vector<rme::PieceId>& ids, rme::PieceId id) {
    return std::find(ids.begin(), ids.end(), id) != ids.end();
}

} // namespace

void InputHandlerAuditTest::windowEscapeShortcutFromNonViewportFocus() {
    GuiFixture f(makeMainModel());
    f.showAndActivate();
    QVERIFY(f.sceneTree() != nullptr);

    QAction* escape = f.action("rmeActionEscape");
    QVERIFY(escape != nullptr);
    QVERIFY2(f.window()->actions().contains(escape),
             "Escape action must be registered on MainWindow via addAction");
    QCOMPARE(escape->shortcutContext(), Qt::WindowShortcut);
    QVERIFY(!escape->shortcuts().isEmpty());

    triggerTool(f, rme::EditorTool::EditPivot);
    QCOMPARE(static_cast<int>(f.context()->activeTool()), static_cast<int>(rme::EditorTool::EditPivot));
    const rme::Model before = f.context()->document().model();

    // Move focus away from the viewport to the Scene Tree.
    f.sceneTree()->setFocus(Qt::OtherFocusReason);
    QCoreApplication::processEvents();
    QVERIFY2(f.sceneTree()->hasFocus(), "SceneTree should own keyboard focus");
    QVERIFY(QApplication::focusWidget() != f.viewport());

    QTest::keyClick(f.sceneTree(), Qt::Key_Escape);
    QCoreApplication::processEvents();
    QVERIFY2(f.context()->activeTool() == rme::EditorTool::Select,
             "window-level Esc shortcut must exit EditPivot when focus is on SceneTree");
    QVERIFY(f.context()->viewport()->tool() == rme::EditorTool::Select);
    QVERIFY(toolAction(f.window(), rme::EditorTool::Select)->isChecked());
    QVERIFY(f.statusLabel()->text() == expectedStatusText(rme::EditorTool::Select));
    QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 0);
    QVERIFY(modelsEquivalent(f.context()->document().model(), before));
}

void InputHandlerAuditTest::escapeCancelsCameraDrags() {
    GuiFixture f(makeMainModel());
    rme::renderer::ViewportWidget* vp = f.viewport();
    QAction* escape = f.action("rmeActionEscape");
    QVERIFY(escape != nullptr);
    QVERIFY(vp->width() > 0 && vp->height() > 0);
    const QPointF center(vp->width() * 0.5, vp->height() * 0.5);
    const rme::Model before = f.context()->document().model();
    triggerTool(f, rme::EditorTool::Select);

    // MMB orbit drag pressed and held; Escape cancels without changing tool/model.
    sendMousePressButton(vp, center, Qt::MiddleButton);
    QVERIFY2(vp->isDragging(), "MMB press must start a camera orbit drag");
    escape->trigger();
    QVERIFY2(!vp->isDragging(), "Escape must cancel MMB camera drag");
    QCOMPARE(static_cast<int>(f.context()->activeTool()), static_cast<int>(rme::EditorTool::Select));
    QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 0);
    QVERIFY(modelsEquivalent(f.context()->document().model(), before));
    sendMouseReleaseButton(vp, center, Qt::MiddleButton);
    QVERIFY(!vp->isDragging());
    QVERIFY(modelsEquivalent(f.context()->document().model(), before));

    // RMB free-look drag pressed and held; Escape cancels without changing tool/model.
    sendMousePressButton(vp, center, Qt::RightButton);
    QVERIFY2(vp->isDragging(), "RMB press must start a free-look drag");
    escape->trigger();
    QVERIFY2(!vp->isDragging(), "Escape must cancel RMB free-look drag");
    QCOMPARE(static_cast<int>(f.context()->activeTool()), static_cast<int>(rme::EditorTool::Select));
    QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 0);
    QVERIFY(modelsEquivalent(f.context()->document().model(), before));
    sendMouseReleaseButton(vp, center, Qt::RightButton);
    QVERIFY(!vp->isDragging());
    QVERIFY(modelsEquivalent(f.context()->document().model(), before));

    // Escape during an active EditPivot tool with no drag returns to Select.
    QVERIFY(f.context()->setTool(rme::EditorTool::EditPivot));
    QCoreApplication::processEvents();
    QVERIFY(!vp->isDragging());
    escape->trigger();
    QVERIFY2(f.context()->activeTool() == rme::EditorTool::Select,
             "Esc outside drag must return from EditPivot to Select");
    QVERIFY(toolAction(f.window(), rme::EditorTool::Select)->isChecked());
    QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 0);
    QVERIFY(modelsEquivalent(f.context()->document().model(), before));
}

void InputHandlerAuditTest::ctrlClickVertexBeatsEditPivotGizmo() {
    rme::PieceId pieceId = rme::kInvalidPiece;
    GuiFixture f(makePivotVertexModel(&pieceId));
    QVERIFY(pieceId != rme::kInvalidPiece);
    f.context()->setSelection({pieceId}, pieceId);
    triggerTool(f, rme::EditorTool::EditPivot);

    const rme::Model before = f.context()->document().model();
    const rme::Piece* piece = before.findPiece(pieceId);
    QVERIFY(piece != nullptr);
    QVERIFY(!piece->mesh.vertices.empty());
    const rme::Vec3 localVertex0 = piece->mesh.vertices[0].position;
    const rme::Vec3 worldVertex0 =
        rme::Vec3(rme::worldMatrix(before, pieceId) * rme::Vec4(localVertex0, 1.0f));
    const rme::Vec3 oldPivot = rme::worldPivot(before, pieceId);
    QVERIFY2(vecNear(worldVertex0, oldPivot, 1e-4f),
             "test setup: vertex 0 must coincide with the piece pivot/gizmo origin");
    const rme::renderer::ScreenPoint sp = f.viewport()->projectToScreen(worldVertex0);
    QVERIFY(sp.visible);
    const QPointF screenPos(static_cast<qreal>(sp.x), static_cast<qreal>(sp.y));

    // Ctrl+Left press at the vertex under the gizmo center must pick the vertex,
    // not start a pivot drag.
    sendMousePress(f.viewport(), screenPos, Qt::ControlModifier);
    const auto& selectedVertex = f.context()->selectedVertex();
    QVERIFY2(selectedVertex.has_value(), "Ctrl+Click must pick the vertex under the gizmo handle");
    QCOMPARE(selectedVertex->piece, pieceId);
    QCOMPARE(selectedVertex->vertexIndex, 0u);
    QVERIFY2(!f.viewport()->isDragging(), "Ctrl+Click vertex pick must not start a gizmo drag");
    QVERIFY(!f.context()->pivotPreviewWorld(pieceId).has_value());
    QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 0);
    QVERIFY2(modelsEquivalent(f.context()->document().model(), before),
             "Ctrl+Click vertex pick must not modify the model");
    sendMouseRelease(f.viewport(), screenPos, Qt::NoModifier);
    QVERIFY(!f.viewport()->isDragging());
    QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 0);
    QVERIFY(modelsEquivalent(f.context()->document().model(), before));
    QVERIFY(vecNear(rme::worldPivot(f.context()->document().model(), pieceId), oldPivot));

    // Sanity: the same point without Ctrl hits the gizmo center handle and starts a drag.
    sendMousePress(f.viewport(), screenPos, Qt::NoModifier);
    QVERIFY2(f.viewport()->isDragging(), "sanity: unmodified press at vertex should hit gizmo center");
    sendKeyPress(f.viewport(), Qt::Key_Escape);
    QVERIFY(!f.viewport()->isDragging());
    QCOMPARE(static_cast<int>(f.context()->activeTool()), static_cast<int>(rme::EditorTool::EditPivot));
    QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 0);
    QVERIFY(modelsEquivalent(f.context()->document().model(), before));
    sendMouseRelease(f.viewport(), screenPos, Qt::NoModifier);
}

void InputHandlerAuditTest::missedReleaseCancelsBoxSelect() {
    int boxFinishedCount = 0;
    BoxModelIds ids;
    GuiFixture f(makeBoxSelectModel(&ids));
    QVERIFY(ids.front != rme::kInvalidPiece);
    QVERIFY(ids.leftSide != rme::kInvalidPiece);
    rme::renderer::ViewportWidget* vp = f.viewport();
    QObject::connect(vp, &rme::renderer::ViewportWidget::boxSelectFinished, f.window(),
                     [&boxFinishedCount](const std::vector<rme::PieceId>&, Qt::KeyboardModifiers) {
                         ++boxFinishedCount;
                     });

    triggerTool(f, rme::EditorTool::BoxSelect);
    f.context()->setSelection({ids.leftSide}, ids.leftSide);
    const std::vector<rme::PieceId> selectionBefore = f.context()->selection();
    const rme::Model before = f.context()->document().model();
    QPointF start;
    QPointF end;
    QVERIFY(boxDragPoints(vp, &start, &end));

    // Press starts box drag; a move without LeftButton in buttons indicates the
    // release was lost and must cancel the drag instead of leaving it stuck.
    sendMousePress(vp, start);
    QVERIFY(vp->isDragging());
    sendMouseMoveWithButtons(vp, end, Qt::NoButton);
    QVERIFY2(!vp->isDragging(), "move with no LeftButton must cancel a missed-release box drag");
    QVERIFY2(f.context()->selection() == selectionBefore, "cancelled box drag changed selection");
    QCOMPARE(boxFinishedCount, 0);
    QCOMPARE(static_cast<int>(f.context()->activeTool()), static_cast<int>(rme::EditorTool::BoxSelect));
    QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 0);
    QVERIFY(modelsEquivalent(f.context()->document().model(), before));

    // A later release must be harmless and must not apply the rectangle.
    sendMouseRelease(vp, end);
    QVERIFY(!vp->isDragging());
    QVERIFY(f.context()->selection() == selectionBefore);
    QCOMPARE(boxFinishedCount, 0);

    // A subsequent normal press/move/release must still box-select correctly.
    sendMousePress(vp, start);
    QVERIFY(vp->isDragging());
    sendMouseMove(vp, end);
    QVERIFY(vp->isDragging());
    sendMouseRelease(vp, end);
    QVERIFY(!vp->isDragging());
    QCOMPARE(boxFinishedCount, 1);
    const std::vector<rme::PieceId> selected = f.context()->selection();
    QVERIFY2(selected.size() == 1 && selected.front() == ids.front,
             "normal box drag after cancellation must select the visible front piece");
    QCOMPARE(f.context()->activePiece(), ids.front);
    QCOMPARE(static_cast<int>(f.context()->activeTool()), static_cast<int>(rme::EditorTool::BoxSelect));
}

void InputHandlerAuditTest::pressModifiersPreservedForClicks() {
    MainModelIds ids;
    GuiFixture f(makeMainModel(&ids));
    QVERIFY(ids.turret != rme::kInvalidPiece);
    QVERIFY(ids.optic != rme::kInvalidPiece);
    rme::renderer::ViewportWidget* vp = f.viewport();
    const rme::Vec3 opticPivot = rme::worldPivot(f.context()->document().model(), ids.optic);
    const QPointF opticPoint = projectedWorld(vp, opticPivot);
    const rme::Model before = f.context()->document().model();

    // ClickPending path (Move tool): Ctrl held at press, released without modifiers.
    // Existing selection {turret, optic}; Ctrl+click toggles optic off.
    triggerTool(f, rme::EditorTool::Move);
    f.context()->setSelection({ids.turret, ids.optic}, ids.turret);
    sendMousePress(vp, opticPoint, Qt::ControlModifier);
    QVERIFY(vp->isDragging());
    sendMouseRelease(vp, opticPoint, Qt::NoModifier);
    QVERIFY(!vp->isDragging());
    const std::vector<rme::PieceId> afterCtrl = f.context()->selection();
    QVERIFY2(afterCtrl.size() == 1 && afterCtrl.front() == ids.turret,
             "Ctrl from press must be applied as toggle on release without modifiers");
    QCOMPARE(f.context()->activePiece(), ids.turret);
    QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 0);
    QVERIFY(modelsEquivalent(f.context()->document().model(), before));

    // ClickPending path: Shift held at press, released without modifiers adds optic.
    f.context()->setSelection({ids.turret}, ids.turret);
    sendMousePress(vp, opticPoint, Qt::ShiftModifier);
    QVERIFY(vp->isDragging());
    sendMouseRelease(vp, opticPoint, Qt::NoModifier);
    QVERIFY(!vp->isDragging());
    const std::vector<rme::PieceId> afterShift = f.context()->selection();
    QVERIFY2(afterShift.size() == 2 && containsPiece(afterShift, ids.turret) &&
                 containsPiece(afterShift, ids.optic),
             "Shift from press must be applied as additive selection on release without modifiers");
    QCOMPARE(f.context()->activePiece(), ids.optic);

    // BoxSelect click path (no drag): Ctrl held at press, released without modifiers toggles.
    triggerTool(f, rme::EditorTool::BoxSelect);
    f.context()->setSelection({ids.turret, ids.optic}, ids.turret);
    sendMousePress(vp, opticPoint, Qt::ControlModifier);
    QVERIFY(vp->isDragging());
    sendMouseRelease(vp, opticPoint, Qt::NoModifier);
    QVERIFY(!vp->isDragging());
    const std::vector<rme::PieceId> afterBoxCtrl = f.context()->selection();
    QVERIFY2(afterBoxCtrl.size() == 1 && afterBoxCtrl.front() == ids.turret,
             "BoxSelect click must preserve Ctrl modifier from press when release has none");
    QCOMPARE(f.context()->activePiece(), ids.turret);
    QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 0);
    QVERIFY(modelsEquivalent(f.context()->document().model(), before));
}

void InputHandlerAuditTest::collisionTargetPersistsOnlyForMoveAndScale() {
    GuiFixture f(makeMainModel());
    rme::EditorContext* ctx = f.context();
    rme::renderer::ViewportWidget* vp = f.viewport();
    QCOMPARE(static_cast<int>(ctx->activeTool()), static_cast<int>(rme::EditorTool::Select));

    vp->setCollisionEditTarget(rme::renderer::CollisionEditTarget::UnitCollision);
    QVERIFY(vp->collisionEditTarget() == rme::renderer::CollisionEditTarget::UnitCollision);

    QVERIFY(ctx->setTool(rme::EditorTool::Move));
    QVERIFY2(vp->collisionEditTarget() == rme::renderer::CollisionEditTarget::UnitCollision,
             "collision target must persist when switching to Move");
    QVERIFY(ctx->setTool(rme::EditorTool::Scale));
    QVERIFY2(vp->collisionEditTarget() == rme::renderer::CollisionEditTarget::UnitCollision,
             "collision target must persist when switching from Move to Scale");
    QVERIFY(ctx->setTool(rme::EditorTool::Select));
    QVERIFY2(vp->collisionEditTarget() == rme::renderer::CollisionEditTarget::None,
             "collision target must clear when switching to Select");

    auto resetToSelect = [&]() {
        if (ctx->activeTool() != rme::EditorTool::Select) QVERIFY(ctx->setTool(rme::EditorTool::Select));
        QCOMPARE(static_cast<int>(ctx->activeTool()), static_cast<int>(rme::EditorTool::Select));
    };
    auto checkClearsFor = [&](rme::EditorTool tool) {
        resetToSelect();
        vp->setCollisionEditTarget(rme::renderer::CollisionEditTarget::UnitCollision);
        QVERIFY(vp->collisionEditTarget() == rme::renderer::CollisionEditTarget::UnitCollision);
        QVERIFY(ctx->setTool(tool));
        QVERIFY2(vp->collisionEditTarget() == rme::renderer::CollisionEditTarget::None,
                 qPrintable(QStringLiteral("collision target must clear for tool %1")
                                .arg(static_cast<int>(tool))));
    };
    checkClearsFor(rme::EditorTool::EditPivot);
    checkClearsFor(rme::EditorTool::BoxSelect);
}

void InputHandlerAuditTest::doubleClickForwardingAndF7ShortcutGuard() {
    // Non-Select BoxSelect: double-click must forward to press and start box drag.
    {
        BoxModelIds ids;
        GuiFixture f(makeBoxSelectModel(&ids));
        triggerTool(f, rme::EditorTool::BoxSelect);
        QPointF start;
        QPointF end;
        QVERIFY(boxDragPoints(f.viewport(), &start, &end));
        f.context()->clearSelection();

        sendMouseDoubleClick(f.viewport(), start);
        QVERIFY2(f.viewport()->isDragging(),
                 "double-click in BoxSelect must forward to mouse press instead of being swallowed");
        sendMouseMove(f.viewport(), end);
        sendMouseRelease(f.viewport(), end);
        QVERIFY(!f.viewport()->isDragging());
        const std::vector<rme::PieceId> selected = f.context()->selection();
        QVERIFY2(selected.size() == 1 && selected.front() == ids.front,
                 "double-click forwarded box drag must select front piece");
        QCOMPARE(static_cast<int>(f.context()->activeTool()), static_cast<int>(rme::EditorTool::BoxSelect));
    }

    // Non-Select EditPivot: double-click on the X axis handle starts a gizmo drag.
    {
        MainModelIds ids;
        GuiFixture f(makeMainModel(&ids));
        f.context()->setSelection({ids.turret}, ids.turret);
        triggerTool(f, rme::EditorTool::EditPivot);
        const rme::Model before = f.context()->document().model();
        const rme::Vec3 pivot = rme::worldPivot(before, ids.turret);
        const AxisHandleGeometry h = xAxisHandleGeometry(f.viewport(), pivot);
        QVERIFY(h.valid);
        sendMouseDoubleClick(f.viewport(), h.pressPoint);
        QVERIFY2(f.viewport()->isDragging(),
                 "double-click in EditPivot on gizmo handle must forward to press/start drag");
        sendMouseMove(f.viewport(), h.dragPoint);
        QVERIFY(f.context()->pivotPreviewWorld(ids.turret).has_value());
        QAction* escape = f.action("rmeActionEscape");
        QVERIFY(escape != nullptr);
        escape->trigger();
        QVERIFY(!f.viewport()->isDragging());
        QVERIFY(!f.context()->pivotPreviewWorld(ids.turret).has_value());
        QCOMPARE(static_cast<int>(f.context()->activeTool()), static_cast<int>(rme::EditorTool::EditPivot));
        QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 0);
        QVERIFY(modelsEquivalent(f.context()->document().model(), before));
        sendMouseRelease(f.viewport(), h.dragPoint);
    }

    // F7 validate shortcut is disabled while a text field has focus and restored after.
    {
        GuiFixture f(makeMainModel());
        f.showAndActivate();
        QLineEdit* search = f.window()->findChild<QLineEdit*>(QStringLiteral("sceneTreeSearch"));
        QPlainTextEdit* log = f.window()->findChild<QPlainTextEdit*>(QStringLiteral("rmeLogView"));
        QVERIFY(search != nullptr);
        QVERIFY(log != nullptr);
        QAction* validate = nullptr;
        for (QAction* action : f.window()->findChildren<QAction*>()) {
            if (action->text() == QStringLiteral("Проверить модель")) {
                validate = action;
                break;
            }
        }
        QVERIFY2(validate != nullptr, "validate action not found");
        QVERIFY(!validate->shortcuts().isEmpty());

        const QString beforeLog = log->toPlainText();
        QVERIFY(!beforeLog.contains(QStringLiteral("Проверка модели:")));

        search->setFocus(Qt::OtherFocusReason);
        QCoreApplication::processEvents();
        QVERIFY2(search->hasFocus(), "search field should have focus");
        QVERIFY2(validate->shortcuts().isEmpty(),
                 "F7 must be removed while an editable text field has focus");
        QTest::keyClick(search, Qt::Key_F7);
        QCoreApplication::processEvents();
        QVERIFY2(!log->toPlainText().contains(QStringLiteral("Проверка модели:")),
                 "guarded F7 must not run validation while typing in a text field");

        f.sceneTree()->setFocus(Qt::OtherFocusReason);
        QCoreApplication::processEvents();
        QVERIFY2(!validate->shortcuts().isEmpty(),
                 "F7 shortcut must be restored after focus leaves the text field");

        // Auto-close the validation message box so the modal dialog cannot block tests.
        QTimer::singleShot(0, []() {
            if (QWidget* modal = QApplication::activeModalWidget()) {
                if (auto* dialog = qobject_cast<QDialog*>(modal)) dialog->accept();
                else modal->close();
            }
        });
        QTest::keyClick(f.sceneTree(), Qt::Key_F7);
        QCoreApplication::processEvents();
        QVERIFY2(log->toPlainText().contains(QStringLiteral("Проверка модели:")),
                 "F7 should run validation after focus leaves the text field");
        QVERIFY(QApplication::activeModalWidget() == nullptr);
    }
}
