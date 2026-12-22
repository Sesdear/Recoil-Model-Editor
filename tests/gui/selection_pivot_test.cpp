#include "gui_tests.h"

#include "gui_test_support.h"

#include "core/Geometry.h"
#include "scene/TransformOps.h"

#include <QCoreApplication>
#include <QTest>
#include <QTreeWidgetItemIterator>

#include <algorithm>
#include <cmath>
#include <vector>

using namespace gui_test;

namespace {

void triggerTool(GuiFixture& f, rme::EditorTool tool) {
    QAction* action = toolAction(f.window(), tool);
    QVERIFY(action != nullptr);
    action->trigger();
}

bool containsPiece(const std::vector<rme::PieceId>& ids, rme::PieceId id) {
    return std::find(ids.begin(), ids.end(), id) != ids.end();
}

void dragBox(rme::renderer::ViewportWidget* vp, const QPointF& start, const QPointF& end,
             Qt::KeyboardModifiers mods = Qt::NoModifier) {
    sendMousePress(vp, start, mods);
    const QPointF mid((start.x() + end.x()) * 0.5, (start.y() + end.y()) * 0.5);
    sendMouseMove(vp, mid, mods);
    sendMouseMove(vp, end, mods);
    sendMouseRelease(vp, end, mods);
}

rme::PieceId treeCurrentPieceId(QTreeWidget* tree) {
    if (!tree || !tree->currentItem()) return rme::kInvalidPiece;
    return static_cast<rme::PieceId>(tree->currentItem()->data(0, Qt::UserRole).toUInt());
}

std::vector<rme::PieceId> treeSelectedPieceIds(QTreeWidget* tree) {
    std::vector<rme::PieceId> ids;
    if (!tree) return ids;
    for (QTreeWidgetItemIterator it(tree); *it; ++it) {
        if ((*it)->isSelected()) {
            const rme::PieceId id = static_cast<rme::PieceId>((*it)->data(0, Qt::UserRole).toUInt());
            if (id != rme::kInvalidPiece) ids.push_back(id);
        }
    }
    return ids;
}

bool boxDragPoints(rme::renderer::ViewportWidget* vp, QPointF* start, QPointF* end) {
    const rme::renderer::ScreenPoint a = vp->projectToScreen(rme::Vec3(-2.5f, 2.5f, 1.0f));
    const rme::renderer::ScreenPoint b = vp->projectToScreen(rme::Vec3(2.5f, -2.5f, 1.0f));
    if (!a.visible || !b.visible) return false;
    *start = QPointF(static_cast<qreal>(a.x), static_cast<qreal>(a.y));
    *end = QPointF(static_cast<qreal>(b.x), static_cast<qreal>(b.y));
    return true;
}

} // namespace

