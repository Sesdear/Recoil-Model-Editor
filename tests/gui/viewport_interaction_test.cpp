#include "gui_tests.h"

#include "gui_test_support.h"

#include "core/Geometry.h"
#include "scene/TransformOps.h"

#include <QTest>

#include <algorithm>
#include <cmath>
#include <vector>

using namespace gui_test;

namespace {

void selectSingle(GuiFixture& f, rme::PieceId id) {
    f.context()->setSelection({id}, id);
}

void triggerTool(GuiFixture& f, rme::EditorTool tool) {
    QAction* action = toolAction(f.window(), tool);
    QVERIFY(action != nullptr);
    action->trigger();
}

bool dragXAxis(GuiFixture& f, const rme::Vec3& pivot) {
    const AxisHandleGeometry h = xAxisHandleGeometry(f.viewport(), pivot);
    if (!h.valid) return false;
    sendMousePress(f.viewport(), h.pressPoint);
    if (!f.viewport()->isDragging()) return false;
    sendMouseMove(f.viewport(), h.dragPoint);
    if (!f.viewport()->isDragging()) return false;
    sendMouseRelease(f.viewport(), h.dragPoint);
    return !f.viewport()->isDragging();
}

} // namespace

void ViewportInteractionTest::pivotDragKeepsGeometryAndChild() {
    MainModelIds ids;
    GuiFixture f(makeMainModel(&ids));
    QVERIFY(ids.turret != rme::kInvalidPiece);
    QVERIFY(ids.barrel != rme::kInvalidPiece);
    selectSingle(f, ids.turret);
    triggerTool(f, rme::EditorTool::EditPivot);

    const rme::Model before = f.context()->document().model();
    const rme::Vec3 oldPivot = rme::worldPivot(before, ids.turret);
    const rme::Vec3 oldChildPivot = rme::worldPivot(before, ids.barrel);
    const std::vector<rme::Vec3> oldGeometry = worldVertices(before, ids.turret);
    const std::vector<rme::Vec3> oldChildGeometry = worldVertices(before, ids.barrel);
    const AxisHandleGeometry h = xAxisHandleGeometry(f.viewport(), oldPivot);
    QVERIFY(h.valid);

    sendMousePress(f.viewport(), h.pressPoint);
    QVERIFY(f.viewport()->isDragging());
    sendMouseMove(f.viewport(), h.dragPoint);
    QVERIFY(f.viewport()->isDragging());
    const std::optional<rme::Vec3> preview = f.context()->pivotPreviewWorld(ids.turret);
    QVERIFY(preview.has_value());
    QVERIFY(preview->x > oldPivot.x + 0.1f);
    QVERIFY(vecNear(f.context()->displayWorldPivot(ids.turret), *preview));
    QVERIFY(modelsEquivalent(f.context()->document().model(), before));
    sendMouseRelease(f.viewport(), h.dragPoint);

    QVERIFY(!f.viewport()->isDragging());
    QVERIFY(!f.context()->pivotPreviewWorld(ids.turret).has_value());
    QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 1);
    QCOMPARE(static_cast<int>(f.context()->document().redoDepth()), 0);

    const rme::Model& after = f.context()->document().model();
    const rme::Vec3 newPivot = rme::worldPivot(after, ids.turret);
    const rme::Vec3 delta = newPivot - oldPivot;
    QVERIFY2(delta.x > 0.2f, qPrintable(QStringLiteral("expected +X pivot delta, got %1").arg(formatVec(delta))));
    QVERIFY2(std::fabs(delta.y) < 0.02f, qPrintable(QStringLiteral("unexpected Y delta %1").arg(formatVec(delta))));
    QVERIFY2(std::fabs(delta.z) < 0.02f, qPrintable(QStringLiteral("unexpected Z delta %1").arg(formatVec(delta))));

    // World geometry of the piece and its direct child must stay fixed.
    QVERIFY2(positionsNear(worldVertices(after, ids.turret), oldGeometry),
             "piece world vertices moved during pivot drag");
    QVERIFY2(positionsNear(worldVertices(after, ids.barrel), oldChildGeometry),
             "child world vertices moved during pivot drag");
    QVERIFY2(vecNear(rme::worldPivot(after, ids.barrel), oldChildPivot),
             "child world pivot moved during pivot drag");
    QVERIFY(after.findPiece(ids.turret)->children == before.findPiece(ids.turret)->children);
}

