#include "gui_tests.h"

#include "gui_test_support.h"

#include "core/Geometry.h"

#include <QCoreApplication>
#include <QTest>

#include <cmath>
#include <vector>

using namespace gui_test;

namespace {

bool verifyToolInvariant(const GuiFixture& f, rme::EditorTool expected, QString* error) {
    auto fail = [&](const QString& message) {
        if (error) *error = message;
        return false;
    };
    if (f.context()->activeTool() != expected) {
        return fail(QStringLiteral("context activeTool=%1 expected=%2")
                        .arg(static_cast<int>(f.context()->activeTool()))
                        .arg(static_cast<int>(expected)));
    }
    if (f.viewport()->tool() != expected) {
        return fail(QStringLiteral("viewport tool=%1 expected=%2")
                        .arg(static_cast<int>(f.viewport()->tool()))
                        .arg(static_cast<int>(expected)));
    }
    if (f.viewport()->toolManager() != &f.context()->toolManager()) {
        return fail(QStringLiteral("viewport does not use context ToolManager"));
    }
    if (f.viewport()->toolManager()->activeTool() != expected) {
        return fail(QStringLiteral("viewport ToolManager activeTool mismatch"));
    }
    if (f.context()->toolManager().activeTool() != expected) {
        return fail(QStringLiteral("context ToolManager activeTool mismatch"));
    }

    int checked = 0;
    for (const QString& objectName : toolActionObjectNames()) {
        QAction* action = findAction(f.window(), objectName.toLatin1().constData());
        if (!action) return fail(QStringLiteral("missing action %1").arg(objectName));
        if (action->isChecked()) ++checked;
    }
    if (checked != 1) {
        return fail(QStringLiteral("expected exactly one checked tool action, got %1").arg(checked));
    }
    QAction* expectedAction = toolAction(f.window(), expected);
    if (!expectedAction || !expectedAction->isChecked()) {
        return fail(QStringLiteral("expected action for tool %1 to be checked")
                        .arg(static_cast<int>(expected)));
    }
    if (expectedAction->objectName() != toolActionObjectNames().at(static_cast<int>(expected))) {
        return fail(QStringLiteral("unexpected expected action objectName"));
    }

    if (!f.statusLabel()) return fail(QStringLiteral("missing rmeStatusGizmo label"));
    const QString expectedText = expectedStatusText(expected);
    if (f.statusLabel()->text() != expectedText) {
        return fail(QStringLiteral("status label '%1' expected '%2'")
                        .arg(f.statusLabel()->text(), expectedText));
    }
    return true;
}

bool verifyModelUnchanged(const GuiFixture& f, const rme::Model& before, QString* error) {
    if (f.context()->document().undoDepth() != 0 || f.context()->document().redoDepth() != 0) {
        if (error) {
            *error = QStringLiteral("undo=%1 redo=%2 expected 0/0")
                         .arg(static_cast<qulonglong>(f.context()->document().undoDepth()))
                         .arg(static_cast<qulonglong>(f.context()->document().redoDepth()));
        }
        return false;
    }
    if (!modelsEquivalent(f.context()->document().model(), before)) {
        if (error) *error = QStringLiteral("model changed");
        return false;
    }
    return true;
}

bool verifyToolSelectionUnchanged(const GuiFixture& f, rme::EditorTool expected,
                                  const rme::Model& before, const std::vector<rme::PieceId>& selection,
                                  rme::PieceId active, QString* error) {
    if (!verifyToolInvariant(f, expected, error)) return false;
    if (f.context()->selection() != selection) {
        if (error) *error = QStringLiteral("selection changed on tool switch");
        return false;
    }
    if (f.context()->activePiece() != active) {
        if (error) *error = QStringLiteral("active piece changed on tool switch");
        return false;
    }
    return verifyModelUnchanged(f, before, error);
}

void triggerTool(QWidget* window, rme::EditorTool tool) {
    QAction* action = toolAction(window, tool);
    QVERIFY(action != nullptr);
    action->trigger();
}

} // namespace

void ToolSyncTest::initialState() {
    GuiFixture f(makeMainModel());
    QVERIFY(f.context() != nullptr);
    QVERIFY(f.viewport() != nullptr);
    QVERIFY(f.statusLabel() != nullptr);

    QString error;
    QVERIFY2(verifyToolInvariant(f, rme::EditorTool::Select, &error), qPrintable(error));
    QVERIFY(f.context()->selection().empty());
    QVERIFY(f.context()->activePiece() == rme::kInvalidPiece);
    QVERIFY(f.statusLabel()->text().contains(QStringLiteral("Select")));

    for (const QString& name : toolActionObjectNames()) {
        QAction* action = findAction(f.window(), name.toLatin1().constData());
        QVERIFY2(action != nullptr, qPrintable(name));
        QCOMPARE(action->isChecked(), name == QStringLiteral("rmeToolSelect"));
    }
}