void SelectionPivotTest::boxSelectVisibleOnlyVersusXRay() {
    BoxModelIds ids;
    GuiFixture f(makeBoxSelectModel(&ids));
    QVERIFY(ids.front != rme::kInvalidPiece);
    QVERIFY(ids.back != rme::kInvalidPiece);
    QVERIFY(ids.leftSide != rme::kInvalidPiece);
    QVERIFY(ids.rightSide != rme::kInvalidPiece);

    triggerTool(f, rme::EditorTool::BoxSelect);
    QCOMPARE(static_cast<int>(f.context()->activeTool()), static_cast<int>(rme::EditorTool::BoxSelect));
    QCOMPARE(static_cast<int>(f.viewport()->tool()), static_cast<int>(rme::EditorTool::BoxSelect));
    QVERIFY(toolAction(f.window(), rme::EditorTool::BoxSelect)->isChecked());
    QVERIFY(f.statusLabel()->text().contains(QStringLiteral("Box Select")));
    QCOMPARE(checkedToolCount(f.window()), 1);
    QVERIFY(!f.viewport()->viewportOptions().xraySelection);
    QAction* visibleOnly = f.action("rmeSelectionVisibleOnly");
    QAction* xray = f.action("rmeSelectionXRay");
    QVERIFY(visibleOnly && xray);
    QVERIFY(visibleOnly->isChecked());
    QVERIFY(!xray->isChecked());

    QPointF start;
    QPointF end;
    QVERIFY(boxDragPoints(f.viewport(), &start, &end));

    // Visible Only: back is fully occluded by front -> only front is selected.
    f.context()->clearSelection();
    dragBox(f.viewport(), start, end);
    const std::vector<rme::PieceId> visibleSelection = f.context()->selection();
    QVERIFY2(visibleSelection.size() == 1 && visibleSelection.front() == ids.front,
             "Visible Only box select must select only the front piece");
    QVERIFY(!containsPiece(visibleSelection, ids.back));
    QVERIFY(!containsPiece(visibleSelection, ids.leftSide));
    QVERIFY(!containsPiece(visibleSelection, ids.rightSide));
    QCOMPARE(f.context()->activePiece(), ids.front);
    QCOMPARE(static_cast<int>(f.context()->activeTool()), static_cast<int>(rme::EditorTool::BoxSelect));

    // Switch to X-Ray via action; UI sync and selection includes back piece too.
    xray->trigger();
    QVERIFY(f.viewport()->viewportOptions().xraySelection);
    QVERIFY(xray->isChecked());
    QVERIFY(!visibleOnly->isChecked());
    f.context()->clearSelection();
    dragBox(f.viewport(), start, end);
    const std::vector<rme::PieceId> xraySelection = f.context()->selection();
    QVERIFY2(xraySelection.size() == 2, "X-Ray box select must select front and back pieces");
    QVERIFY(containsPiece(xraySelection, ids.front));
    QVERIFY(containsPiece(xraySelection, ids.back));
    QVERIFY(!containsPiece(xraySelection, ids.leftSide));
    QVERIFY(!containsPiece(xraySelection, ids.rightSide));
    QCOMPARE(checkedToolCount(f.window()), 1);
}

void SelectionPivotTest::boxSelectShiftAddAndCtrlExclude() {
    BoxModelIds ids;
    GuiFixture f(makeBoxSelectModel(&ids));
    triggerTool(f, rme::EditorTool::BoxSelect);
    QPointF start;
    QPointF end;
    QVERIFY(boxDragPoints(f.viewport(), &start, &end));

    // Ensure Visible Only mode.
    QAction* visibleOnly = f.action("rmeSelectionVisibleOnly");
    QVERIFY(visibleOnly != nullptr);
    if (!visibleOnly->isChecked()) visibleOnly->trigger();
    QVERIFY(!f.viewport()->viewportOptions().xraySelection);

    // Shift: add visible front to existing left_side selection.
    f.context()->setSelection({ids.leftSide}, ids.leftSide);
    dragBox(f.viewport(), start, end, Qt::ShiftModifier);
    const std::vector<rme::PieceId> added = f.context()->selection();
    QVERIFY2(added.size() == 2, "Shift box select must add to existing selection");
    QVERIFY(containsPiece(added, ids.leftSide));
    QVERIFY(containsPiece(added, ids.front));
    QVERIFY(!containsPiece(added, ids.back));

    // Ctrl: subtract front from existing selection.
    f.context()->setSelection({ids.leftSide, ids.front}, ids.front);
    dragBox(f.viewport(), start, end, Qt::ControlModifier);
    const std::vector<rme::PieceId> subtracted = f.context()->selection();
    QVERIFY2(subtracted.size() == 1 && subtracted.front() == ids.leftSide,
             "Ctrl box select must remove hit pieces from selection");
    QVERIFY(!containsPiece(subtracted, ids.front));
    QCOMPARE(static_cast<int>(f.context()->activeTool()), static_cast<int>(rme::EditorTool::BoxSelect));
}