void ViewportInteractionTest::pivotDragUndoRedo() {
    MainModelIds ids;
    GuiFixture f(makeMainModel(&ids));
    selectSingle(f, ids.turret);
    triggerTool(f, rme::EditorTool::EditPivot);

    const rme::Model before = f.context()->document().model();
    const rme::Vec3 oldPivot = rme::worldPivot(before, ids.turret);
    QVERIFY(dragXAxis(f, oldPivot));
    QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 1);

    const rme::Model afterDrag = f.context()->document().model();
    const rme::Vec3 newPivot = rme::worldPivot(afterDrag, ids.turret);
    QVERIFY(newPivot.x > oldPivot.x + 0.2f);

    QVERIFY(f.context()->undo());
    QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 0);
    QCOMPARE(static_cast<int>(f.context()->document().redoDepth()), 1);
    QVERIFY2(vecNear(rme::worldPivot(f.context()->document().model(), ids.turret), oldPivot),
             "undo did not restore pivot");
    QVERIFY2(modelsEquivalent(f.context()->document().model(), before),
             "undo did not restore mesh/child transforms");

    QVERIFY(f.context()->redo());
    QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 1);
    QCOMPARE(static_cast<int>(f.context()->document().redoDepth()), 0);
    QVERIFY2(vecNear(rme::worldPivot(f.context()->document().model(), ids.turret), newPivot),
             "redo did not restore moved pivot");
    QVERIFY2(modelsEquivalent(f.context()->document().model(), afterDrag),
             "redo did not restore moved mesh/child transforms");
}

void ViewportInteractionTest::pivotDragFailsWithLockedChild() {
    MainModelIds ids;
    rme::Model model = makeMainModel(&ids);
    QVERIFY(model.findPiece(ids.turret) != nullptr);
    QVERIFY(model.findPiece(ids.barrel) != nullptr);
    model.findPiece(ids.barrel)->locked = true;
    GuiFixture f(std::move(model));
    selectSingle(f, ids.turret);
    triggerTool(f, rme::EditorTool::EditPivot);

    const rme::Model before = f.context()->document().model();
    const rme::Vec3 oldPivot = rme::worldPivot(before, ids.turret);
    const std::vector<rme::Vec3> oldGeometry = worldVertices(before, ids.turret);
    const std::vector<rme::Vec3> oldChildGeometry = worldVertices(before, ids.barrel);
    const AxisHandleGeometry h = xAxisHandleGeometry(f.viewport(), oldPivot);
    QVERIFY(h.valid);

    sendMousePress(f.viewport(), h.pressPoint);
    QVERIFY(f.viewport()->isDragging());
    sendMouseMove(f.viewport(), h.dragPoint);
    QVERIFY(f.viewport()->isDragging());
    QVERIFY(f.context()->pivotPreviewWorld(ids.turret).has_value());
    sendMouseRelease(f.viewport(), h.dragPoint);

    QVERIFY(!f.viewport()->isDragging());
    QVERIFY(!f.context()->pivotPreviewWorld(ids.turret).has_value());
    QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 0);
    QCOMPARE(static_cast<int>(f.context()->document().redoDepth()), 0);
    QVERIFY2(modelsEquivalent(f.context()->document().model(), before),
             "failed pivot commit must not change model");
    QVERIFY(vecNear(rme::worldPivot(f.context()->document().model(), ids.turret), oldPivot));
    QVERIFY(positionsNear(worldVertices(f.context()->document().model(), ids.turret), oldGeometry));
    QVERIFY(positionsNear(worldVertices(f.context()->document().model(), ids.barrel), oldChildGeometry));
}