void ToolSyncTest::transitionMatrixFromEditPivot() {
    GuiFixture f(makeMainModel());
    const rme::Model before = f.context()->document().model();

    const std::vector<rme::EditorTool> targets = {
        rme::EditorTool::Select, rme::EditorTool::BoxSelect, rme::EditorTool::Move,
        rme::EditorTool::Rotate, rme::EditorTool::Scale,
    };
    for (rme::EditorTool target : targets) {
        QVERIFY(f.context()->setTool(rme::EditorTool::EditPivot));
        QString error;
        QVERIFY2(verifyToolInvariant(f, rme::EditorTool::EditPivot, &error), qPrintable(error));

        QAction* action = toolAction(f.window(), target);
        QVERIFY(action != nullptr);
        action->trigger();

        QVERIFY2(verifyToolInvariant(f, target, &error),
                 qPrintable(QStringLiteral("target %1: %2").arg(static_cast<int>(target)).arg(error)));
        QVERIFY2(verifyModelUnchanged(f, before, &error), qPrintable(error));
    }
}

void ToolSyncTest::programmaticToolChanges() {
    GuiFixture f(makeMainModel());
    const rme::Model before = f.context()->document().model();

    QString error;
    QVERIFY(f.context()->setTool(rme::EditorTool::Move));
    QVERIFY2(verifyToolInvariant(f, rme::EditorTool::Move, &error), qPrintable(error));

    // Direct ToolManager mutation must also propagate to viewport and UI.
    QVERIFY(f.context()->toolManager().setTool(rme::EditorTool::Rotate));
    QVERIFY2(verifyToolInvariant(f, rme::EditorTool::Rotate, &error), qPrintable(error));

    QVERIFY(f.context()->setTool(rme::EditorTool::EditPivot));
    QVERIFY2(verifyToolInvariant(f, rme::EditorTool::EditPivot, &error), qPrintable(error));
    QVERIFY(f.context()->triggerTool(rme::EditorTool::EditPivot));
    QVERIFY2(verifyToolInvariant(f, rme::EditorTool::Rotate, &error), qPrintable(error));

    QVERIFY(f.context()->triggerTool(rme::EditorTool::EditPivot));
    QVERIFY2(verifyToolInvariant(f, rme::EditorTool::EditPivot, &error), qPrintable(error));
    QVERIFY(f.context()->setTool(rme::EditorTool::Scale));
    QVERIFY2(verifyToolInvariant(f, rme::EditorTool::Scale, &error), qPrintable(error));
    QVERIFY(f.context()->setTool(rme::EditorTool::Select));
    QVERIFY2(verifyToolInvariant(f, rme::EditorTool::Select, &error), qPrintable(error));

    QVERIFY2(verifyModelUnchanged(f, before, &error), qPrintable(error));
}