void SelectionPivotTest::boxSelectEscapeCancels() {
    BoxModelIds ids;
    GuiFixture f(makeBoxSelectModel(&ids));
    triggerTool(f, rme::EditorTool::BoxSelect);
    QPointF start;
    QPointF end;
    QVERIFY(boxDragPoints(f.viewport(), &start, &end));

    f.context()->setSelection({ids.leftSide}, ids.leftSide);
    const rme::Model before = f.context()->document().model();
    const std::vector<rme::PieceId> selectionBefore = f.context()->selection();
    sendMousePress(f.viewport(), start);
    sendMouseMove(f.viewport(), QPointF((start.x() + end.x()) * 0.5, (start.y() + end.y()) * 0.5));
    QVERIFY(f.viewport()->isDragging());

    QAction* escape = f.action("rmeActionEscape");
    QVERIFY(escape != nullptr);
    escape->trigger();
    QVERIFY(!f.viewport()->isDragging());
    QVERIFY2(f.context()->selection() == selectionBefore,
             "Escape during box drag must not change selection");
    QCOMPARE(static_cast<int>(f.context()->activeTool()), static_cast<int>(rme::EditorTool::BoxSelect));
    QVERIFY(toolAction(f.window(), rme::EditorTool::BoxSelect)->isChecked());
    QCOMPARE(checkedToolCount(f.window()), 1);
    QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 0);
    QVERIFY(modelsEquivalent(f.context()->document().model(), before));

    // Late release after cancellation must not apply the rectangle.
    sendMouseRelease(f.viewport(), end);
    QVERIFY2(f.context()->selection() == selectionBefore, "late release applied canceled box");
    QCOMPARE(static_cast<int>(f.context()->activeTool()), static_cast<int>(rme::EditorTool::BoxSelect));
    QVERIFY(!f.viewport()->isDragging());

    // Direct viewport Escape key path must behave the same during box drag.
    sendMousePress(f.viewport(), start);
    sendMouseMove(f.viewport(), end);
    QVERIFY(f.viewport()->isDragging());
    sendKeyPress(f.viewport(), Qt::Key_Escape);
    QVERIFY(!f.viewport()->isDragging());
    QVERIFY2(f.context()->selection() == selectionBefore,
             "viewport Escape during box drag changed selection");
    QCOMPARE(static_cast<int>(f.context()->activeTool()), static_cast<int>(rme::EditorTool::BoxSelect));
    sendMouseRelease(f.viewport(), end);
    QVERIFY2(f.context()->selection() == selectionBefore, "release after viewport Esc applied box");
}

void SelectionPivotTest::selectToolDragFromEmptyStartsBoxSelection() {
    BoxModelIds ids;
    GuiFixture f(makeBoxSelectModel(&ids));
    triggerTool(f, rme::EditorTool::Select);
    QAction* visibleOnly = f.action("rmeSelectionVisibleOnly");
    QVERIFY(visibleOnly != nullptr);
    if (!visibleOnly->isChecked()) visibleOnly->trigger();
    QVERIFY(!f.viewport()->viewportOptions().xraySelection);

    QPointF start;
    QPointF end;
    QVERIFY(boxDragPoints(f.viewport(), &start, &end));
    f.context()->clearSelection();
    dragBox(f.viewport(), start, end);

    const std::vector<rme::PieceId> selection = f.context()->selection();
    QVERIFY2(selection.size() == 1 && selection.front() == ids.front,
             "Select tool drag from empty space must box-select the visible front piece");
    QCOMPARE(f.context()->activePiece(), ids.front);
    QCOMPARE(static_cast<int>(f.context()->activeTool()), static_cast<int>(rme::EditorTool::Select));
    QVERIFY(toolAction(f.window(), rme::EditorTool::Select)->isChecked());
    QCOMPARE(checkedToolCount(f.window()), 1);
    QVERIFY(f.statusLabel()->text().contains(QStringLiteral("Select")));
    QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 0);
}