void ViewportInteractionTest::independentPivotsForTwoPieces() {
    MainModelIds ids;
    GuiFixture f(makeMainModel(&ids));
    triggerTool(f, rme::EditorTool::EditPivot);

    // First object: turret.
    selectSingle(f, ids.turret);
    const rme::Vec3 pivotA0 = rme::worldPivot(f.context()->document().model(), ids.turret);
    QVERIFY(dragXAxis(f, pivotA0));
    QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 1);
    const rme::Vec3 pivotA1 = rme::worldPivot(f.context()->document().model(), ids.turret);
    QVERIFY(pivotA1.x > pivotA0.x + 0.2f);
    const std::vector<rme::Vec3> geometryA = worldVertices(f.context()->document().model(), ids.turret);
    const std::vector<rme::Vec3> geometryChildA = worldVertices(f.context()->document().model(), ids.barrel);

    // Second object: optic; tool must stay EditPivot.
    selectSingle(f, ids.optic);
    QCOMPARE(static_cast<int>(f.context()->activeTool()), static_cast<int>(rme::EditorTool::EditPivot));
    QCOMPARE(f.statusLabel()->text(), expectedStatusText(rme::EditorTool::EditPivot));
    QVERIFY(toolAction(f.window(), rme::EditorTool::EditPivot)->isChecked());
    const rme::Vec3 pivotB0 = rme::worldPivot(f.context()->document().model(), ids.optic);
    const std::vector<rme::Vec3> geometryB = worldVertices(f.context()->document().model(), ids.optic);
    QVERIFY(dragXAxis(f, pivotB0));
    QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 2);

    const rme::Model& after = f.context()->document().model();
    const rme::Vec3 pivotB1 = rme::worldPivot(after, ids.optic);
    QVERIFY(pivotB1.x > pivotB0.x + 0.2f);
    QVERIFY2(vecNear(rme::worldPivot(after, ids.turret), pivotA1),
             "editing optic changed turret pivot");
    QVERIFY(positionsNear(worldVertices(after, ids.turret), geometryA));
    QVERIFY(positionsNear(worldVertices(after, ids.barrel), geometryChildA));
    QVERIFY(positionsNear(worldVertices(after, ids.optic), geometryB));
    QCOMPARE(f.statusLabel()->text(), expectedStatusText(rme::EditorTool::EditPivot));
}