void ToolSyncTest::editPivotToggleAndHotkey() {
    GuiFixture f(makeMainModel());
    const rme::Model before = f.context()->document().model();
    QString error;

    // Previous = Move.
    triggerTool(f.window(), rme::EditorTool::Move);
    QVERIFY2(verifyToolInvariant(f, rme::EditorTool::Move, &error), qPrintable(error));
    triggerTool(f.window(), rme::EditorTool::EditPivot);
    QVERIFY2(verifyToolInvariant(f, rme::EditorTool::EditPivot, &error), qPrintable(error));
    triggerTool(f.window(), rme::EditorTool::EditPivot);
    QVERIFY2(verifyToolInvariant(f, rme::EditorTool::Move, &error), qPrintable(error));

    // Previous = Select.
    triggerTool(f.window(), rme::EditorTool::Select);
    QVERIFY2(verifyToolInvariant(f, rme::EditorTool::Select, &error), qPrintable(error));
    triggerTool(f.window(), rme::EditorTool::EditPivot);
    QVERIFY2(verifyToolInvariant(f, rme::EditorTool::EditPivot, &error), qPrintable(error));
    triggerTool(f.window(), rme::EditorTool::EditPivot);
    QVERIFY2(verifyToolInvariant(f, rme::EditorTool::Select, &error), qPrintable(error));

    QVERIFY2(verifyModelUnchanged(f, before, &error), qPrintable(error));

    // Hotkey T on a shown/activated offscreen window.
    GuiFixture hot(makeMainModel());
    hot.showAndActivate();
    QVERIFY2(verifyToolInvariant(hot, rme::EditorTool::Select, &error), qPrintable(error));
    const rme::Model hotBefore = hot.context()->document().model();

    QTest::keyClick(hot.window(), Qt::Key_T);
    QCoreApplication::processEvents();
    QVERIFY2(verifyToolInvariant(hot, rme::EditorTool::EditPivot, &error), qPrintable(error));

    QTest::keyClick(hot.window(), Qt::Key_T);
    QCoreApplication::processEvents();
    QVERIFY2(verifyToolInvariant(hot, rme::EditorTool::Select, &error), qPrintable(error));

    triggerTool(hot.window(), rme::EditorTool::Move);
    QVERIFY2(verifyToolInvariant(hot, rme::EditorTool::Move, &error), qPrintable(error));
    QTest::keyClick(hot.window(), Qt::Key_T);
    QCoreApplication::processEvents();
    QVERIFY2(verifyToolInvariant(hot, rme::EditorTool::EditPivot, &error), qPrintable(error));
    QTest::keyClick(hot.window(), Qt::Key_T);
    QCoreApplication::processEvents();
    QVERIFY2(verifyToolInvariant(hot, rme::EditorTool::Move, &error), qPrintable(error));

    QVERIFY2(verifyModelUnchanged(hot, hotBefore, &error), qPrintable(error));
}

void ToolSyncTest::escapeOutsideDragReturnsToSelect() {
    GuiFixture f(makeMainModel());
    const rme::Model before = f.context()->document().model();
    QString error;

    triggerTool(f.window(), rme::EditorTool::Move);
    triggerTool(f.window(), rme::EditorTool::EditPivot);
    QVERIFY2(verifyToolInvariant(f, rme::EditorTool::EditPivot, &error), qPrintable(error));

    QAction* escape = f.action("rmeActionEscape");
    QVERIFY(escape != nullptr);
    escape->trigger();
    QVERIFY2(verifyToolInvariant(f, rme::EditorTool::Select, &error), qPrintable(error));

    triggerTool(f.window(), rme::EditorTool::Move);
    QVERIFY2(verifyToolInvariant(f, rme::EditorTool::Move, &error), qPrintable(error));
    escape->trigger();
    QVERIFY2(verifyToolInvariant(f, rme::EditorTool::Select, &error), qPrintable(error));

    // Programmatic escape must update the same UI state.
    QVERIFY(f.context()->setTool(rme::EditorTool::BoxSelect));
    f.context()->handleEscape();
    QVERIFY2(verifyToolInvariant(f, rme::EditorTool::Select, &error), qPrintable(error));

    QVERIFY2(verifyModelUnchanged(f, before, &error), qPrintable(error));
}

void ToolSyncTest::repeatedToolSwitchCycles() {
    GuiFixture f(makeMainModel());
    MainModelIds ids;
    // Rebuild ids by inspecting loaded model names so selection stays valid.
    const rme::Model& model = f.context()->document().model();
    for (const rme::Piece& piece : model.pieces) {
        if (piece.name == "turret") ids.turret = piece.id;
    }
    QVERIFY(ids.turret != rme::kInvalidPiece);
    f.context()->setSelection({ids.turret}, ids.turret);

    const rme::Model before = model;
    const std::vector<rme::PieceId> selection = {ids.turret};
    const std::vector<rme::EditorTool> cycle = {
        rme::EditorTool::Select, rme::EditorTool::BoxSelect, rme::EditorTool::Move,
        rme::EditorTool::Rotate, rme::EditorTool::Scale, rme::EditorTool::EditPivot,
    };
    for (int round = 0; round < 4; ++round) {
        for (rme::EditorTool tool : cycle) {
            triggerTool(f.window(), tool);
            QString error;
            QVERIFY2(verifyToolSelectionUnchanged(f, tool, before, selection, ids.turret, &error),
                     qPrintable(QStringLiteral("round %1 tool %2: %3")
                                    .arg(round)
                                    .arg(static_cast<int>(tool))
                                    .arg(error)));
        }
    }
}