void SelectionPivotTest::pivotMarkerClickSelectsPieceAndSyncsTree() {
    MainModelIds ids;
    GuiFixture f(makeMainModel(&ids));
    QVERIFY(ids.turret != rme::kInvalidPiece);
    QVERIFY(ids.optic != rme::kInvalidPiece);

    QAction* showAll = f.action("rmePivotDisplayAll");
    QVERIFY(showAll != nullptr);
    showAll->trigger();
    QVERIFY(f.viewport()->viewportOptions().pivotDisplayMode == rme::renderer::PivotDisplayMode::All);
    QVERIFY(showAll->isChecked());

    triggerTool(f, rme::EditorTool::Select);
    f.context()->setSelection({ids.turret}, ids.turret);
    QCoreApplication::processEvents();
    QVERIFY(f.sceneTree() != nullptr);
    QCOMPARE(treeCurrentPieceId(f.sceneTree()), ids.turret);

    const rme::Vec3 opticPivot = rme::worldPivot(f.context()->document().model(), ids.optic);
    const rme::renderer::ScreenPoint sp = f.viewport()->projectToScreen(opticPivot);
    QVERIFY(sp.visible);
    const QPointF nearMarker(static_cast<qreal>(sp.x) + 2.0, static_cast<qreal>(sp.y) + 1.0);

    // Hover over the non-active pivot marker highlights it (pointing hand cursor).
    sendMouseMove(f.viewport(), nearMarker);
    QCOMPARE(f.viewport()->cursor().shape(), Qt::PointingHandCursor);

    // Click near pivot selects that piece instead of the active one.
    sendMousePress(f.viewport(), nearMarker);
    sendMouseRelease(f.viewport(), nearMarker);
    const std::vector<rme::PieceId> selection = f.context()->selection();
    QVERIFY2(selection.size() == 1 && selection.front() == ids.optic,
             "clicking non-active pivot marker must select its piece");
    QCOMPARE(f.context()->activePiece(), ids.optic);
    QCOMPARE(f.viewport()->selectedPieces(), selection);

    // SceneTree selection/current item must follow the context selection.
    QCOMPARE(treeCurrentPieceId(f.sceneTree()), ids.optic);
    const std::vector<rme::PieceId> treeSel = treeSelectedPieceIds(f.sceneTree());
    QVERIFY2(treeSel.size() == 1 && treeSel.front() == ids.optic,
             "SceneTree selection must match context after marker click");
    QCOMPARE(static_cast<int>(f.context()->activeTool()), static_cast<int>(rme::EditorTool::Select));
    QCOMPARE(checkedToolCount(f.window()), 1);
}