void ViewportInteractionTest::multiSelectionMoveDrag() {
    MainModelIds ids;
    GuiFixture f(makeMainModel(&ids));
    f.context()->setSelection({ids.turret, ids.optic}, ids.optic);
    QCOMPARE(static_cast<int>(f.context()->selection().size()), 2);
    triggerTool(f, rme::EditorTool::Move);

    const rme::Model before = f.context()->document().model();
    const rme::Vec3 pivotTurret0 = rme::worldPivot(before, ids.turret);
    const rme::Vec3 pivotOptic0 = rme::worldPivot(before, ids.optic);
    const rme::Vec3 pivotBarrel0 = rme::worldPivot(before, ids.barrel);
    const std::vector<rme::Vec3> geomTurret0 = worldVertices(before, ids.turret);
    const std::vector<rme::Vec3> geomOptic0 = worldVertices(before, ids.optic);
    const std::vector<rme::Vec3> geomBarrel0 = worldVertices(before, ids.barrel);
    const rme::Vec3 origin = (pivotTurret0 + pivotOptic0) * 0.5f;
    QVERIFY(dragXAxis(f, origin));

    QCOMPARE(static_cast<int>(f.context()->selection().size()), 2);
    QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 1);
    QCOMPARE(static_cast<int>(f.context()->activeTool()), static_cast<int>(rme::EditorTool::Move));
    const rme::Model& after = f.context()->document().model();
    const rme::Vec3 deltaTurret = rme::worldPivot(after, ids.turret) - pivotTurret0;
    const rme::Vec3 deltaOptic = rme::worldPivot(after, ids.optic) - pivotOptic0;
    const rme::Vec3 deltaBarrel = rme::worldPivot(after, ids.barrel) - pivotBarrel0;
    QVERIFY2(deltaTurret.x > 0.2f,
             qPrintable(QStringLiteral("expected turret X move, got %1").arg(formatVec(deltaTurret))));
    QVERIFY2(vecNear(deltaTurret, deltaOptic, 2e-3f),
             qPrintable(QStringLiteral("selected pieces moved differently: %1 vs %2")
                            .arg(formatVec(deltaTurret), formatVec(deltaOptic))));
    QVERIFY2(vecNear(deltaTurret, deltaBarrel, 2e-3f),
             qPrintable(QStringLiteral("child did not follow parent move: %1 vs %2")
                            .arg(formatVec(deltaTurret), formatVec(deltaBarrel))));

    std::vector<rme::Vec3> movedTurret = geomTurret0;
    std::vector<rme::Vec3> movedOptic = geomOptic0;
    std::vector<rme::Vec3> movedBarrel = geomBarrel0;
    for (rme::Vec3& v : movedTurret) v += deltaTurret;
    for (rme::Vec3& v : movedOptic) v += deltaOptic;
    for (rme::Vec3& v : movedBarrel) v += deltaBarrel;
    QVERIFY(positionsNear(worldVertices(after, ids.turret), movedTurret, 2e-3f));
    QVERIFY(positionsNear(worldVertices(after, ids.optic), movedOptic, 2e-3f));
    QVERIFY(positionsNear(worldVertices(after, ids.barrel), movedBarrel, 2e-3f));

    QVERIFY(f.context()->undo());
    QVERIFY2(modelsEquivalent(f.context()->document().model(), before), "undo multi move failed");
    QCOMPARE(static_cast<int>(f.context()->selection().size()), 2);

    // Rotate tool: multi-selection rotation through the core selection API.
    triggerTool(f, rme::EditorTool::Rotate);
    QCOMPARE(static_cast<int>(f.context()->activeTool()), static_cast<int>(rme::EditorTool::Rotate));
    QCOMPARE(static_cast<int>(f.context()->selection().size()), 2);
    QVERIFY(toolAction(f.window(), rme::EditorTool::Rotate)->isChecked());
    {
        const rme::Model current = f.context()->document().model();
        const rme::Vec3 turretPivotBefore = rme::worldPivot(current, ids.turret);
        const rme::Vec3 opticPivotBefore = rme::worldPivot(current, ids.optic);
        std::vector<rme::PieceTransformChange> changes;
        const bool computed = rme::computeSelectionRotate(
            current, {ids.turret, ids.optic}, ids.optic, rme::RotationMode::MedianPoint,
            rme::Vec3(0.0f, 1.0f, 0.0f), 0.5f, changes, nullptr);
        QVERIFY2(computed, "computeSelectionRotate failed for two selected pieces");
        QVERIFY(!changes.empty());
        const bool committed = f.context()->commit(QStringLiteral("Rotate pieces"), [&](rme::Model& m) {
            return rme::applyTransformChanges(m, changes);
        });
        QVERIFY2(committed, "rotate commit failed");
        QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 1);
        const rme::Model& rotated = f.context()->document().model();
        QVERIFY(!vecNear(rme::worldPivot(rotated, ids.turret), turretPivotBefore, 1e-3f));
        QVERIFY(!vecNear(rme::worldPivot(rotated, ids.optic), opticPivotBefore, 1e-3f));
        QVERIFY(f.context()->undo());
        QVERIFY2(modelsEquivalent(f.context()->document().model(), before), "undo multi rotate failed");
    }

    // Scale tool: multi-selection scale drag along X via the viewport gizmo.
    triggerTool(f, rme::EditorTool::Scale);
    QCOMPARE(static_cast<int>(f.context()->activeTool()), static_cast<int>(rme::EditorTool::Scale));
    QCOMPARE(static_cast<int>(f.context()->selection().size()), 2);
    QVERIFY(toolAction(f.window(), rme::EditorTool::Scale)->isChecked());
    {
        const rme::Model current = f.context()->document().model();
        const rme::Vec3 origin = (rme::worldPivot(current, ids.turret) + rme::worldPivot(current, ids.optic)) * 0.5f;
        const std::vector<rme::Vec3> turretGeomBefore = worldVertices(current, ids.turret);
        const std::vector<rme::Vec3> opticGeomBefore = worldVertices(current, ids.optic);
        QVERIFY(dragXAxis(f, origin));
        QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 1);
        const rme::Model& scaled = f.context()->document().model();
        QVERIFY(!positionsNear(worldVertices(scaled, ids.turret), turretGeomBefore, 1e-3f));
        QVERIFY(!positionsNear(worldVertices(scaled, ids.optic), opticGeomBefore, 1e-3f));
        QCOMPARE(static_cast<int>(f.context()->selection().size()), 2);
        QVERIFY(f.context()->undo());
        QVERIFY2(modelsEquivalent(f.context()->document().model(), before), "undo multi scale failed");
    }
}