void ToolSyncTest::switchToolCancelsPivotDrag() {
    GuiFixture f(makeMainModel());
    MainModelIds ids;
    for (const rme::Piece& piece : f.context()->document().model().pieces) {
        if (piece.name == "turret") ids.turret = piece.id;
        if (piece.name == "barrel") ids.barrel = piece.id;
    }
    QVERIFY(ids.turret != rme::kInvalidPiece);
    QVERIFY(ids.barrel != rme::kInvalidPiece);

    f.context()->setSelection({ids.turret}, ids.turret);
    triggerTool(f.window(), rme::EditorTool::EditPivot);
    const rme::Model before = f.context()->document().model();
    const rme::Vec3 oldPivot = rme::worldPivot(before, ids.turret);
    const std::vector<rme::Vec3> oldTurretVertices = worldVertices(before, ids.turret);
    const std::vector<rme::Vec3> oldBarrelVertices = worldVertices(before, ids.barrel);
    const AxisHandleGeometry h = xAxisHandleGeometry(f.viewport(), oldPivot);
    QVERIFY(h.valid);

    sendMousePress(f.viewport(), h.pressPoint);
    QVERIFY(f.viewport()->isDragging());
    sendMouseMove(f.viewport(), h.dragPoint);
    QVERIFY(f.viewport()->isDragging());
    const std::optional<rme::Vec3> preview = f.context()->pivotPreviewWorld(ids.turret);
    QVERIFY(preview.has_value());
    QVERIFY(preview->x > oldPivot.x + 0.1f);
    QVERIFY2(modelsEquivalent(f.context()->document().model(), before), "model mutated during preview");
    QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 0);

    // Tool switch via action cancels the drag and clears preview without commit.
    triggerTool(f.window(), rme::EditorTool::Move);
    QString error;
    QVERIFY2(verifyToolInvariant(f, rme::EditorTool::Move, &error), qPrintable(error));
    QVERIFY(!f.viewport()->isDragging());
    QVERIFY(!f.context()->pivotPreviewWorld(ids.turret).has_value());
    QVERIFY2(modelsEquivalent(f.context()->document().model(), before), "model changed after tool switch");
    QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 0);
    QVERIFY(vecNear(rme::worldPivot(f.context()->document().model(), ids.turret), oldPivot));
    QVERIFY(positionsNear(worldVertices(f.context()->document().model(), ids.turret), oldTurretVertices));
    QVERIFY(positionsNear(worldVertices(f.context()->document().model(), ids.barrel), oldBarrelVertices));

    // A stale release after cancellation must not commit.
    sendMouseRelease(f.viewport(), h.dragPoint);
    QVERIFY2(verifyToolInvariant(f, rme::EditorTool::Move, &error), qPrintable(error));
    QVERIFY(!f.viewport()->isDragging());
    QVERIFY2(modelsEquivalent(f.context()->document().model(), before), "stale release changed model");
    QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 0);
}

void ToolSyncTest::editPivotActionDuringDragExitsToPrevious() {
    for (rme::EditorTool previous : {rme::EditorTool::Move, rme::EditorTool::Select}) {
        GuiFixture f(makeMainModel());
        rme::PieceId turret = rme::kInvalidPiece;
        for (const rme::Piece& piece : f.context()->document().model().pieces) {
            if (piece.name == "turret") turret = piece.id;
        }
        QVERIFY(turret != rme::kInvalidPiece);
        f.context()->setSelection({turret}, turret);

        triggerTool(f.window(), previous);
        triggerTool(f.window(), rme::EditorTool::EditPivot);
        QString error;
        QVERIFY2(verifyToolInvariant(f, rme::EditorTool::EditPivot, &error), qPrintable(error));

        const rme::Model before = f.context()->document().model();
        const AxisHandleGeometry h = xAxisHandleGeometry(f.viewport(), rme::worldPivot(before, turret));
        QVERIFY(h.valid);
        sendMousePress(f.viewport(), h.pressPoint);
        QVERIFY(f.viewport()->isDragging());
        sendMouseMove(f.viewport(), h.dragPoint);
        QVERIFY(f.viewport()->isDragging());
        QVERIFY(f.context()->pivotPreviewWorld(turret).has_value());

        // Triggering Edit Pivot again while active exits to the previous tool.
        triggerTool(f.window(), rme::EditorTool::EditPivot);
        QVERIFY2(verifyToolInvariant(f, previous, &error),
                 qPrintable(QStringLiteral("previous %1: %2")
                                .arg(static_cast<int>(previous))
                                .arg(error)));
        QVERIFY(!f.viewport()->isDragging());
        QVERIFY(!f.context()->pivotPreviewWorld(turret).has_value());
        QVERIFY2(modelsEquivalent(f.context()->document().model(), before), "model changed on exit");
        QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 0);

        sendMouseRelease(f.viewport(), h.dragPoint);
        QVERIFY2(verifyToolInvariant(f, previous, &error), qPrintable(error));
        QVERIFY(!f.viewport()->isDragging());
        QVERIFY2(modelsEquivalent(f.context()->document().model(), before), "release after exit committed");
        QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 0);
    }
}