void SelectionPivotTest::pivotPresetActions() {
    PresetModelIds ids;
    GuiFixture f(makePresetModel(&ids));
    QVERIFY(ids.hull != rme::kInvalidPiece);
    QVERIFY(ids.hullChild != rme::kInvalidPiece);
    f.context()->setSelection({ids.hull}, ids.hull);

    struct ActionDef {
        const char* objectName;
        rme::Vec3 expected;
    };
    const rme::Model& initial = f.context()->document().model();
    const rme::Vec3 geomCenter = rme::pieceGeometryCenterWorld(initial, ids.hull);
    const rme::Vec3 boundsCenter = rme::pieceBoundsCenterWorld(initial, ids.hull);
    const rme::Vec3 worldOrigin(0.0f);
    const rme::Vec3 parentOrigin = rme::pieceParentOriginWorld(initial, ids.hull);
    QVERIFY(!vecNear(geomCenter, boundsCenter, 1e-3f));
    QVERIFY(!vecNear(parentOrigin, worldOrigin, 1e-3f));

    const std::vector<rme::Vec3> geom0 = worldVertices(initial, ids.hull);
    const std::vector<rme::Vec3> childGeom0 = worldVertices(initial, ids.hullChild);
    const rme::Vec3 childPivot0 = rme::worldPivot(initial, ids.hullChild);

    const ActionDef defs[] = {
        {"rmePivotGeometryCenter", geomCenter},
        {"rmePivotBoundsCenter", boundsCenter},
        {"rmePivotWorldOrigin", worldOrigin},
        {"rmePivotParentOrigin", parentOrigin},
    };
    int expectedUndo = 0;
    for (const ActionDef& def : defs) {
        QAction* action = f.action(def.objectName);
        QVERIFY2(action != nullptr, def.objectName);
        QVERIFY2(action->isEnabled(), def.objectName);
        action->trigger();
        ++expectedUndo;
        QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), expectedUndo);
        const rme::Model& model = f.context()->document().model();
        const rme::Vec3 actual = rme::worldPivot(model, ids.hull);
        QVERIFY2(vecNear(actual, def.expected, 2e-3f),
                 qPrintable(QStringLiteral("%1 pivot %2 expected %3")
                                .arg(QString::fromLatin1(def.objectName), formatVec(actual),
                                     formatVec(def.expected))));
        QVERIFY2(positionsNear(worldVertices(model, ids.hull), geom0, 2e-3f),
                 qPrintable(QStringLiteral("%1 moved hull geometry").arg(QString::fromLatin1(def.objectName))));
        QVERIFY2(positionsNear(worldVertices(model, ids.hullChild), childGeom0, 2e-3f),
                 qPrintable(QStringLiteral("%1 moved child geometry").arg(QString::fromLatin1(def.objectName))));
        QVERIFY2(vecNear(rme::worldPivot(model, ids.hullChild), childPivot0, 2e-3f),
                 qPrintable(QStringLiteral("%1 moved child pivot").arg(QString::fromLatin1(def.objectName))));
    }
}