void ViewportInteractionTest::multiSelectionEditPivotDrag() {
    MainModelIds ids;
    GuiFixture f(makeMainModel(&ids));
    f.context()->setSelection({ids.turret, ids.optic}, ids.optic);
    triggerTool(f, rme::EditorTool::EditPivot);

    const rme::Model before = f.context()->document().model();
    const rme::Vec3 pivotTurret0 = rme::worldPivot(before, ids.turret);
    const rme::Vec3 pivotOptic0 = rme::worldPivot(before, ids.optic);
    const rme::Vec3 pivotBarrel0 = rme::worldPivot(before, ids.barrel);
    const std::vector<rme::Vec3> geomTurret0 = worldVertices(before, ids.turret);
    const std::vector<rme::Vec3> geomOptic0 = worldVertices(before, ids.optic);
    const std::vector<rme::Vec3> geomBarrel0 = worldVertices(before, ids.barrel);

    // Edit Pivot gizmo origin follows the active piece (optic).
    QVERIFY(dragXAxis(f, pivotOptic0));

    QCOMPARE(static_cast<int>(f.context()->selection().size()), 2);
    QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 1);
    QVERIFY(!f.context()->pivotPreviewWorld(ids.turret).has_value());
    QVERIFY(!f.context()->pivotPreviewWorld(ids.optic).has_value());
    const rme::Model& after = f.context()->document().model();
    const rme::Vec3 deltaTurret = rme::worldPivot(after, ids.turret) - pivotTurret0;
    const rme::Vec3 deltaOptic = rme::worldPivot(after, ids.optic) - pivotOptic0;
    QVERIFY(deltaOptic.x > 0.2f);
    QVERIFY2(vecNear(deltaTurret, deltaOptic, 2e-3f),
             qPrintable(QStringLiteral("multi pivot deltas differ: %1 vs %2")
                            .arg(formatVec(deltaTurret), formatVec(deltaOptic))));
    QVERIFY(vecNear(rme::worldPivot(after, ids.barrel), pivotBarrel0, 2e-3f));

    // Geometry of every piece stays fixed while both pivots move.
    QVERIFY(positionsNear(worldVertices(after, ids.turret), geomTurret0));
    QVERIFY(positionsNear(worldVertices(after, ids.optic), geomOptic0));
    QVERIFY(positionsNear(worldVertices(after, ids.barrel), geomBarrel0));
    QCOMPARE(static_cast<int>(f.context()->activeTool()), static_cast<int>(rme::EditorTool::EditPivot));
    QVERIFY(toolAction(f.window(), rme::EditorTool::EditPivot)->isChecked());

    const rme::Model afterDrag = after;
    QVERIFY(f.context()->undo());
    QVERIFY2(modelsEquivalent(f.context()->document().model(), before), "undo multi pivot failed");
    QVERIFY(f.context()->redo());
    QVERIFY2(modelsEquivalent(f.context()->document().model(), afterDrag), "redo multi pivot failed");
}