void ToolSyncTest::escapeDuringDragCancelsAndStaysInTool() {
    GuiFixture f(makeMainModel());
    rme::PieceId turret = rme::kInvalidPiece;
    rme::PieceId barrel = rme::kInvalidPiece;
    for (const rme::Piece& piece : f.context()->document().model().pieces) {
        if (piece.name == "turret") turret = piece.id;
        if (piece.name == "barrel") barrel = piece.id;
    }
    QVERIFY(turret != rme::kInvalidPiece);
    QVERIFY(barrel != rme::kInvalidPiece);

    f.context()->setSelection({turret}, turret);
    triggerTool(f.window(), rme::EditorTool::EditPivot);
    const rme::Model before = f.context()->document().model();
    const rme::Vec3 oldPivot = rme::worldPivot(before, turret);
    const rme::Vec3 oldChildPivot = rme::worldPivot(before, barrel);
    const std::vector<rme::Vec3> oldGeometry = worldVertices(before, turret);
    const std::vector<rme::Vec3> oldChildGeometry = worldVertices(before, barrel);
    const AxisHandleGeometry h = xAxisHandleGeometry(f.viewport(), oldPivot);
    QVERIFY(h.valid);

    // MainWindow Escape action while dragging: cancel operation, stay in EditPivot.
    sendMousePress(f.viewport(), h.pressPoint);
    QVERIFY(f.viewport()->isDragging());
    sendMouseMove(f.viewport(), h.dragPoint);
    QVERIFY(f.context()->pivotPreviewWorld(turret).has_value());

    QAction* escape = f.action("rmeActionEscape");
    QVERIFY(escape != nullptr);
    escape->trigger();
    QString error;
    QVERIFY2(verifyToolInvariant(f, rme::EditorTool::EditPivot, &error), qPrintable(error));
    QVERIFY(!f.viewport()->isDragging());
    QVERIFY(!f.context()->pivotPreviewWorld(turret).has_value());
    QVERIFY2(modelsEquivalent(f.context()->document().model(), before), "model changed after Esc cancel");
    QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 0);
    QVERIFY(positionsNear(worldVertices(f.context()->document().model(), turret), oldGeometry));
    QVERIFY(positionsNear(worldVertices(f.context()->document().model(), barrel), oldChildGeometry));
    QVERIFY(vecNear(rme::worldPivot(f.context()->document().model(), turret), oldPivot));
    QVERIFY(vecNear(rme::worldPivot(f.context()->document().model(), barrel), oldChildPivot));
    sendMouseRelease(f.viewport(), h.dragPoint);
    QVERIFY2(modelsEquivalent(f.context()->document().model(), before), "release after Esc committed");
    QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 0);

    // Subsequent Esc outside drag returns to Select.
    escape->trigger();
    QVERIFY2(verifyToolInvariant(f, rme::EditorTool::Select, &error), qPrintable(error));
    QVERIFY2(modelsEquivalent(f.context()->document().model(), before), "model changed by Esc select");
    QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 0);

    // Direct viewport Escape handling: first cancels drag, second returns to Select.
    triggerTool(f.window(), rme::EditorTool::EditPivot);
    QVERIFY2(verifyToolInvariant(f, rme::EditorTool::EditPivot, &error), qPrintable(error));
    sendMousePress(f.viewport(), h.pressPoint);
    QVERIFY(f.viewport()->isDragging());
    sendMouseMove(f.viewport(), h.dragPoint);
    QVERIFY(f.context()->pivotPreviewWorld(turret).has_value());
    sendKeyPress(f.viewport(), Qt::Key_Escape);
    QVERIFY2(verifyToolInvariant(f, rme::EditorTool::EditPivot, &error), qPrintable(error));
    QVERIFY(!f.viewport()->isDragging());
    QVERIFY(!f.context()->pivotPreviewWorld(turret).has_value());
    sendMouseRelease(f.viewport(), h.dragPoint);
    QVERIFY2(modelsEquivalent(f.context()->document().model(), before), "viewport Esc cancel mutated model");
    QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 0);

    sendKeyPress(f.viewport(), Qt::Key_Escape);
    QVERIFY2(verifyToolInvariant(f, rme::EditorTool::Select, &error), qPrintable(error));
    QVERIFY2(modelsEquivalent(f.context()->document().model(), before), "viewport Esc select mutated model");
}