void SelectionPivotTest::pivotResetCopyPasteAndSelectedVertex() {
    // Reset Pivot restores the original pivot while preserving geometry/children.
    {
        PresetModelIds ids;
        GuiFixture f(makePresetModel(&ids));
        f.context()->setSelection({ids.hull}, ids.hull);
        const rme::Model initial = f.context()->document().model();
        const rme::Vec3 initialPivot = rme::worldPivot(initial, ids.hull);
        const std::vector<rme::Vec3> geom0 = worldVertices(initial, ids.hull);
        const std::vector<rme::Vec3> childGeom0 = worldVertices(initial, ids.hullChild);

        QAction* geomCenter = f.action("rmePivotGeometryCenter");
        QAction* reset = f.action("rmeResetPivot");
        QVERIFY(geomCenter && reset);
        QVERIFY(reset->isEnabled());
        geomCenter->trigger();
        QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 1);
        QVERIFY(!vecNear(rme::worldPivot(f.context()->document().model(), ids.hull), initialPivot, 1e-2f));

        reset->trigger();
        QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 2);
        const rme::Model& model = f.context()->document().model();
        QVERIFY2(vecNear(rme::worldPivot(model, ids.hull), initialPivot, 2e-3f),
                 "Reset Pivot did not restore original pivot");
        QVERIFY(positionsNear(worldVertices(model, ids.hull), geom0, 2e-3f));
        QVERIFY(positionsNear(worldVertices(model, ids.hullChild), childGeom0, 2e-3f));
    }

    // Copy / Paste pivot to one and multiple selected pieces.
    {
        PresetModelIds ids;
        GuiFixture f(makePresetModel(&ids));
        f.context()->setSelection({ids.hull}, ids.hull);
        QAction* copy = f.action("rmeCopyPivot");
        QAction* paste = f.action("rmePastePivot");
        QVERIFY(copy && paste);
        QVERIFY(copy->isEnabled());
        const rme::Vec3 hullPivot = rme::worldPivot(f.context()->document().model(), ids.hull);
        copy->trigger();
        QVERIFY(f.context()->hasClipboardPivot());
        QVERIFY(vecNear(f.context()->clipboardPivot(), hullPivot, 2e-3f));
        QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 0);
        QVERIFY(paste->isEnabled());

        f.context()->setSelection({ids.satellite}, ids.satellite);
        QVERIFY(paste->isEnabled());
        const rme::Model beforePaste = f.context()->document().model();
        const std::vector<rme::Vec3> satGeom0 = worldVertices(beforePaste, ids.satellite);
        const std::vector<rme::Vec3> satChildGeom0 = worldVertices(beforePaste, ids.satelliteChild);
        const rme::Vec3 satChildPivot0 = rme::worldPivot(beforePaste, ids.satelliteChild);
        paste->trigger();
        QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 1);
        const rme::Model& pasted = f.context()->document().model();
        QVERIFY2(vecNear(rme::worldPivot(pasted, ids.satellite), hullPivot, 2e-3f),
                 "Paste Pivot did not apply clipboard pivot");
        QVERIFY(positionsNear(worldVertices(pasted, ids.satellite), satGeom0, 2e-3f));
        QVERIFY(positionsNear(worldVertices(pasted, ids.satelliteChild), satChildGeom0, 2e-3f));
        QVERIFY(vecNear(rme::worldPivot(pasted, ids.satelliteChild), satChildPivot0, 2e-3f));

        // Multi-selection: reset paste target to world origin first, then paste to both.
        QAction* worldOrigin = f.action("rmePivotWorldOrigin");
        QVERIFY(worldOrigin != nullptr);
        worldOrigin->trigger();
        QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 2);
        QVERIFY(vecNear(rme::worldPivot(f.context()->document().model(), ids.satellite), rme::Vec3(0.0f),
                        2e-3f));
        f.context()->setSelection({ids.hull, ids.satellite}, ids.satellite);
        const rme::Model beforeMultiPaste = f.context()->document().model();
        const std::vector<rme::Vec3> hullGeomMulti0 = worldVertices(beforeMultiPaste, ids.hull);
        const std::vector<rme::Vec3> hullChildGeomMulti0 = worldVertices(beforeMultiPaste, ids.hullChild);
        const std::vector<rme::Vec3> satGeomMulti0 = worldVertices(beforeMultiPaste, ids.satellite);
        const std::vector<rme::Vec3> satChildGeomMulti0 =
            worldVertices(beforeMultiPaste, ids.satelliteChild);
        paste->trigger();
        QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 3);
        const rme::Model& multi = f.context()->document().model();
        QVERIFY(vecNear(rme::worldPivot(multi, ids.hull), hullPivot, 2e-3f));
        QVERIFY(vecNear(rme::worldPivot(multi, ids.satellite), hullPivot, 2e-3f));
        QVERIFY(positionsNear(worldVertices(multi, ids.hull), hullGeomMulti0, 2e-3f));
        QVERIFY(positionsNear(worldVertices(multi, ids.hullChild), hullChildGeomMulti0, 2e-3f));
        QVERIFY(positionsNear(worldVertices(multi, ids.satellite), satGeomMulti0, 2e-3f));
        QVERIFY(positionsNear(worldVertices(multi, ids.satelliteChild), satChildGeomMulti0, 2e-3f));
    }

    // Multi-selection preset moves each selected pivot to its own preset target.
    {
        PresetModelIds ids;
        GuiFixture f(makePresetModel(&ids));
        f.context()->setSelection({ids.hull, ids.satellite}, ids.satellite);
        QAction* action = f.action("rmePivotGeometryCenter");
        QVERIFY(action && action->isEnabled());
        const rme::Model before = f.context()->document().model();
        const rme::Vec3 targetHull = rme::pieceGeometryCenterWorld(before, ids.hull);
        const rme::Vec3 targetSat = rme::pieceGeometryCenterWorld(before, ids.satellite);
        const std::vector<rme::Vec3> hullGeom0 = worldVertices(before, ids.hull);
        const std::vector<rme::Vec3> hullChildGeom0 = worldVertices(before, ids.hullChild);
        const std::vector<rme::Vec3> satGeom0 = worldVertices(before, ids.satellite);
        const std::vector<rme::Vec3> satChildGeom0 = worldVertices(before, ids.satelliteChild);
        action->trigger();
        QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 1);
        const rme::Model& model = f.context()->document().model();
        QVERIFY(vecNear(rme::worldPivot(model, ids.hull), targetHull, 2e-3f));
        QVERIFY(vecNear(rme::worldPivot(model, ids.satellite), targetSat, 2e-3f));
        QVERIFY(positionsNear(worldVertices(model, ids.hull), hullGeom0, 2e-3f));
        QVERIFY(positionsNear(worldVertices(model, ids.hullChild), hullChildGeom0, 2e-3f));
        QVERIFY(positionsNear(worldVertices(model, ids.satellite), satGeom0, 2e-3f));
        QVERIFY(positionsNear(worldVertices(model, ids.satelliteChild), satChildGeom0, 2e-3f));
    }

    // Set Pivot to Selected Vertex via Ctrl+Click in Edit Pivot.
    {
        MainModelIds ids;
        GuiFixture f(makeMainModel(&ids));
        QVERIFY(ids.turret != rme::kInvalidPiece);
        QVERIFY(ids.barrel != rme::kInvalidPiece);
        f.context()->setSelection({ids.turret}, ids.turret);
        triggerTool(f, rme::EditorTool::EditPivot);

        const rme::Model before = f.context()->document().model();
        const rme::Piece* turret = before.findPiece(ids.turret);
        QVERIFY(turret != nullptr);
        QVERIFY(turret->mesh.vertices.size() >= 3);
        const uint32_t vertexIndex = 2;
        const rme::Vec3 localVertex = turret->mesh.vertices[vertexIndex].position;
        const rme::Vec3 worldVertex =
            rme::Vec3(rme::worldMatrix(before, ids.turret) * rme::Vec4(localVertex, 1.0f));
        const rme::renderer::ScreenPoint sp = f.viewport()->projectToScreen(worldVertex);
        QVERIFY(sp.visible);
        const QPointF vertexScreen(static_cast<qreal>(sp.x), static_cast<qreal>(sp.y));

        const std::vector<rme::Vec3> turretGeom0 = worldVertices(before, ids.turret);
        const std::vector<rme::Vec3> barrelGeom0 = worldVertices(before, ids.barrel);
        const rme::Vec3 barrelPivot0 = rme::worldPivot(before, ids.barrel);
        const rme::Vec3 oldPivot = rme::worldPivot(before, ids.turret);

        sendMousePress(f.viewport(), vertexScreen, Qt::ControlModifier);
        sendMouseRelease(f.viewport(), vertexScreen, Qt::ControlModifier);
        const auto& selectedVertex = f.context()->selectedVertex();
        QVERIFY2(selectedVertex.has_value(), "Ctrl+Click in Edit Pivot did not pick a vertex");
        QCOMPARE(selectedVertex->piece, ids.turret);
        QCOMPARE(selectedVertex->vertexIndex, vertexIndex);

        QAction* action = f.action("rmePivotSelectedVertex");
        QVERIFY(action != nullptr);
        QVERIFY2(action->isEnabled(), "Set Pivot to Selected Vertex action must be enabled");
        action->trigger();
        QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 1);
        const rme::Model& after = f.context()->document().model();
        const rme::Vec3 newPivot = rme::worldPivot(after, ids.turret);
        QVERIFY2(vecNear(newPivot, worldVertex, 2e-3f),
                 qPrintable(QStringLiteral("selected-vertex pivot %1 expected %2")
                                .arg(formatVec(newPivot), formatVec(worldVertex))));
        QVERIFY(!vecNear(newPivot, oldPivot, 1e-2f));
        QVERIFY(positionsNear(worldVertices(after, ids.turret), turretGeom0, 2e-3f));
        QVERIFY(positionsNear(worldVertices(after, ids.barrel), barrelGeom0, 2e-3f));
        QVERIFY(vecNear(rme::worldPivot(after, ids.barrel), barrelPivot0, 2e-3f));
    }
}
