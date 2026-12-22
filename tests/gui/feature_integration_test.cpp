#include "gui_tests.h"

#include "gui_test_support.h"

#include "app/EditorSettings.h"
#include "app/SettingsDialog.h"
#include "core/Geometry.h"
#include "core/Model.h"
#include "core/Primitives.h"
#include "core/Transform.h"
#include "renderer/Camera.h"
#include "renderer/GizmoInteraction.h"
#include "renderer/OrientationGizmo.h"
#include "renderer/SelectionInteraction.h"
#include "scene/SceneOps.h"
#include "scene/TransformOps.h"

#include <QAction>
#include <QApplication>
#include <QByteArray>
#include <QCheckBox>
#include <QCoreApplication>
#include <QDoubleSpinBox>
#include <QKeySequence>
#include <QLabel>
#include <QMenu>
#include <QPointF>
#include <QPushButton>
#include <QSpinBox>
#include <QTest>
#include <QToolButton>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QTreeWidgetItemIterator>
#include <QWidget>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

using namespace gui_test;

namespace {

bool containsPiece(const std::vector<rme::PieceId>& ids, rme::PieceId id) {
    return std::find(ids.begin(), ids.end(), id) != ids.end();
}

double pixelDistance(const QPointF& a, const QPointF& b) {
    return std::hypot(a.x() - b.x(), a.y() - b.y());
}

bool projectPoint(rme::renderer::ViewportWidget* viewport, const rme::Vec3& world, QPointF* out,
                  bool requireInside = true) {
    if (!viewport || !out) return false;
    const rme::renderer::ScreenPoint sp = viewport->projectToScreen(world);
    if (!sp.visible || !std::isfinite(sp.x) || !std::isfinite(sp.y)) return false;
    if (requireInside) {
        if (sp.x < 0.0f || sp.y < 0.0f || sp.x > static_cast<float>(viewport->width()) ||
            sp.y > static_cast<float>(viewport->height())) {
            return false;
        }
    }
    *out = QPointF(static_cast<qreal>(sp.x), static_cast<qreal>(sp.y));
    return true;
}

QPointF projectOrFail(rme::renderer::ViewportWidget* viewport, const rme::Vec3& world) {
    QPointF point;
    const bool ok = projectPoint(viewport, world, &point, false);
    const QByteArray message =
        QStringLiteral("point not visible: %1").arg(formatVec(world)).toUtf8();
    if (!QTest::qVerify(ok, "projectPoint", message.constData(), __FILE__, __LINE__)) {
        return QPointF();
    }
    return point;
}

void triggerTool(GuiFixture& fixture, rme::EditorTool tool) {
    QAction* action = toolAction(fixture.window(), tool);
    QVERIFY(action != nullptr);
    action->trigger();
    QCoreApplication::processEvents();
}

void clickPoint(rme::renderer::ViewportWidget* viewport, const QPointF& point,
                Qt::KeyboardModifiers mods = Qt::NoModifier) {
    sendMousePress(viewport, point, mods);
    sendMouseRelease(viewport, point, mods);
    QCoreApplication::processEvents();
}

void dragBox(rme::renderer::ViewportWidget* viewport, const QPointF& start, const QPointF& end,
             Qt::KeyboardModifiers mods = Qt::NoModifier) {
    sendMousePress(viewport, start, mods);
    const QPointF mid((start.x() + end.x()) * 0.5, (start.y() + end.y()) * 0.5);
    sendMouseMove(viewport, mid, mods);
    sendMouseMove(viewport, end, mods);
    sendMouseRelease(viewport, end, mods);
    QCoreApplication::processEvents();
}

bool dragXAxisWithModifiers(GuiFixture& fixture, const rme::Vec3& pivot,
                            Qt::KeyboardModifiers mods) {
    rme::renderer::ViewportWidget* viewport = fixture.viewport();
    const AxisHandleGeometry handle = xAxisHandleGeometry(viewport, pivot);
    if (!handle.valid) return false;
    sendMousePress(viewport, handle.pressPoint, mods);
    if (!viewport->isDragging()) return false;
    sendMouseMove(viewport, handle.dragPoint, mods);
    if (!viewport->isDragging()) return false;
    sendMouseRelease(viewport, handle.dragPoint, mods);
    QCoreApplication::processEvents();
    return !viewport->isDragging();
}

bool isApproxMultiple(float value, float step, float tolerance) {
    if (!(step > 0.0f) || !std::isfinite(value)) return false;
    const double quotient = static_cast<double>(value) / static_cast<double>(step);
    return std::fabs(quotient - std::round(quotient)) <= static_cast<double>(tolerance);
}

QTreeWidgetItem* findTreeItem(QTreeWidget* tree, rme::PieceId id) {
    if (!tree) return nullptr;
    for (QTreeWidgetItemIterator it(tree); *it; ++it) {
        QTreeWidgetItem* item = *it;
        if (static_cast<rme::PieceId>(item->data(0, Qt::UserRole).toUInt()) == id) return item;
    }
    return nullptr;
}

QAction* findActionByShortcut(QObject* root, const QKeySequence& sequence) {
    if (!root) return nullptr;
    const QList<QAction*> actions = root->findChildren<QAction*>();
    for (QAction* action : actions) {
        if (action->shortcuts().contains(sequence)) return action;
    }
    return nullptr;
}

struct SettingsRestoreGuard {
    rme::ui::EditorSettingsData original;
    ~SettingsRestoreGuard() { rme::ui::saveEditorSettings(original); }
};

struct PrimitiveActionDef {
    const char* actionName;
    const char* typeName;
    bool empty;
};

} // namespace

void FeatureIntegrationTest::addMenuCreatesAllPrimitives() {
    GuiFixture f(makeMainModel());
    QVERIFY(f.window()->findChild<QMenu*>(QStringLiteral("rmeAddMenu")) != nullptr);
    QVERIFY(f.window()->findChild<QToolButton*>(QStringLiteral("rmeAddToolButton")) != nullptr);

    const PrimitiveActionDef defs[] = {
        {"rmeAddCube", "cube", false},     {"rmeAddSphere", "sphere", false},
        {"rmeAddCylinder", "cylinder", false}, {"rmeAddCone", "cone", false},
        {"rmeAddPlane", "plane", false},   {"rmeAddCapsule", "capsule", false},
        {"rmeAddTorus", "torus", false},   {"rmeAddEmpty", "empty", true},
    };

    for (const PrimitiveActionDef& def : defs) {
        f.context()->clearSelection();
        f.context()->document().load(rme::Model::makeDefault("primitive_add_test"));
        QCoreApplication::processEvents();

        QAction* action = f.action(def.actionName);
        QVERIFY2(action != nullptr, def.actionName);
        const size_t beforeCount = f.context()->document().model().pieces.size();
        action->trigger();
        QCoreApplication::processEvents();

        const rme::Model& model = f.context()->document().model();
        QVERIFY(model.pieces.size() == beforeCount + 1);
        const std::vector<rme::PieceId> selection = f.context()->selection();
        QVERIFY2(selection.size() == 1, def.actionName);
        const rme::PieceId newId = selection.front();
        QCOMPARE(f.context()->activePiece(), newId);

        const rme::Piece* piece = model.findPiece(newId);
        QVERIFY2(piece != nullptr, def.actionName);
        QVERIFY2(piece->primitiveType == std::string(def.typeName), def.actionName);
        QVERIFY(piece->parent == rme::kRootPieceId);
        QVERIFY(!model.materials.empty());
        QVERIFY(piece->material >= 0);
        QVERIFY(piece->material < static_cast<int>(model.materials.size()));
        QVERIFY(rme::isFinite(piece->restOriginLocal));
        QVERIFY(vecNear(piece->restOriginLocal, rme::Vec3(0.0f), 1e-6f));
        QVERIFY(vecNear(piece->transform.position, rme::Vec3(0.0f), 1e-6f));

        if (def.empty) {
            QVERIFY(piece->marker);
            QVERIFY(piece->mesh.empty());
            QVERIFY(piece->mesh.vertices.empty());
            QVERIFY(piece->mesh.indices.empty());
        } else {
            QVERIFY(!piece->marker);
            QVERIFY(!piece->mesh.empty());
            QVERIFY(!piece->mesh.vertices.empty());
            QVERIFY(!piece->mesh.indices.empty());
            QVERIFY(piece->mesh.indices.size() % 3u == 0u);
            for (uint32_t index : piece->mesh.indices) {
                QVERIFY(index < piece->mesh.vertices.size());
            }
        }

        // Transform changes through the EditorContext commit pipeline.
        const bool transformOk = f.context()->commit(QStringLiteral("Transform primitive"), [&](rme::Model& m) {
            if (!rme::setPiecePosition(m, newId, rme::Vec3(1.5f, -2.0f, 0.75f))) return false;
            if (!rme::setPieceRotationEuler(m, newId, rme::Vec3(10.0f, 20.0f, 30.0f))) return false;
            if (!rme::setPieceScale(m, newId, rme::Vec3(2.0f, 1.5f, 0.5f))) return false;
            return true;
        });
        QVERIFY(transformOk);
        const rme::Piece* changed = f.context()->document().model().findPiece(newId);
        QVERIFY(changed != nullptr);
        QVERIFY(vecNear(changed->transform.position, rme::Vec3(1.5f, -2.0f, 0.75f), 1e-5f));
        const rme::Quat expectedRotation = rme::fromEulerDegrees(rme::Vec3(10.0f, 20.0f, 30.0f));
        const rme::Quat actualRotation = glm::normalize(changed->transform.rotation);
        QVERIFY(std::fabs(std::fabs(glm::dot(actualRotation, glm::normalize(expectedRotation))) - 1.0f) <
                1e-4f);
        QVERIFY(vecNear(changed->transform.scale, rme::Vec3(2.0f, 1.5f, 0.5f), 1e-5f));
        QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 2);

        // Undo transform, then undo the add itself; redo restores the piece.
        QVERIFY(f.context()->undo());
        QCoreApplication::processEvents();
        const rme::Piece* restoredTransform = f.context()->document().model().findPiece(newId);
        QVERIFY(restoredTransform != nullptr);
        QVERIFY(vecNear(restoredTransform->transform.position, rme::Vec3(0.0f), 1e-5f));
        QVERIFY(vecNear(restoredTransform->transform.scale, rme::Vec3(1.0f), 1e-5f));

        QVERIFY(f.context()->undo());
        QCoreApplication::processEvents();
        QVERIFY(f.context()->document().model().pieces.size() == beforeCount);
        QVERIFY(f.context()->document().model().findPiece(newId) == nullptr);

        QVERIFY(f.context()->redo());
        QCoreApplication::processEvents();
        QVERIFY(f.context()->document().model().pieces.size() == beforeCount + 1);
        QVERIFY(f.context()->document().model().findPiece(newId) != nullptr);
        QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 1);
    }

    // Helper option toggle.
    f.context()->clearSelection();
    f.context()->document().load(rme::Model::makeDefault("helper_test"));
    QCoreApplication::processEvents();
    QAction* helperAction = f.action("rmeAddAsHelper");
    QVERIFY(helperAction != nullptr);
    QVERIFY(helperAction->isCheckable());
    QVERIFY(!helperAction->isChecked());

    helperAction->trigger();
    QCoreApplication::processEvents();
    QVERIFY(helperAction->isChecked());
    f.triggerAction("rmeAddCube");
    QCoreApplication::processEvents();
    rme::PieceId helperPieceId = f.context()->activePiece();
    const rme::Piece* helperPiece = f.context()->document().model().findPiece(helperPieceId);
    QVERIFY(helperPiece != nullptr);
    QVERIFY(helperPiece->excludedFromExport);
    QVERIFY(!helperPiece->mesh.empty());

    helperAction->trigger();
    QCoreApplication::processEvents();
    QVERIFY(!helperAction->isChecked());
    f.triggerAction("rmeAddCube");
    QCoreApplication::processEvents();
    const rme::PieceId normalPieceId = f.context()->activePiece();
    const rme::Piece* normalPiece = f.context()->document().model().findPiece(normalPieceId);
    QVERIFY(normalPiece != nullptr);
    QVERIFY(!normalPiece->excludedFromExport);
    QVERIFY(normalPieceId != helperPieceId);
    QCOMPARE(normalPiece->parent, rme::kRootPieceId);
    const rme::Piece* helperPieceAgain = f.context()->document().model().findPiece(helperPieceId);
    QVERIFY(helperPieceAgain != nullptr);
    QCOMPARE(helperPieceAgain->parent, rme::kRootPieceId);

    // Adding while another piece is selected still creates an independent
    // sibling under the root piece (never a child of the active piece).
    MainModelIds ids;
    GuiFixture parentFixture(makeMainModel(&ids));
    QVERIFY(ids.turret != rme::kInvalidPiece);
    QVERIFY(ids.optic != rme::kInvalidPiece);
    parentFixture.context()->setSelection({ids.turret}, ids.turret);
    QCoreApplication::processEvents();
    parentFixture.triggerAction("rmeAddCube");
    QCoreApplication::processEvents();
    const rme::PieceId firstPrimitiveId = parentFixture.context()->activePiece();
    QVERIFY(firstPrimitiveId != rme::kInvalidPiece);
    QVERIFY(firstPrimitiveId != ids.turret);
    const rme::Model& firstModel = parentFixture.context()->document().model();
    const rme::Piece* firstPrimitive = firstModel.findPiece(firstPrimitiveId);
    QVERIFY(firstPrimitive != nullptr);
    QCOMPARE(firstPrimitive->parent, rme::kRootPieceId);
    QVERIFY(!firstPrimitive->isRoot());
    QVERIFY(containsPiece(firstModel.root().children, firstPrimitiveId));
    const rme::Piece* turretPiece = firstModel.findPiece(ids.turret);
    QVERIFY(turretPiece != nullptr);
    QVERIFY(!containsPiece(turretPiece->children, firstPrimitiveId));
    QVERIFY(vecNear(firstPrimitive->transform.position, rme::Vec3(0.0f), 1e-6f));
    QVERIFY(vecNear(firstPrimitive->restOriginLocal, rme::Vec3(0.0f), 1e-6f));

    // Independent from the previously selected piece: moving the primitive
    // does not move the turret.
    const rme::Vec3 turretPositionBefore = turretPiece->transform.position;
    const bool movePrimitiveOk = parentFixture.context()->commit(
        QStringLiteral("Move primitive"), [&](rme::Model& m) {
            return rme::setPiecePosition(m, firstPrimitiveId, rme::Vec3(1.0f, 2.0f, 3.0f));
        });
    QVERIFY(movePrimitiveOk);
    const rme::Model& movedModel = parentFixture.context()->document().model();
    const rme::Piece* movedTurret = movedModel.findPiece(ids.turret);
    QVERIFY(movedTurret != nullptr);
    QVERIFY(vecNear(movedTurret->transform.position, turretPositionBefore, 1e-6f));
    const rme::Piece* movedPrimitive = movedModel.findPiece(firstPrimitiveId);
    QVERIFY(movedPrimitive != nullptr);
    QCOMPARE(movedPrimitive->parent, rme::kRootPieceId);
    QVERIFY(vecNear(movedPrimitive->transform.position, rme::Vec3(1.0f, 2.0f, 3.0f), 1e-5f));

    // Add a second primitive while the first is active: it is also an
    // independent sibling under root.
    parentFixture.triggerAction("rmeAddSphere");
    QCoreApplication::processEvents();
    const rme::PieceId secondPrimitiveId = parentFixture.context()->activePiece();
    QVERIFY(secondPrimitiveId != rme::kInvalidPiece);
    QVERIFY(secondPrimitiveId != firstPrimitiveId);
    const rme::Model& siblingsModel = parentFixture.context()->document().model();
    const rme::Piece* secondPrimitive = siblingsModel.findPiece(secondPrimitiveId);
    QVERIFY(secondPrimitive != nullptr);
    QCOMPARE(secondPrimitive->parent, rme::kRootPieceId);
    QVERIFY(containsPiece(siblingsModel.root().children, firstPrimitiveId));
    QVERIFY(containsPiece(siblingsModel.root().children, secondPrimitiveId));
    QVERIFY(!containsPiece(siblingsModel.findPiece(ids.turret)->children, secondPrimitiveId));

    // Explicitly reparent one primitive under another via reparentPiece commit;
    // hierarchy and pivot/local transform must stay consistent.
    const bool positionSecondOk = parentFixture.context()->commit(
        QStringLiteral("Position second primitive"), [&](rme::Model& m) {
            return rme::setPiecePosition(m, secondPrimitiveId, rme::Vec3(2.0f, 3.0f, 4.0f));
        });
    QVERIFY(positionSecondOk);
    const rme::Model& beforeReparent = parentFixture.context()->document().model();
    const rme::Vec3 firstWorldPivot = rme::worldPivot(beforeReparent, firstPrimitiveId);
    const rme::Vec3 secondWorldPivot = rme::worldPivot(beforeReparent, secondPrimitiveId);
    QVERIFY(vecNear(firstWorldPivot, rme::Vec3(1.0f, 2.0f, 3.0f), 1e-5f));
    QVERIFY(vecNear(secondWorldPivot, rme::Vec3(2.0f, 3.0f, 4.0f), 1e-5f));
    const std::vector<rme::Vertex> firstMeshVertices =
        beforeReparent.findPiece(firstPrimitiveId)->mesh.vertices;
    const std::vector<uint32_t> firstMeshIndices =
        beforeReparent.findPiece(firstPrimitiveId)->mesh.indices;
    const rme::Vec3 firstRestOrigin =
        beforeReparent.findPiece(firstPrimitiveId)->restOriginLocal;

    const bool reparentOk = parentFixture.context()->commit(
        QStringLiteral("Reparent primitive"), [&](rme::Model& m) {
            return rme::reparentPiece(m, firstPrimitiveId, secondPrimitiveId, true);
        });
    QVERIFY(reparentOk);
    const rme::Model& reparentedModel = parentFixture.context()->document().model();
    const rme::Piece* reparented = reparentedModel.findPiece(firstPrimitiveId);
    QVERIFY(reparented != nullptr);
    QCOMPARE(reparented->parent, secondPrimitiveId);
    const rme::Piece* newParent = reparentedModel.findPiece(secondPrimitiveId);
    QVERIFY(newParent != nullptr);
    QVERIFY(containsPiece(newParent->children, firstPrimitiveId));
    QVERIFY(!containsPiece(reparentedModel.root().children, firstPrimitiveId));
    QVERIFY(containsPiece(reparentedModel.root().children, secondPrimitiveId));
    QVERIFY(vecNear(rme::worldPivot(reparentedModel, firstPrimitiveId), firstWorldPivot, 2e-3f));
    QVERIFY(vecNear(reparented->transform.position, firstWorldPivot - secondWorldPivot, 2e-3f));
    QVERIFY(vecNear(reparented->restOriginLocal, firstRestOrigin, 1e-6f));
    QVERIFY(reparented->mesh.vertices.size() == firstMeshVertices.size());
    QVERIFY(reparented->mesh.indices == firstMeshIndices);

    // Undo restores the sibling relationship under root.
    QVERIFY(parentFixture.context()->undo());
    QCoreApplication::processEvents();
    const rme::Model& undoneModel = parentFixture.context()->document().model();
    const rme::Piece* undonePrimitive = undoneModel.findPiece(firstPrimitiveId);
    QVERIFY(undonePrimitive != nullptr);
    QCOMPARE(undonePrimitive->parent, rme::kRootPieceId);
    QVERIFY(containsPiece(undoneModel.root().children, firstPrimitiveId));
    QVERIFY(vecNear(rme::worldPivot(undoneModel, firstPrimitiveId), firstWorldPivot, 2e-3f));
}

void FeatureIntegrationTest::roundedPrimitiveInspectorSettings() {
    GuiFixture f(makeMainModel());
    f.triggerAction("rmeAddSphere");
    QCoreApplication::processEvents();

    QSpinBox* segments = f.window()->findChild<QSpinBox*>(QStringLiteral("rmePrimitiveSegments"));
    QSpinBox* polygons = f.window()->findChild<QSpinBox*>(QStringLiteral("rmePrimitivePolygons"));
    QVERIFY(segments != nullptr);
    QVERIFY(polygons != nullptr);

    const rme::PieceId sphereId = f.context()->activePiece();
    QVERIFY(sphereId != rme::kInvalidPiece);
    QVERIFY(segments->isEnabled());
    QVERIFY(polygons->isEnabled());
    QCOMPARE(segments->value(), 32);
    QCOMPARE(polygons->value(), 16);

    const rme::Piece* sphere = f.context()->document().model().findPiece(sphereId);
    QVERIFY(sphere != nullptr);
    const size_t vertices0 = sphere->mesh.vertices.size();
    const size_t indices0 = sphere->mesh.indices.size();
    QVERIFY(vertices0 > 0);
    QVERIFY(indices0 > 0);

    segments->setValue(8);
    QCoreApplication::processEvents();
    const rme::Piece* afterSegments = f.context()->document().model().findPiece(sphereId);
    QVERIFY(afterSegments != nullptr);
    QVERIFY(afterSegments->mesh.vertices.size() < vertices0);
    QVERIFY(afterSegments->mesh.indices.size() < indices0);
    QVERIFY(afterSegments->mesh.indices.size() % 3u == 0u);
    for (uint32_t index : afterSegments->mesh.indices) {
        QVERIFY(index < afterSegments->mesh.vertices.size());
    }
    QCOMPARE(afterSegments->primitiveSegments, 8);
    QCOMPARE(afterSegments->primitivePolygons, 16);
    const size_t vertices1 = afterSegments->mesh.vertices.size();
    const size_t indices1 = afterSegments->mesh.indices.size();

    polygons->setValue(6);
    QCoreApplication::processEvents();
    const rme::Piece* afterPolygons = f.context()->document().model().findPiece(sphereId);
    QVERIFY(afterPolygons != nullptr);
    QVERIFY(afterPolygons->mesh.vertices.size() < vertices1);
    QVERIFY(afterPolygons->mesh.indices.size() < indices1);
    QCOMPARE(afterPolygons->primitiveSegments, 8);
    QCOMPARE(afterPolygons->primitivePolygons, 6);

    QVERIFY(f.context()->undo());
    QCoreApplication::processEvents();
    const rme::Piece* afterUndoOne = f.context()->document().model().findPiece(sphereId);
    QVERIFY(afterUndoOne != nullptr);
    QVERIFY(afterUndoOne->mesh.vertices.size() == vertices1);
    QVERIFY(afterUndoOne->mesh.indices.size() == indices1);
    QCOMPARE(polygons->value(), 16);
    QCOMPARE(segments->value(), 8);

    QVERIFY(f.context()->undo());
    QCoreApplication::processEvents();
    const rme::Piece* afterUndoTwo = f.context()->document().model().findPiece(sphereId);
    QVERIFY(afterUndoTwo != nullptr);
    QVERIFY(afterUndoTwo->mesh.vertices.size() == vertices0);
    QVERIFY(afterUndoTwo->mesh.indices.size() == indices0);
    QCOMPARE(segments->value(), 32);
    QCOMPARE(polygons->value(), 16);

    // Cube is not rounded: primitive settings must be disabled and ineffective.
    f.triggerAction("rmeAddCube");
    QCoreApplication::processEvents();
    const rme::PieceId cubeId = f.context()->activePiece();
    const rme::Piece* cube = f.context()->document().model().findPiece(cubeId);
    QVERIFY(cube != nullptr);
    QVERIFY(cube->primitiveType == "cube");
    QVERIFY(!segments->isEnabled());
    QVERIFY(!polygons->isEnabled());
    const size_t cubeVertices = cube->mesh.vertices.size();
    const size_t cubeIndices = cube->mesh.indices.size();
    const size_t undoBefore = f.context()->document().undoDepth();
    segments->setValue(10);
    QCoreApplication::processEvents();
    const rme::Piece* cubeAfter = f.context()->document().model().findPiece(cubeId);
    QVERIFY(cubeAfter != nullptr);
    QVERIFY(cubeAfter->mesh.vertices.size() == cubeVertices);
    QVERIFY(cubeAfter->mesh.indices.size() == cubeIndices);
    QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), static_cast<int>(undoBefore));
}

void FeatureIntegrationTest::appearanceInspectorControls() {
    MainModelIds ids;
    GuiFixture f(makeMainModel(&ids));
    QVERIFY(ids.turret != rme::kInvalidPiece);
    f.context()->setSelection({ids.turret}, ids.turret);
    QCoreApplication::processEvents();

    QDoubleSpinBox* opacity =
        f.window()->findChild<QDoubleSpinBox*>(QStringLiteral("rmeAppearanceOpacity"));
    QCheckBox* wireframe =
        f.window()->findChild<QCheckBox*>(QStringLiteral("rmeAppearanceWireframe"));
    QCheckBox* visible =
        f.window()->findChild<QCheckBox*>(QStringLiteral("rmeAppearanceVisible"));
    QCheckBox* exclude =
        f.window()->findChild<QCheckBox*>(QStringLiteral("rmeAppearanceExcludeFromExport"));
    QPushButton* color =
        f.window()->findChild<QPushButton*>(QStringLiteral("rmeAppearanceColor"));
    QVERIFY(opacity != nullptr);
    QVERIFY(wireframe != nullptr);
    QVERIFY(visible != nullptr);
    QVERIFY(exclude != nullptr);
    QVERIFY(color != nullptr);
    QVERIFY(opacity->isEnabled());
    QVERIFY(wireframe->isEnabled());
    QVERIFY(visible->isEnabled());
    QVERIFY(exclude->isEnabled());
    QVERIFY(color->isEnabled());

    // Opacity:0 -> 0, undo restores 1, then 40% -> 0.4.
    opacity->setValue(0.0);
    QCoreApplication::processEvents();
    const rme::Piece* piece = f.context()->document().model().findPiece(ids.turret);
    QVERIFY(piece != nullptr);
    QVERIFY(std::fabs(piece->editorOpacity) < 1e-6f);
    QVERIFY(f.context()->undo());
    QCoreApplication::processEvents();
    piece = f.context()->document().model().findPiece(ids.turret);
    QVERIFY(piece != nullptr);
    QVERIFY(std::fabs(piece->editorOpacity - 1.0f) < 1e-5f);
    QVERIFY(std::fabs(opacity->value() - 100.0) < 1e-3);

    opacity->setValue(40.0);
    QCoreApplication::processEvents();
    piece = f.context()->document().model().findPiece(ids.turret);
    QVERIFY(piece != nullptr);
    QVERIFY(std::fabs(piece->editorOpacity - 0.4f) < 1e-5f);

    // Wireframe toggle with undo/redo.
    QVERIFY(!wireframe->isChecked());
    wireframe->setChecked(true);
    QCoreApplication::processEvents();
    piece = f.context()->document().model().findPiece(ids.turret);
    QVERIFY(piece != nullptr);
    QVERIFY(piece->editorWireframe);
    QVERIFY(f.context()->undo());
    QCoreApplication::processEvents();
    piece = f.context()->document().model().findPiece(ids.turret);
    QVERIFY(piece != nullptr);
    QVERIFY(!piece->editorWireframe);
    QVERIFY(f.context()->redo());
    QCoreApplication::processEvents();
    piece = f.context()->document().model().findPiece(ids.turret);
    QVERIFY(piece != nullptr);
    QVERIFY(piece->editorWireframe);

    // Visible toggle with undo/redo.
    QVERIFY(visible->isChecked());
    visible->setChecked(false);
    QCoreApplication::processEvents();
    piece = f.context()->document().model().findPiece(ids.turret);
    QVERIFY(piece != nullptr);
    QVERIFY(!piece->visible);
    QVERIFY(f.context()->undo());
    QCoreApplication::processEvents();
    piece = f.context()->document().model().findPiece(ids.turret);
    QVERIFY(piece != nullptr);
    QVERIFY(piece->visible);
    QVERIFY(f.context()->redo());
    QCoreApplication::processEvents();
    piece = f.context()->document().model().findPiece(ids.turret);
    QVERIFY(piece != nullptr);
    QVERIFY(!piece->visible);

    // Excluded from export toggle with undo/redo.
    QVERIFY(!exclude->isChecked());
    exclude->setChecked(true);
    QCoreApplication::processEvents();
    piece = f.context()->document().model().findPiece(ids.turret);
    QVERIFY(piece != nullptr);
    QVERIFY(piece->excludedFromExport);
    QVERIFY(f.context()->undo());
    QCoreApplication::processEvents();
    piece = f.context()->document().model().findPiece(ids.turret);
    QVERIFY(piece != nullptr);
    QVERIFY(!piece->excludedFromExport);
    QVERIFY(f.context()->redo());
    QCoreApplication::processEvents();
    piece = f.context()->document().model().findPiece(ids.turret);
    QVERIFY(piece != nullptr);
    QVERIFY(piece->excludedFromExport);

    // Fully transparent (but visible) piece remains selectable through SceneTree.
    MainModelIds transparentIds;
    GuiFixture transparentFixture(makeMainModel(&transparentIds));
    QVERIFY(transparentIds.turret != rme::kInvalidPiece);
    transparentFixture.context()->setSelection({transparentIds.turret}, transparentIds.turret);
    QCoreApplication::processEvents();
    QDoubleSpinBox* opacity2 =
        transparentFixture.window()->findChild<QDoubleSpinBox*>(QStringLiteral("rmeAppearanceOpacity"));
    QCheckBox* visible2 =
        transparentFixture.window()->findChild<QCheckBox*>(QStringLiteral("rmeAppearanceVisible"));
    QVERIFY(opacity2 != nullptr);
    QVERIFY(visible2 != nullptr);
    opacity2->setValue(0.0);
    if (!visible2->isChecked()) visible2->setChecked(true);
    QCoreApplication::processEvents();
    const rme::Piece* transparentPiece =
        transparentFixture.context()->document().model().findPiece(transparentIds.turret);
    QVERIFY(transparentPiece != nullptr);
    QVERIFY(std::fabs(transparentPiece->editorOpacity) < 1e-6f);
    QVERIFY(transparentPiece->visible);

    transparentFixture.context()->clearSelection();
    QCoreApplication::processEvents();
    QTreeWidget* tree = transparentFixture.sceneTree();
    QVERIFY(tree != nullptr);
    QTreeWidgetItem* item = findTreeItem(tree, transparentIds.turret);
    QVERIFY(item != nullptr);
    tree->clearSelection();
    tree->setCurrentItem(item);
    item->setSelected(true);
    QCoreApplication::processEvents();
    const std::vector<rme::PieceId>& treeSelection = transparentFixture.context()->selection();
    QVERIFY2(containsPiece(treeSelection, transparentIds.turret),
             "transparent piece must remain selectable via SceneTree");
    QCOMPARE(transparentFixture.context()->activePiece(), transparentIds.turret);
}

void FeatureIntegrationTest::fixedViewsAndHotkeys() {
    // All six fixed view actions, orthographic alignment and toggle-off restore.
    {
        GuiFixture f(makeMainModel());
        rme::renderer::ViewportWidget* vp = f.viewport();
        QAction* projectionAction = f.action("rmeProjectionAction");
        QVERIFY(projectionAction != nullptr);

        const QPointF initialOrigin = projectOrFail(vp, rme::Vec3(0.0f));
        const QPointF initialX = projectOrFail(vp, rme::Vec3(1.0f, 0.0f, 0.0f));
        const QPointF initialY = projectOrFail(vp, rme::Vec3(0.0f, 1.0f, 0.0f));
        const QPointF initialZ = projectOrFail(vp, rme::Vec3(0.0f, 0.0f, 1.0f));
        QVERIFY(pixelDistance(initialOrigin, initialZ) < 0.5);
        QVERIFY(pixelDistance(initialOrigin, initialX) > 1.0);
        QVERIFY(pixelDistance(initialOrigin, initialY) > 1.0);

        struct FixedDef {
            const char* actionName;
            rme::renderer::FixedView view;
        };
        const FixedDef defs[] = {
            {"rmeFixedViewPosX", rme::renderer::FixedView::PosX},
            {"rmeFixedViewNegX", rme::renderer::FixedView::NegX},
            {"rmeFixedViewPosY", rme::renderer::FixedView::PosY},
            {"rmeFixedViewNegY", rme::renderer::FixedView::NegY},
            {"rmeFixedViewPosZ", rme::renderer::FixedView::PosZ},
            {"rmeFixedViewNegZ", rme::renderer::FixedView::NegZ},
        };

        for (const FixedDef& def : defs) {
            QAction* action = f.action(def.actionName);
            QVERIFY2(action != nullptr, def.actionName);
            action->trigger();
            QCoreApplication::processEvents();

            QVERIFY(vp->activeFixedView().has_value());
            QCOMPARE(static_cast<int>(*vp->activeFixedView()), static_cast<int>(def.view));
            QVERIFY(vp->isOrthographic());
            QVERIFY(projectionAction->isChecked());
            QVERIFY(action->isChecked());

            const rme::Vec3 direction = rme::renderer::fixedViewDirection(def.view);
            const rme::Vec3 worldOrigin(0.0f);
            const QPointF originPx = projectOrFail(vp, worldOrigin);
            const QPointF alongDirPx = projectOrFail(vp, worldOrigin + direction);
            QVERIFY2(pixelDistance(originPx, alongDirPx) < 0.5,
                     qPrintable(QStringLiteral("%1 direction does not collapse: %2 px")
                                    .arg(QString::fromLatin1(def.actionName))
                                    .arg(pixelDistance(originPx, alongDirPx))));

            const rme::Vec3 axes[] = {
                rme::Vec3(1.0f, 0.0f, 0.0f),
                rme::Vec3(0.0f, 1.0f, 0.0f),
                rme::Vec3(0.0f, 0.0f, 1.0f),
            };
            for (const rme::Vec3& axis : axes) {
                if (std::fabs(glm::dot(axis, direction)) > 0.5f) continue;
                const QPointF axisPx = projectOrFail(vp, worldOrigin + axis);
                QVERIFY2(pixelDistance(originPx, axisPx) > 1.0,
                         qPrintable(QStringLiteral("%1 perpendicular axis does not project")
                                        .arg(QString::fromLatin1(def.actionName))));
            }

            // Triggering the same view again restores the free front camera.
            action->trigger();
            QCoreApplication::processEvents();
            QVERIFY(!vp->activeFixedView().has_value());
            QVERIFY(!vp->isOrthographic());
            QVERIFY(!projectionAction->isChecked());
            const QPointF restoredOrigin = projectOrFail(vp, rme::Vec3(0.0f));
            const QPointF restoredX = projectOrFail(vp, rme::Vec3(1.0f, 0.0f, 0.0f));
            const QPointF restoredY = projectOrFail(vp, rme::Vec3(0.0f, 1.0f, 0.0f));
            const QPointF restoredZ = projectOrFail(vp, rme::Vec3(0.0f, 0.0f, 1.0f));
            QVERIFY(pixelDistance(restoredOrigin, initialOrigin) < 1e-3);
            QVERIFY(pixelDistance(restoredX, initialX) < 1e-3);
            QVERIFY(pixelDistance(restoredY, initialY) < 1e-3);
            QVERIFY(pixelDistance(restoredZ, initialZ) < 1e-3);
            QVERIFY(pixelDistance(restoredOrigin, restoredZ) < 0.5);
            QVERIFY(pixelDistance(restoredOrigin, restoredX) > 1.0);
            QVERIFY(pixelDistance(restoredOrigin, restoredY) > 1.0);
        }
    }

    // Clicking orientation indicator endpoints switches fixed views and toggles free mode.
    {
        GuiFixture f(makeMainModel());
        rme::renderer::ViewportWidget* vp = f.viewport();
        QVERIFY(f.triggerAction("rmeFixedViewPosX") != nullptr);
        QCoreApplication::processEvents();
        QVERIFY(vp->activeFixedView().has_value());
        QCOMPARE(static_cast<int>(*vp->activeFixedView()),
                 static_cast<int>(rme::renderer::FixedView::PosX));

        auto clickGizmoEndpoint = [&](rme::renderer::FixedView cameraView,
                                      rme::renderer::FixedView targetView) -> bool {
            rme::renderer::Camera cam;
            cam.setFixedView(cameraView);
            cam.setOrthographic(true);
            const rme::renderer::OrientationGizmoLayout layout =
                rme::renderer::computeOrientationGizmoLayout(cam, vp->width(), vp->height());
            if (!layout.visible) return false;
            const int index = rme::renderer::orientationGizmoAxisIndex(targetView);
            if (index < 0 || index >= 6) return false;
            const rme::renderer::OrientationGizmoAxis& axis =
                layout.axes[static_cast<size_t>(index)];
            if (static_cast<int>(axis.view) != static_cast<int>(targetView)) return false;
            clickPoint(vp, QPointF(static_cast<qreal>(axis.end.x), static_cast<qreal>(axis.end.y)));
            return true;
        };

        QVERIFY(clickGizmoEndpoint(rme::renderer::FixedView::PosX,
                                   rme::renderer::FixedView::NegY));
        QVERIFY(vp->activeFixedView().has_value());
        QCOMPARE(static_cast<int>(*vp->activeFixedView()),
                 static_cast<int>(rme::renderer::FixedView::NegY));
        QVERIFY(vp->isOrthographic());

        QVERIFY(clickGizmoEndpoint(rme::renderer::FixedView::NegY,
                                   rme::renderer::FixedView::NegY));
        QVERIFY(!vp->activeFixedView().has_value());
        QVERIFY(!vp->isOrthographic());
    }

    // NumPad fixed view and projection hotkeys.
    {
        GuiFixture f(makeMainModel());
        rme::renderer::ViewportWidget* vp = f.viewport();
        struct KeyDef {
            int key;
            Qt::KeyboardModifiers mods;
            rme::renderer::FixedView view;
        };
        const KeyDef keys[] = {
            {Qt::Key_1, Qt::KeypadModifier, rme::renderer::FixedView::PosZ},
            {Qt::Key_1, Qt::KeypadModifier | Qt::ControlModifier, rme::renderer::FixedView::NegZ},
            {Qt::Key_3, Qt::KeypadModifier, rme::renderer::FixedView::PosX},
            {Qt::Key_3, Qt::KeypadModifier | Qt::ControlModifier, rme::renderer::FixedView::NegX},
            {Qt::Key_7, Qt::KeypadModifier, rme::renderer::FixedView::PosY},
            {Qt::Key_7, Qt::KeypadModifier | Qt::ControlModifier, rme::renderer::FixedView::NegY},
        };
        for (const KeyDef& key : keys) {
            sendKeyPress(vp, key.key, key.mods);
            QCoreApplication::processEvents();
            QVERIFY(vp->activeFixedView().has_value());
            QCOMPARE(static_cast<int>(*vp->activeFixedView()), static_cast<int>(key.view));
            QVERIFY(vp->isOrthographic());
        }
    }
    {
        GuiFixture f(makeMainModel());
        rme::renderer::ViewportWidget* vp = f.viewport();
        QVERIFY(!vp->isOrthographic());
        sendKeyPress(vp, Qt::Key_5, Qt::KeypadModifier);
        QCoreApplication::processEvents();
        QVERIFY(vp->isOrthographic());
        sendKeyPress(vp, Qt::Key_5, Qt::KeypadModifier);
        QCoreApplication::processEvents();
        QVERIFY(!vp->isOrthographic());
    }

    // Selection, box select and gizmo drag continue to work in a fixed view.
    {
        MainModelIds ids;
        GuiFixture f(makeMainModel(&ids));
        rme::renderer::ViewportWidget* vp = f.viewport();
        QVERIFY(ids.turret != rme::kInvalidPiece);
        QVERIFY(f.triggerAction("rmeFixedViewPosZ") != nullptr);
        QCoreApplication::processEvents();
        QVERIFY(vp->activeFixedView().has_value());
        triggerTool(f, rme::EditorTool::Select);

        const QPointF clickTurret = projectOrFail(vp, rme::Vec3(0.5f, 1.0f, 0.0f));
        clickPoint(vp, clickTurret);
        QVERIFY(containsPiece(f.context()->selection(), ids.turret));
        QCOMPARE(f.context()->activePiece(), ids.turret);

        f.context()->clearSelection();
        QCoreApplication::processEvents();
        const QPointF boxStart = projectOrFail(vp, rme::Vec3(-1.1f, 0.4f, 0.0f));
        const QPointF boxEnd = projectOrFail(vp, rme::Vec3(1.1f, 1.6f, 0.0f));
        dragBox(vp, boxStart, boxEnd);
        QVERIFY(containsPiece(f.context()->selection(), ids.turret));
        QCOMPARE(f.context()->activePiece(), ids.turret);

        triggerTool(f, rme::EditorTool::Move);
        const rme::Model before = f.context()->document().model();
        const rme::Vec3 oldPivot = rme::worldPivot(before, ids.turret);
        const AxisHandleGeometry handle = xAxisHandleGeometry(vp, oldPivot);
        QVERIFY(handle.valid);
        sendMousePress(vp, handle.pressPoint);
        QVERIFY(vp->isDragging());
        sendMouseMove(vp, handle.dragPoint);
        sendMouseRelease(vp, handle.dragPoint);
        QCoreApplication::processEvents();
        QVERIFY(!vp->isDragging());
        QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 1);
        const rme::Vec3 newPivot =
            rme::worldPivot(f.context()->document().model(), ids.turret);
        QVERIFY(newPivot.x > oldPivot.x + 0.2f);
        QVERIFY(std::fabs(newPivot.y - oldPivot.y) < 0.02f);
        QVERIFY(std::fabs(newPivot.z - oldPivot.z) < 0.02f);
        QVERIFY(vp->activeFixedView().has_value());
        QCOMPARE(static_cast<int>(*vp->activeFixedView()),
                 static_cast<int>(rme::renderer::FixedView::PosZ));
        QVERIFY(f.context()->undo());
        QCoreApplication::processEvents();
        QVERIFY(vecNear(rme::worldPivot(f.context()->document().model(), ids.turret), oldPivot, 1e-3f));
        QVERIFY(vp->activeFixedView().has_value());
    }

    // Reset Camera restores a framed free 3/4 view without touching FOV;
    // Reset FOV restores the 45-degree default.
    {
        MainModelIds ids;
        GuiFixture f(makeMainModel(&ids), false);
        rme::renderer::ViewportWidget* vp = f.viewport();
        QVERIFY(ids.turret != rme::kInvalidPiece);
        QAction* resetCamera = f.action("rmeResetCameraAction");
        QAction* resetFov = f.action("rmeResetFovAction");
        QVERIFY(resetCamera != nullptr);
        QVERIFY(resetFov != nullptr);

        vp->setFovYDegrees(80.0f);
        QVERIFY(std::fabs(vp->fovYDegrees() - 80.0f) < 1e-3f);
        QVERIFY(f.triggerAction("rmeFixedViewPosX") != nullptr);
        QCoreApplication::processEvents();
        QVERIFY(vp->activeFixedView().has_value());
        QVERIFY(vp->isOrthographic());

        resetCamera->trigger();
        QCoreApplication::processEvents();
        QVERIFY(!vp->activeFixedView().has_value());
        QVERIFY(!vp->isOrthographic());
        QVERIFY2(std::fabs(vp->fovYDegrees() - 80.0f) < 1e-3f,
                 "Reset Camera must not silently change FOV");
        const rme::BoundingBox bounds =
            rme::modelBounds(f.context()->document().model(), true);
        QVERIFY(bounds.valid);
        const rme::renderer::ScreenPoint centerPx = vp->projectToScreen(bounds.center());
        QVERIFY(centerPx.visible);
        QVERIFY2(std::fabs(centerPx.x - vp->width() * 0.5) < 1.0 &&
                     std::fabs(centerPx.y - vp->height() * 0.5) < 1.0,
                 "Reset Camera must center the model in the viewport");
        const float r = bounds.radiusFrom(bounds.center());
        const rme::Vec3 radiusDirs[] = {
            rme::Vec3(1.0f, 0.0f, 0.0f),  rme::Vec3(-1.0f, 0.0f, 0.0f),
            rme::Vec3(0.0f, 1.0f, 0.0f),  rme::Vec3(0.0f, -1.0f, 0.0f),
            rme::Vec3(0.0f, 0.0f, 1.0f),  rme::Vec3(0.0f, 0.0f, -1.0f),
        };
        for (const rme::Vec3& dir : radiusDirs) {
            const rme::renderer::ScreenPoint sp =
                vp->projectToScreen(bounds.center() + dir * r);
            QVERIFY(sp.visible);
            QVERIFY2(sp.x > 0.0f && sp.x < vp->width() && sp.y > 0.0f &&
                         sp.y < vp->height(),
                     "Reset Camera must fit the whole model inside the viewport");
        }

        resetFov->trigger();
        QCoreApplication::processEvents();
        QVERIFY(std::fabs(vp->fovYDegrees() - 45.0f) < 1e-3f);
    }
}

void FeatureIntegrationTest::unifiedSelectClickDragAndModifiers() {
    BoxModelIds ids;
    GuiFixture f(makeBoxSelectModel(&ids));
    QVERIFY(ids.front != rme::kInvalidPiece);
    QVERIFY(ids.back != rme::kInvalidPiece);
    QVERIFY(ids.leftSide != rme::kInvalidPiece);
    QVERIFY(ids.rightSide != rme::kInvalidPiece);
    rme::renderer::ViewportWidget* vp = f.viewport();

    QAction* legacy = f.action("rmeToolBoxSelect");
    QVERIFY(legacy != nullptr);
    QVERIFY2(!legacy->isVisible(), "legacy Box Select action should be hidden");
    triggerTool(f, rme::EditorTool::Select);

    // Unified Select/Box Select must never move the camera or alter projection.
    const float cameraFovBefore = vp->fovYDegrees();
    const bool cameraOrthoBefore = vp->isOrthographic();
    const std::optional<rme::renderer::FixedView> cameraFixedBefore = vp->activeFixedView();
    const rme::Vec3 cameraProbePoints[] = {
        rme::Vec3(0.0f), rme::Vec3(1.0f, 1.0f, 1.0f),
        rme::Vec3(-2.5f, 2.5f, 1.0f), rme::Vec3(2.5f, -2.5f, -1.0f),
    };
    std::vector<rme::renderer::ScreenPoint> cameraProbeBefore;
    for (const rme::Vec3& point : cameraProbePoints) {
        cameraProbeBefore.push_back(vp->projectToScreen(point));
    }
    auto expectCameraUnchanged = [&](const char* where) {
        QVERIFY2(std::fabs(vp->fovYDegrees() - cameraFovBefore) < 1e-4f, where);
        QCOMPARE(vp->isOrthographic(), cameraOrthoBefore);
        QCOMPARE(vp->activeFixedView().has_value(), cameraFixedBefore.has_value());
        if (cameraFixedBefore) {
            QCOMPARE(static_cast<int>(*vp->activeFixedView()),
                     static_cast<int>(*cameraFixedBefore));
        }
        for (size_t i = 0; i < sizeof(cameraProbePoints) / sizeof(cameraProbePoints[0]); ++i) {
            const rme::renderer::ScreenPoint after = vp->projectToScreen(cameraProbePoints[i]);
            QVERIFY2(after.visible == cameraProbeBefore[i].visible, where);
            if (!after.visible) continue;
            QVERIFY2(std::fabs(after.x - cameraProbeBefore[i].x) < 1e-4f, where);
            QVERIFY2(std::fabs(after.y - cameraProbeBefore[i].y) < 1e-4f, where);
        }
    };

    const QPointF frontPoint = projectOrFail(vp, rme::Vec3(0.0f, 0.0f, 1.0f));
    // Click on a point inside the front quad away from all pivot markers
    // (front/back/root pivots project to the same screen center in front view).
    const QPointF frontClickPoint = projectOrFail(vp, rme::Vec3(1.0f, 1.0f, 1.0f));
    clickPoint(vp, frontClickPoint);
    QVERIFY(f.context()->selection().size() == 1);
    QCOMPARE(f.context()->selection().front(), ids.front);
    QCOMPARE(f.context()->activePiece(), ids.front);
    expectCameraUnchanged("click selection changed camera/projection");

    // Empty corner click clears selection.
    clickPoint(vp, QPointF(5.0, 5.0));
    QVERIFY(f.context()->selection().empty());
    QCOMPARE(f.context()->activePiece(), rme::kInvalidPiece);
    expectCameraUnchanged("empty click changed camera/projection");

    // Small jitter is still treated as a click, not a box drag.
    const float dpr = static_cast<float>(vp->devicePixelRatioF());
    const float dragThreshold = rme::renderer::selectionDragThreshold(dpr);
    const qreal jitter = std::min<qreal>(2.0, static_cast<qreal>(dragThreshold) * 0.5);
    QVERIFY(jitter > 0.0);
    sendMousePress(vp, frontClickPoint);
    sendMouseMove(vp, frontClickPoint + QPointF(jitter, 0.0));
    sendMouseRelease(vp, frontClickPoint + QPointF(jitter, 0.0));
    QCoreApplication::processEvents();
    QVERIFY(!vp->isDragging());
    QVERIFY(f.context()->selection().size() == 1);
    QCOMPARE(f.context()->selection().front(), ids.front);
    QCOMPARE(static_cast<int>(f.context()->activeTool()), static_cast<int>(rme::EditorTool::Select));
    expectCameraUnchanged("small click jitter changed camera/projection");

    // Drag starting over an object in X-Ray mode covers front and back pieces.
    QAction* xray = f.action("rmeSelectionXRay");
    QVERIFY(xray != nullptr);
    if (!xray->isChecked()) xray->trigger();
    QCoreApplication::processEvents();
    QVERIFY(vp->viewportOptions().xraySelection);
    f.context()->clearSelection();
    QCoreApplication::processEvents();
    const QPointF dragEnd = projectOrFail(vp, rme::Vec3(2.5f, -2.5f, 1.0f));
    dragBox(vp, frontPoint, dragEnd);
    QVERIFY(!vp->isDragging());
    {
        const std::vector<rme::PieceId> selection = f.context()->selection();
        QVERIFY2(selection.size() == 2, "drag over object must box-select front and back in X-Ray");
        QVERIFY(containsPiece(selection, ids.front));
        QVERIFY(containsPiece(selection, ids.back));
        QVERIFY(!containsPiece(selection, ids.leftSide));
        QVERIFY(!containsPiece(selection, ids.rightSide));
    }
    expectCameraUnchanged("X-Ray box selection changed camera/projection");

    // Shift adds, Ctrl subtracts.
    f.context()->setSelection({ids.leftSide}, ids.leftSide);
    dragBox(vp, frontPoint, dragEnd, Qt::ShiftModifier);
    {
        const std::vector<rme::PieceId> selection = f.context()->selection();
        QVERIFY2(selection.size() == 3, "Shift+drag must add front and back");
        QVERIFY(containsPiece(selection, ids.leftSide));
        QVERIFY(containsPiece(selection, ids.front));
        QVERIFY(containsPiece(selection, ids.back));
    }
    f.context()->setSelection({ids.leftSide, ids.front, ids.back}, ids.leftSide);
    dragBox(vp, frontPoint, dragEnd, Qt::ControlModifier);
    {
        const std::vector<rme::PieceId> selection = f.context()->selection();
        QVERIFY2(selection.size() == 1 && selection.front() == ids.leftSide,
                 "Ctrl+drag must remove hits from selection");
    }
    expectCameraUnchanged("Shift/Ctrl box selection changed camera/projection");

    // A selects all pieces; Alt+A clears selection.
    QAction* selectAll = findActionByShortcut(f.window(), QKeySequence(QStringLiteral("A")));
    QAction* deselectAll = findActionByShortcut(f.window(), QKeySequence(QStringLiteral("Alt+A")));
    QVERIFY(selectAll != nullptr);
    QVERIFY(deselectAll != nullptr);
    f.context()->clearSelection();
    selectAll->trigger();
    QCoreApplication::processEvents();
    {
        const rme::Model& model = f.context()->document().model();
        const std::vector<rme::PieceId> expected = rme::preorderPieces(model);
        const std::vector<rme::PieceId>& selection = f.context()->selection();
        QVERIFY2(selection.size() == expected.size(), "A action must select all pieces");
        for (rme::PieceId id : expected) QVERIFY(containsPiece(selection, id));
        QVERIFY(selection.size() == model.pieces.size());
    }
    deselectAll->trigger();
    QCoreApplication::processEvents();
    QVERIFY(f.context()->selection().empty());
    QCOMPARE(f.context()->activePiece(), rme::kInvalidPiece);

    // Escape during a box drag cancels without changing selection or tool.
    triggerTool(f, rme::EditorTool::Select);
    f.context()->setSelection({ids.leftSide}, ids.leftSide);
    QCoreApplication::processEvents();
    const std::vector<rme::PieceId> selectionBefore = f.context()->selection();
    const rme::Model modelBefore = f.context()->document().model();
    sendMousePress(vp, frontPoint);
    sendMouseMove(vp, dragEnd);
    QVERIFY(vp->isDragging());
    QAction* escape = f.action("rmeActionEscape");
    QVERIFY(escape != nullptr);
    escape->trigger();
    QCoreApplication::processEvents();
    QVERIFY(!vp->isDragging());
    QVERIFY(f.context()->selection() == selectionBefore);
    QCOMPARE(static_cast<int>(f.context()->activeTool()), static_cast<int>(rme::EditorTool::Select));
    QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 0);
    QVERIFY(modelsEquivalent(f.context()->document().model(), modelBefore));
    sendMouseRelease(vp, dragEnd);
    QVERIFY(!vp->isDragging());
    QVERIFY(f.context()->selection() == selectionBefore);
    expectCameraUnchanged("cancelled box selection changed camera/projection");
}

void FeatureIntegrationTest::moveSnapCtrlShiftPlanesMultiAndStatus() {
    MainModelIds ids;
    GuiFixture f(makeMainModel(&ids));
    QVERIFY(ids.turret != rme::kInvalidPiece);
    QVERIFY(ids.optic != rme::kInvalidPiece);
    rme::renderer::ViewportWidget* vp = f.viewport();

    const rme::Vec3 startPosition(0.35f, 1.0f, 0.0f);
    QVERIFY(f.context()->commit(QStringLiteral("Set turret start"), [&](rme::Model& m) {
        return rme::setPiecePosition(m, ids.turret, startPosition);
    }));
    f.context()->setSelection({ids.turret}, ids.turret);
    QCoreApplication::processEvents();
    triggerTool(f, rme::EditorTool::Move);

    const rme::Vec3 startPivot =
        rme::worldPivot(f.context()->document().model(), ids.turret);
    QVERIFY(vecNear(startPivot, startPosition, 1e-5f));

    // Ctrl: standard step 1.0, snapped relative to fractional start.
    QVERIFY(dragXAxisWithModifiers(f, startPivot, Qt::ControlModifier));
    {
        const rme::Model& model = f.context()->document().model();
        const rme::Vec3 delta = rme::worldPivot(model, ids.turret) - startPivot;
        QVERIFY(std::isfinite(delta.x) && std::isfinite(delta.y) && std::isfinite(delta.z));
        QVERIFY2(std::fabs(delta.x - static_cast<float>(std::round(delta.x))) < 1e-3f,
                 qPrintable(QStringLiteral("Ctrl delta not integer: %1").arg(formatVec(delta))));
        QVERIFY(delta.x > 0.5f);
        QVERIFY(std::fabs(delta.y) < 1e-3f);
        QVERIFY(std::fabs(delta.z) < 1e-3f);
    }
    QVERIFY(f.context()->undo());
    QCoreApplication::processEvents();
    QVERIFY(vecNear(rme::worldPivot(f.context()->document().model(), ids.turret), startPivot, 1e-4f));

    // Shift: fine step 0.1.
    QVERIFY(dragXAxisWithModifiers(f, startPivot, Qt::ShiftModifier));
    {
        const rme::Model& model = f.context()->document().model();
        const rme::Vec3 delta = rme::worldPivot(model, ids.turret) - startPivot;
        QVERIFY(std::isfinite(delta.x));
        QVERIFY2(isApproxMultiple(delta.x, 0.1f, 1e-2f),
                 qPrintable(QStringLiteral("Shift delta not multiple of 0.1: %1").arg(formatVec(delta))));
        QVERIFY(delta.x > 0.2f);
        QVERIFY(std::fabs(delta.y) < 1e-3f);
        QVERIFY(std::fabs(delta.z) < 1e-3f);
    }
    QVERIFY(f.context()->undo());
    QCoreApplication::processEvents();
    QVERIFY(vecNear(rme::worldPivot(f.context()->document().model(), ids.turret), startPivot, 1e-4f));

    // Ctrl+Shift: Shift wins, fine step 0.1.
    QVERIFY(dragXAxisWithModifiers(f, startPivot, Qt::ControlModifier | Qt::ShiftModifier));
    {
        const rme::Model& model = f.context()->document().model();
        const rme::Vec3 delta = rme::worldPivot(model, ids.turret) - startPivot;
        QVERIFY(isApproxMultiple(delta.x, 0.1f, 1e-2f));
        QVERIFY(delta.x > 0.2f);
        QVERIFY(std::fabs(delta.y) < 1e-3f);
        QVERIFY(std::fabs(delta.z) < 1e-3f);
    }
    QVERIFY(f.context()->undo());
    QCoreApplication::processEvents();
    QVERIFY(vecNear(rme::worldPivot(f.context()->document().model(), ids.turret), startPivot, 1e-4f));

    // No modifier: free move.
    QVERIFY(dragXAxisWithModifiers(f, startPivot, Qt::NoModifier));
    {
        const rme::Model& model = f.context()->document().model();
        const rme::Vec3 delta = rme::worldPivot(model, ids.turret) - startPivot;
        QVERIFY(std::isfinite(delta.x) && std::isfinite(delta.y) && std::isfinite(delta.z));
        QVERIFY(delta.x > 0.2f);
        QVERIFY(std::fabs(delta.y) < 1e-3f);
        QVERIFY(std::fabs(delta.z) < 1e-3f);
    }
    QVERIFY(f.context()->undo());
    QCoreApplication::processEvents();
    QVERIFY(vecNear(rme::worldPivot(f.context()->document().model(), ids.turret), startPivot, 1e-4f));

    // Multi-selection: both pieces move by the same snapped delta.
    {
        f.context()->setSelection({ids.turret, ids.optic}, ids.optic);
        QCoreApplication::processEvents();
        const rme::Model& before = f.context()->document().model();
        const rme::Vec3 turret0 = rme::worldPivot(before, ids.turret);
        const rme::Vec3 optic0 = rme::worldPivot(before, ids.optic);
        const rme::Vec3 origin = (turret0 + optic0) * 0.5f;
        const AxisHandleGeometry handle = xAxisHandleGeometry(vp, origin);
        QVERIFY(handle.valid);
        sendMousePress(vp, handle.pressPoint, Qt::ControlModifier);
        QVERIFY(vp->isDragging());
        sendMouseMove(vp, handle.dragPoint, Qt::ControlModifier);
        sendMouseRelease(vp, handle.dragPoint, Qt::ControlModifier);
        QCoreApplication::processEvents();
        QVERIFY(!vp->isDragging());
        const rme::Model& after = f.context()->document().model();
        const rme::Vec3 deltaTurret = rme::worldPivot(after, ids.turret) - turret0;
        const rme::Vec3 deltaOptic = rme::worldPivot(after, ids.optic) - optic0;
        QVERIFY(deltaTurret.x > 0.5f);
        QVERIFY(isApproxMultiple(deltaTurret.x, 1.0f, 1e-3f));
        QVERIFY(vecNear(deltaTurret, deltaOptic, 2e-3f));
        QVERIFY(std::fabs(deltaTurret.y) < 1e-3f);
        QVERIFY(std::fabs(deltaTurret.z) < 1e-3f);
        QVERIFY(f.context()->undo());
        QCoreApplication::processEvents();
        const rme::Model& restored = f.context()->document().model();
        QVERIFY(vecNear(rme::worldPivot(restored, ids.turret), turret0, 1e-4f));
        QVERIFY(vecNear(rme::worldPivot(restored, ids.optic), optic0, 1e-4f));
    }

    // Status and inspector labels update live for Ctrl / Shift during a drag.
    {
        f.context()->setSelection({ids.turret}, ids.turret);
        QCoreApplication::processEvents();
        QVERIFY(f.context()->selection().size() == 1);
        QCOMPARE(f.context()->selection().front(), ids.turret);
        QCOMPARE(f.context()->activePiece(), ids.turret);
        const size_t undoBaseline = f.context()->document().undoDepth();
        const rme::Vec3 dragStart = rme::worldPivot(f.context()->document().model(), ids.turret);
        QLabel* statusSnap = f.window()->findChild<QLabel*>(QStringLiteral("rmeStatusMoveSnap"));
        QLabel* inspectorStep = f.window()->findChild<QLabel*>(QStringLiteral("rmeInspectorMoveStep"));
        QVERIFY(statusSnap != nullptr);
        QVERIFY(inspectorStep != nullptr);
        const AxisHandleGeometry handle = xAxisHandleGeometry(vp, dragStart);
        QVERIFY(handle.valid);
        sendMousePress(vp, handle.pressPoint);
        QVERIFY(vp->isDragging());
        sendMouseMove(vp, handle.dragPoint, Qt::ControlModifier);
        QCoreApplication::processEvents();
        QVERIFY2(statusSnap->text().contains(QStringLiteral("1.00")), qPrintable(statusSnap->text()));
        QVERIFY2(inspectorStep->text().contains(QStringLiteral("1.00")),
                 qPrintable(inspectorStep->text()));
        QVERIFY2(inspectorStep->text().contains(QStringLiteral("Ctrl")),
                 qPrintable(inspectorStep->text()));
        sendMouseMove(vp, handle.dragPoint, Qt::ShiftModifier);
        QCoreApplication::processEvents();
        QVERIFY2(statusSnap->text().contains(QStringLiteral("0.10")), qPrintable(statusSnap->text()));
        QVERIFY2(inspectorStep->text().contains(QStringLiteral("0.10")),
                 qPrintable(inspectorStep->text()));
        QVERIFY2(inspectorStep->text().contains(QStringLiteral("Shift")),
                 qPrintable(inspectorStep->text()));
        sendMouseRelease(vp, handle.dragPoint, Qt::ShiftModifier);
        QCoreApplication::processEvents();
        QVERIFY(!vp->isDragging());
        QCOMPARE(static_cast<int>(f.context()->document().undoDepth()),
                 static_cast<int>(undoBaseline + 1));
        QVERIFY(f.context()->undo());
        QCoreApplication::processEvents();
        QCOMPARE(static_cast<int>(f.context()->document().undoDepth()),
                 static_cast<int>(undoBaseline));
        QVERIFY(vecNear(rme::worldPivot(f.context()->document().model(), ids.turret), dragStart, 1e-4f));
    }

    // Empty marker added from the Add menu snaps during Move as well.
    {
        f.context()->clearSelection();
        QCoreApplication::processEvents();
        f.triggerAction("rmeAddEmpty");
        QCoreApplication::processEvents();
        const rme::PieceId markerId = f.context()->activePiece();
        const rme::Piece* marker = f.context()->document().model().findPiece(markerId);
        QVERIFY(marker != nullptr);
        QVERIFY(marker->marker);
        QVERIFY(marker->mesh.empty());
        QCOMPARE(marker->parent, rme::kRootPieceId);
        triggerTool(f, rme::EditorTool::Move);
        const rme::Vec3 markerStart =
            rme::worldPivot(f.context()->document().model(), markerId);
        QVERIFY(dragXAxisWithModifiers(f, markerStart, Qt::ControlModifier));
        const rme::Model& after = f.context()->document().model();
        const rme::Vec3 delta = rme::worldPivot(after, markerId) - markerStart;
        QVERIFY(delta.x > 0.5f);
        QVERIFY(isApproxMultiple(delta.x, 1.0f, 1e-3f));
        QVERIFY(std::fabs(delta.y) < 1e-3f);
        QVERIFY(std::fabs(delta.z) < 1e-3f);
        QVERIFY(f.context()->undo());
        QCoreApplication::processEvents();
        QVERIFY(vecNear(rme::worldPivot(f.context()->document().model(), markerId), markerStart,
                        1e-4f));
    }

    // Local axes: rotate 90 degrees around Y, drag local X with Ctrl.
    {
        MainModelIds localIds;
        GuiFixture localFixture(makeMainModel(&localIds), false);
        QVERIFY(localIds.turret != rme::kInvalidPiece);
        QVERIFY(localFixture.context()->commit(QStringLiteral("Rotate turret"), [&](rme::Model& m) {
            return rme::setPieceRotationEuler(m, localIds.turret, rme::Vec3(0.0f, 90.0f, 0.0f));
        }));
        QVERIFY(localFixture.context()->commit(QStringLiteral("Position turret"), [&](rme::Model& m) {
            return rme::setPiecePosition(m, localIds.turret, rme::Vec3(0.35f, 1.0f, 0.0f));
        }));
        localFixture.context()->setSelection({localIds.turret}, localIds.turret);
        QCoreApplication::processEvents();
        QAction* localAction = localFixture.action("rmeGizmoLocalAction");
        QVERIFY(localAction != nullptr);
        if (!localAction->isChecked()) localAction->trigger();
        QCoreApplication::processEvents();
        QVERIFY(localAction->isChecked());
        QVERIFY(localFixture.viewport()->gizmoLocal());
        triggerTool(localFixture, rme::EditorTool::Move);

        rme::renderer::ViewportWidget* localVp = localFixture.viewport();
        const rme::Model& before = localFixture.context()->document().model();
        const rme::Vec3 pivot = rme::worldPivot(before, localIds.turret);
        const rme::Mat4 world = rme::worldMatrix(before, localIds.turret);
        const rme::Vec3 localX = glm::normalize(rme::Vec3(world[0]));
        QVERIFY(glm::length(localX) > 0.5f);
        const QPointF originPx = projectOrFail(localVp, pivot);
        const QPointF alongPx = projectOrFail(localVp, pivot + localX * 1.0f);
        QPointF dir(alongPx.x() - originPx.x(), alongPx.y() - originPx.y());
        const double dirLen = std::hypot(dir.x(), dir.y());
        QVERIFY(dirLen > 5.0);
        dir /= dirLen;
        const QPointF pressPoint = originPx + dir * 45.0;
        const QPointF dragPoint = pressPoint + dir * 50.0;
        sendMousePress(localVp, pressPoint, Qt::ControlModifier);
        QVERIFY(localVp->isDragging());
        sendMouseMove(localVp, dragPoint, Qt::ControlModifier);
        sendMouseRelease(localVp, dragPoint, Qt::ControlModifier);
        QCoreApplication::processEvents();
        QVERIFY(!localVp->isDragging());

        const rme::Vec3 delta =
            rme::worldPivot(localFixture.context()->document().model(), localIds.turret) - pivot;
        const float magnitude = glm::length(delta);
        QVERIFY(magnitude > 0.5f);
        QVERIFY(isApproxMultiple(magnitude, 1.0f, 1e-3f));
        const float along = glm::dot(delta, localX);
        QVERIFY(along > 0.5f);
        QVERIFY(std::fabs(along - magnitude) < 1e-3f);
        QVERIFY(glm::length(delta - localX * along) < 1e-3f);
        QVERIFY(localFixture.context()->undo());
        QCoreApplication::processEvents();
        QVERIFY(vecNear(rme::worldPivot(localFixture.context()->document().model(), localIds.turret),
                        pivot, 1e-4f));
    }

    // Plane XY handle with Ctrl snaps both components relative to start.
    {
        MainModelIds planeIds;
        GuiFixture planeFixture(makeMainModel(&planeIds));
        QVERIFY(planeIds.turret != rme::kInvalidPiece);
        rme::renderer::ViewportWidget* planeVp = planeFixture.viewport();
        planeFixture.context()->setSelection({planeIds.turret}, planeIds.turret);
        QCoreApplication::processEvents();
        triggerTool(planeFixture, rme::EditorTool::Move);

        const rme::Model& before = planeFixture.context()->document().model();
        const rme::Vec3 origin = rme::worldPivot(before, planeIds.turret);
        rme::renderer::Camera cam;
        cam.setOrbit(rme::Vec3(0.0f), 12.0f, 0.0f, 0.0f);
        const float wpp = cam.worldPerPixel(origin, planeVp->height());
        QVERIFY(wpp > 0.0f);
        const float axisLenWorld = wpp * 90.0f;
        const auto quads = rme::renderer::projectPlaneHandles(
            cam, origin, rme::Mat3(1.0f), axisLenWorld, planeVp->width(), planeVp->height());
        QVERIFY(quads[0].ok);
        const rme::Vec2 quadCenter =
            (quads[0].p[0] + quads[0].p[1] + quads[0].p[2] + quads[0].p[3]) * 0.25f;
        QVERIFY(rme::renderer::pointInQuad2D(quads[0], quadCenter));
        const QPointF pressPoint(static_cast<qreal>(quadCenter.x),
                                 static_cast<qreal>(quadCenter.y));
        const QPointF dragPoint = pressPoint + QPointF(50.0, -60.0);
        sendMousePress(planeVp, pressPoint);
        QVERIFY(planeVp->isDragging());
        sendMouseMove(planeVp, dragPoint, Qt::ControlModifier);
        sendMouseRelease(planeVp, dragPoint, Qt::ControlModifier);
        QCoreApplication::processEvents();
        QVERIFY(!planeVp->isDragging());
        const rme::Vec3 delta =
            rme::worldPivot(planeFixture.context()->document().model(), planeIds.turret) - origin;
        QVERIFY(isApproxMultiple(delta.x, 1.0f, 1e-3f));
        QVERIFY(isApproxMultiple(delta.y, 1.0f, 1e-3f));
        QVERIFY(std::fabs(delta.z) < 1e-3f);
        QVERIFY(glm::length(delta) > 0.5f);
        QVERIFY(planeFixture.context()->undo());
        QCoreApplication::processEvents();
        QVERIFY(vecNear(
            rme::worldPivot(planeFixture.context()->document().model(), planeIds.turret), origin,
            1e-4f));
    }
}

void FeatureIntegrationTest::editPivotAndCollisionSnap() {
    // Edit Pivot drag with Ctrl snaps the pivot delta while keeping geometry fixed.
    {
        MainModelIds ids;
        GuiFixture f(makeMainModel(&ids));
        QVERIFY(ids.turret != rme::kInvalidPiece);
        QVERIFY(ids.barrel != rme::kInvalidPiece);
        f.context()->setSelection({ids.turret}, ids.turret);
        QCoreApplication::processEvents();
        triggerTool(f, rme::EditorTool::EditPivot);

        const rme::Model before = f.context()->document().model();
        const rme::Vec3 oldPivot = rme::worldPivot(before, ids.turret);
        const rme::Vec3 oldChildPivot = rme::worldPivot(before, ids.barrel);
        const std::vector<rme::Vec3> oldGeometry = worldVertices(before, ids.turret);
        const std::vector<rme::Vec3> oldChildGeometry = worldVertices(before, ids.barrel);

        QVERIFY(dragXAxisWithModifiers(f, oldPivot, Qt::ControlModifier));
        QVERIFY(!f.viewport()->isDragging());
        QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 1);
        const rme::Model& after = f.context()->document().model();
        const rme::Vec3 newPivot = rme::worldPivot(after, ids.turret);
        const rme::Vec3 delta = newPivot - oldPivot;
        QVERIFY2(std::fabs(delta.x - static_cast<float>(std::round(delta.x))) < 1e-3f,
                 qPrintable(QStringLiteral("pivot delta not integer: %1").arg(formatVec(delta))));
        QVERIFY(delta.x > 0.5f);
        QVERIFY(std::fabs(delta.y) < 1e-3f);
        QVERIFY(std::fabs(delta.z) < 1e-3f);
        QVERIFY(positionsNear(worldVertices(after, ids.turret), oldGeometry, 2e-3f));
        QVERIFY(positionsNear(worldVertices(after, ids.barrel), oldChildGeometry, 2e-3f));
        QVERIFY(vecNear(rme::worldPivot(after, ids.barrel), oldChildPivot, 2e-3f));

        QVERIFY(f.context()->undo());
        QCoreApplication::processEvents();
        QVERIFY(modelsEquivalent(f.context()->document().model(), before));
        QVERIFY(vecNear(rme::worldPivot(f.context()->document().model(), ids.turret), oldPivot, 1e-3f));
    }

    // Unit collision move via Move gizmo with Shift snaps to fine step.
    {
        rme::Model model = makeMainModel();
        model.unitCollision.type = rme::CollisionType::Box;
        model.unitCollision.axis = rme::Axis::Y;
        model.unitCollision.scales = rme::Vec3(1.0f, 1.0f, 1.0f);
        model.unitCollision.offsets = rme::Vec3(0.35f, 0.0f, 0.0f);
        GuiFixture f(std::move(model));
        rme::renderer::ViewportWidget* vp = f.viewport();
        QVERIFY(f.triggerAction("rmeToolMove") != nullptr);
        QCoreApplication::processEvents();
        vp->setCollisionEditTarget(rme::renderer::CollisionEditTarget::UnitCollision);
        QCOMPARE(static_cast<int>(vp->collisionEditTarget()),
                 static_cast<int>(rme::renderer::CollisionEditTarget::UnitCollision));

        const rme::Vec3 startOffset = rme::Vec3(0.35f, 0.0f, 0.0f);
        const AxisHandleGeometry handle = xAxisHandleGeometry(vp, startOffset);
        QVERIFY(handle.valid);
        sendMousePress(vp, handle.pressPoint, Qt::ShiftModifier);
        QVERIFY(vp->isDragging());
        sendMouseMove(vp, handle.dragPoint, Qt::ShiftModifier);
        sendMouseRelease(vp, handle.dragPoint, Qt::ShiftModifier);
        QCoreApplication::processEvents();
        QVERIFY(!vp->isDragging());

        const rme::Model& after = f.context()->document().model();
        const rme::Vec3 delta = after.unitCollision.offsets - startOffset;
        QVERIFY(delta.x > 0.2f);
        QVERIFY(isApproxMultiple(delta.x, 0.1f, 1e-2f));
        QVERIFY(std::fabs(delta.y) < 1e-3f);
        QVERIFY(std::fabs(delta.z) < 1e-3f);
        QVERIFY(vecNear(after.unitCollision.scales, rme::Vec3(1.0f), 1e-4f));
        QCOMPARE(static_cast<int>(after.unitCollision.type),
                 static_cast<int>(rme::CollisionType::Box));

        QVERIFY(f.context()->undo());
        QCoreApplication::processEvents();
        const rme::Model& restored = f.context()->document().model();
        QVERIFY(vecNear(restored.unitCollision.offsets, startOffset, 1e-5f));
        QVERIFY(vecNear(restored.unitCollision.scales, rme::Vec3(1.0f), 1e-5f));
    }

    // Piece collision move via Move gizmo with Shift.
    {
        MainModelIds ids;
        rme::Model model = makeMainModel(&ids);
        QVERIFY(ids.turret != rme::kInvalidPiece);
        rme::Piece* turret = model.findPiece(ids.turret);
        QVERIFY(turret != nullptr);
        turret->collision.type = rme::CollisionType::Box;
        turret->collision.axis = rme::Axis::Y;
        turret->collision.scales = rme::Vec3(1.0f, 1.0f, 1.0f);
        turret->collision.offsets = rme::Vec3(0.35f, 0.0f, 0.0f);
        GuiFixture f(std::move(model));
        rme::renderer::ViewportWidget* vp = f.viewport();
        QVERIFY(f.triggerAction("rmeToolMove") != nullptr);
        QCoreApplication::processEvents();
        vp->setCollisionEditTarget(rme::renderer::CollisionEditTarget::PieceCollision, ids.turret);
        QCOMPARE(static_cast<int>(vp->collisionEditTarget()),
                 static_cast<int>(rme::renderer::CollisionEditTarget::PieceCollision));
        QCOMPARE(vp->collisionEditPiece(), ids.turret);

        const rme::Vec3 worldOrigin = rme::worldPivot(f.context()->document().model(), ids.turret) +
                                      rme::Vec3(0.35f, 0.0f, 0.0f);
        const AxisHandleGeometry handle = xAxisHandleGeometry(vp, worldOrigin);
        QVERIFY(handle.valid);
        sendMousePress(vp, handle.pressPoint, Qt::ShiftModifier);
        QVERIFY(vp->isDragging());
        sendMouseMove(vp, handle.dragPoint, Qt::ShiftModifier);
        sendMouseRelease(vp, handle.dragPoint, Qt::ShiftModifier);
        QCoreApplication::processEvents();
        QVERIFY(!vp->isDragging());

        const rme::Piece* afterPiece = f.context()->document().model().findPiece(ids.turret);
        QVERIFY(afterPiece != nullptr);
        const rme::Vec3 delta = afterPiece->collision.offsets - rme::Vec3(0.35f, 0.0f, 0.0f);
        QVERIFY(delta.x > 0.2f);
        QVERIFY(isApproxMultiple(delta.x, 0.1f, 1e-2f));
        QVERIFY(std::fabs(delta.y) < 1e-3f);
        QVERIFY(std::fabs(delta.z) < 1e-3f);
        QVERIFY(vecNear(afterPiece->collision.scales, rme::Vec3(1.0f), 1e-4f));
        QVERIFY(f.context()->undo());
        QCoreApplication::processEvents();
        const rme::Piece* restored = f.context()->document().model().findPiece(ids.turret);
        QVERIFY(restored != nullptr);
        QVERIFY(vecNear(restored->collision.offsets, rme::Vec3(0.35f, 0.0f, 0.0f), 1e-5f));
    }
}

void FeatureIntegrationTest::toolSwitchingNeverStuckInEditPivot() {
    MainModelIds ids;
    GuiFixture f(makeMainModel(&ids));
    QVERIFY(ids.turret != rme::kInvalidPiece);
    rme::renderer::ViewportWidget* vp = f.viewport();
    f.context()->setSelection({ids.turret}, ids.turret);
    QCoreApplication::processEvents();
    triggerTool(f, rme::EditorTool::EditPivot);

    const rme::Model before = f.context()->document().model();
    const rme::Vec3 pivot = rme::worldPivot(before, ids.turret);
    const AxisHandleGeometry handle = xAxisHandleGeometry(vp, pivot);
    QVERIFY(handle.valid);
    sendMousePress(vp, handle.pressPoint);
    QVERIFY(vp->isDragging());
    sendMouseMove(vp, handle.dragPoint);
    QVERIFY(vp->isDragging());
    QVERIFY(f.context()->pivotPreviewWorld(ids.turret).has_value());

    // Switching tool while dragging cancels preview/drag without modifying the model.
    triggerTool(f, rme::EditorTool::Move);
    QVERIFY(!vp->isDragging());
    QCOMPARE(static_cast<int>(f.context()->activeTool()), static_cast<int>(rme::EditorTool::Move));
    QVERIFY(!f.context()->pivotPreviewWorld(ids.turret).has_value());
    QVERIFY(modelsEquivalent(f.context()->document().model(), before));
    QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 0);
    QVERIFY(QWidget::mouseGrabber() != vp);
    sendMouseRelease(vp, handle.dragPoint);
    QVERIFY(!vp->isDragging());
    QVERIFY(modelsEquivalent(f.context()->document().model(), before));

    // Triggering Edit Pivot again toggles back to the previous tool.
    triggerTool(f, rme::EditorTool::EditPivot);
    QCOMPARE(static_cast<int>(f.context()->activeTool()),
             static_cast<int>(rme::EditorTool::EditPivot));
    QVERIFY(toolAction(f.window(), rme::EditorTool::EditPivot)->isChecked());
    QCOMPARE(checkedToolCount(f.window()), 1);
    triggerTool(f, rme::EditorTool::EditPivot);
    QCOMPARE(static_cast<int>(f.context()->activeTool()), static_cast<int>(rme::EditorTool::Move));
    QVERIFY(toolAction(f.window(), rme::EditorTool::Move)->isChecked());
    QCOMPARE(checkedToolCount(f.window()), 1);
    QVERIFY(!vp->isDragging());

    // Select -> EditPivot -> Escape returns to Select.
    triggerTool(f, rme::EditorTool::Select);
    QCOMPARE(static_cast<int>(f.context()->activeTool()), static_cast<int>(rme::EditorTool::Select));
    triggerTool(f, rme::EditorTool::EditPivot);
    QCOMPARE(static_cast<int>(f.context()->activeTool()),
             static_cast<int>(rme::EditorTool::EditPivot));
    QAction* escape = f.action("rmeActionEscape");
    QVERIFY(escape != nullptr);
    escape->trigger();
    QCoreApplication::processEvents();
    QCOMPARE(static_cast<int>(f.context()->activeTool()), static_cast<int>(rme::EditorTool::Select));
    QVERIFY(toolAction(f.window(), rme::EditorTool::Select)->isChecked());
    QCOMPARE(checkedToolCount(f.window()), 1);

    // Cycle through all tools via actions; exactly one action checked each time.
    const rme::EditorTool cycle[] = {
        rme::EditorTool::Select,   rme::EditorTool::BoxSelect, rme::EditorTool::Move,
        rme::EditorTool::Rotate,   rme::EditorTool::Scale,     rme::EditorTool::EditPivot,
    };
    for (rme::EditorTool target : cycle) {
        triggerTool(f, target);
        QCOMPARE(static_cast<int>(f.context()->activeTool()), static_cast<int>(target));
        QCOMPARE(static_cast<int>(vp->tool()), static_cast<int>(target));
        QAction* action = toolAction(f.window(), target);
        QVERIFY(action != nullptr);
        QVERIFY(action->isChecked());
        QCOMPARE(checkedToolCount(f.window()), 1);
        QVERIFY2(f.statusLabel()->text() == expectedStatusText(target),
                 qPrintable(f.statusLabel()->text()));
        QVERIFY(!vp->isDragging());
        QVERIFY(modelsEquivalent(f.context()->document().model(), before));
        QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 0);
    }

    // Pending click/box drag in Select is cancelled by a tool switch.
    triggerTool(f, rme::EditorTool::Select);
    QCoreApplication::processEvents();
    const QPointF point = projectOrFail(vp, rme::Vec3(0.5f, 1.0f, 0.0f));
    sendMousePress(vp, point);
    QVERIFY(vp->isDragging());
    triggerTool(f, rme::EditorTool::Move);
    QVERIFY(!vp->isDragging());
    QCOMPARE(static_cast<int>(f.context()->activeTool()), static_cast<int>(rme::EditorTool::Move));
    QVERIFY(QWidget::mouseGrabber() != vp);
    sendMouseRelease(vp, point);
    QVERIFY(!vp->isDragging());
    QVERIFY(modelsEquivalent(f.context()->document().model(), before));
    QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 0);

    triggerTool(f, rme::EditorTool::Select);
    QCoreApplication::processEvents();
    sendMousePress(vp, point);
    sendMouseMove(vp, point + QPointF(60.0, 40.0));
    QVERIFY(vp->isDragging());
    triggerTool(f, rme::EditorTool::Rotate);
    QVERIFY(!vp->isDragging());
    QCOMPARE(static_cast<int>(f.context()->activeTool()), static_cast<int>(rme::EditorTool::Rotate));
    QVERIFY(QWidget::mouseGrabber() != vp);
    sendMouseRelease(vp, point + QPointF(60.0, 40.0));
    QVERIFY(!vp->isDragging());
    QVERIFY(modelsEquivalent(f.context()->document().model(), before));
    QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 0);
}

void FeatureIntegrationTest::editorSettingsDialogAndPersistence() {
    const rme::ui::EditorSettingsData original = rme::ui::loadEditorSettings();
    SettingsRestoreGuard restoreGuard{original};

    rme::ui::SettingsDialog dialog;
    QDoubleSpinBox* standardSpin =
        dialog.findChild<QDoubleSpinBox*>(QStringLiteral("rmeStandardMoveStepSpin"));
    QDoubleSpinBox* fineSpin =
        dialog.findChild<QDoubleSpinBox*>(QStringLiteral("rmeFineMoveStepSpin"));
    QDoubleSpinBox* speedSpin =
        dialog.findChild<QDoubleSpinBox*>(QStringLiteral("rmeCameraMovementSpeedSpin"));
    QDoubleSpinBox* sensitivitySpin =
        dialog.findChild<QDoubleSpinBox*>(QStringLiteral("rmeCameraMouseSensitivitySpin"));
    QDoubleSpinBox* sprintSpin =
        dialog.findChild<QDoubleSpinBox*>(QStringLiteral("rmeCameraSprintMultiplierSpin"));
    QDoubleSpinBox* precisionSpin =
        dialog.findChild<QDoubleSpinBox*>(QStringLiteral("rmeCameraPrecisionMultiplierSpin"));
    QCheckBox* invertYCheck =
        dialog.findChild<QCheckBox*>(QStringLiteral("rmeCameraInvertYCheck"));
    QDoubleSpinBox* fovSpin =
        dialog.findChild<QDoubleSpinBox*>(QStringLiteral("rmeCameraFovSpin"));
    QVERIFY(standardSpin != nullptr);
    QVERIFY(fineSpin != nullptr);
    QVERIFY(speedSpin != nullptr);
    QVERIFY(sensitivitySpin != nullptr);
    QVERIFY(sprintSpin != nullptr);
    QVERIFY(precisionSpin != nullptr);
    QVERIFY(invertYCheck != nullptr);
    QVERIFY(fovSpin != nullptr);

    QVERIFY(std::fabs(fovSpin->minimum() - 10.0) < 1e-9);
    QVERIFY(std::fabs(fovSpin->maximum() - 120.0) < 1e-9);
    QVERIFY(std::fabs(fovSpin->value() - 45.0) < 1e-9);
    QVERIFY(std::fabs(speedSpin->minimum() - 0.01) < 1e-9);
    QVERIFY(std::fabs(speedSpin->maximum() - 10000.0) < 1e-9);
    QVERIFY(std::fabs(sensitivitySpin->minimum() - 0.001) < 1e-9);
    QVERIFY(std::fabs(sensitivitySpin->maximum() - 10.0) < 1e-9);
    QVERIFY(std::fabs(sprintSpin->minimum() - 1.0) < 1e-9);
    QVERIFY(std::fabs(sprintSpin->maximum() - 100.0) < 1e-9);
    QVERIFY(std::fabs(precisionSpin->minimum() - 0.01) < 1e-9);
    QVERIFY(std::fabs(precisionSpin->maximum() - 1.0) < 1e-9);

    rme::ui::EditorSettingsData custom;
    custom.standardMoveStep = 2.5;
    custom.fineMoveStep = 0.25;
    custom.cameraMovementSpeed = 37.5;
    custom.cameraMouseSensitivity = 0.35;
    custom.cameraSprintMultiplier = 2.5;
    custom.cameraPrecisionMultiplier = 0.4;
    custom.cameraInvertY = true;
    custom.cameraFovDegrees = 62.5;
    dialog.setSettings(custom);
    rme::ui::EditorSettingsData readBack = dialog.settings();
    QVERIFY(std::fabs(readBack.standardMoveStep - 2.5) < 1e-9);
    QVERIFY(std::fabs(readBack.fineMoveStep - 0.25) < 1e-9);
    QVERIFY(std::fabs(readBack.cameraMovementSpeed - 37.5) < 1e-9);
    QVERIFY(std::fabs(readBack.cameraMouseSensitivity - 0.35) < 1e-9);
    QVERIFY(std::fabs(readBack.cameraSprintMultiplier - 2.5) < 1e-9);
    QVERIFY(std::fabs(readBack.cameraPrecisionMultiplier - 0.4) < 1e-9);
    QVERIFY(readBack.cameraInvertY);
    QVERIFY(std::fabs(readBack.cameraFovDegrees - 62.5) < 1e-9);
    QVERIFY(std::fabs(standardSpin->value() - 2.5) < 1e-9);
    QVERIFY(std::fabs(fineSpin->value() - 0.25) < 1e-9);
    QVERIFY(std::fabs(speedSpin->value() - 37.5) < 1e-9);
    QVERIFY(std::fabs(sensitivitySpin->value() - 0.35) < 1e-9);
    QVERIFY(std::fabs(sprintSpin->value() - 2.5) < 1e-9);
    QVERIFY(std::fabs(precisionSpin->value() - 0.4) < 1e-9);
    QVERIFY(invertYCheck->isChecked());
    QVERIFY(std::fabs(fovSpin->value() - 62.5) < 1e-9);

    custom.cameraInvertY = false;
    dialog.setSettings(custom);
    QVERIFY(!dialog.settings().cameraInvertY);
    QVERIFY(!invertYCheck->isChecked());
    custom.cameraInvertY = true;
    dialog.setSettings(custom);
    QVERIFY(dialog.settings().cameraInvertY);
    QVERIFY(invertYCheck->isChecked());

    rme::ui::saveEditorSettings(custom);
    const rme::ui::EditorSettingsData loaded = rme::ui::loadEditorSettings();
    QVERIFY(std::fabs(loaded.standardMoveStep - 2.5) < 1e-9);
    QVERIFY(std::fabs(loaded.fineMoveStep - 0.25) < 1e-9);
    QVERIFY(std::fabs(loaded.cameraMovementSpeed - 37.5) < 1e-9);
    QVERIFY(std::fabs(loaded.cameraMouseSensitivity - 0.35) < 1e-9);
    QVERIFY(std::fabs(loaded.cameraSprintMultiplier - 2.5) < 1e-9);
    QVERIFY(std::fabs(loaded.cameraPrecisionMultiplier - 0.4) < 1e-9);
    QVERIFY(loaded.cameraInvertY);
    QVERIFY(std::fabs(loaded.cameraFovDegrees - 62.5) < 1e-9);

    GuiFixture f(makeMainModel());
    QVERIFY(f.viewport() != nullptr);
    const rme::renderer::ViewportOptions options = f.viewport()->viewportOptions();
    QVERIFY(std::fabs(options.standardMoveStep - 2.5f) < 1e-4f);
    QVERIFY(std::fabs(options.fineMoveStep - 0.25f) < 1e-4f);
    const rme::renderer::FpsCameraSettings camera = f.viewport()->fpsCameraSettings();
    QVERIFY(std::fabs(camera.movementSpeed - 37.5f) < 1e-4f);
    QVERIFY(std::fabs(camera.mouseSensitivity - 0.35f) < 1e-4f);
    QVERIFY(std::fabs(camera.sprintMultiplier - 2.5f) < 1e-4f);
    QVERIFY(std::fabs(camera.precisionMultiplier - 0.4f) < 1e-4f);
    QVERIFY(camera.invertY);
    QVERIFY(std::fabs(f.viewport()->fovYDegrees() - 62.5f) < 1e-4f);
    QVERIFY(f.action("rmeActionSettings") != nullptr);
    QVERIFY(f.action("rmeResetCameraAction") != nullptr);
    QVERIFY(f.action("rmeResetFovAction") != nullptr);
}

void FeatureIntegrationTest::windowKeypadShortcutsAndActions() {
    MainModelIds ids;
    GuiFixture f(makeMainModel(&ids));
    f.showAndActivate();
    rme::renderer::ViewportWidget* vp = f.viewport();
    QTreeWidget* tree = f.sceneTree();
    QVERIFY(vp != nullptr);
    QVERIFY(tree != nullptr);
    QCoreApplication::processEvents();

    const QKeySequence numpad1(QKeyCombination(Qt::KeypadModifier, Qt::Key_1));
    const QKeySequence numpad3(QKeyCombination(Qt::KeypadModifier, Qt::Key_3));
    const QKeySequence numpad7(QKeyCombination(Qt::KeypadModifier, Qt::Key_7));
    const QKeySequence numpad5(QKeyCombination(Qt::KeypadModifier, Qt::Key_5));
    QVERIFY(findActionByShortcut(f.window(), numpad1) != nullptr);
    QVERIFY(findActionByShortcut(f.window(), numpad3) != nullptr);
    QVERIFY(findActionByShortcut(f.window(), numpad7) != nullptr);
    QVERIFY(findActionByShortcut(f.window(), numpad5) != nullptr);
    QVERIFY(findActionByShortcut(
                f.window(), QKeySequence(QKeyCombination(Qt::KeypadModifier | Qt::ControlModifier,
                                                         Qt::Key_1))) != nullptr);

    // Focus a non-viewport widget so window-level QAction shortcuts must fire.
    tree->setFocus(Qt::OtherFocusReason);
    QCoreApplication::processEvents();
    QVERIFY(tree->hasFocus());

    QTest::keyClick(tree, Qt::Key_1, Qt::KeypadModifier);
    QCoreApplication::processEvents();
    QVERIFY(vp->activeFixedView().has_value());
    QCOMPARE(static_cast<int>(*vp->activeFixedView()),
             static_cast<int>(rme::renderer::FixedView::PosZ));
    QVERIFY(vp->isOrthographic());

    QTest::keyClick(tree, Qt::Key_3, Qt::KeypadModifier | Qt::ControlModifier);
    QCoreApplication::processEvents();
    QVERIFY(vp->activeFixedView().has_value());
    QCOMPARE(static_cast<int>(*vp->activeFixedView()),
             static_cast<int>(rme::renderer::FixedView::NegX));

    QTest::keyClick(tree, Qt::Key_5, Qt::KeypadModifier);
    QCoreApplication::processEvents();
    QVERIFY(!vp->activeFixedView().has_value());
    QVERIFY(!vp->isOrthographic());

    QTest::keyClick(tree, Qt::Key_A);
    QCoreApplication::processEvents();
    QCOMPARE(f.context()->selection().size(), f.context()->document().model().pieces.size());
    QTest::keyClick(tree, Qt::Key_A, Qt::AltModifier);
    QCoreApplication::processEvents();
    QVERIFY(f.context()->selection().empty());
}

void FeatureIntegrationTest::renderingAppearanceAndFixedViewsSmoke() {
    MainModelIds ids;
    GuiFixture f(makeMainModel(&ids));
    QVERIFY(ids.turret != rme::kInvalidPiece);
    QVERIFY(ids.optic != rme::kInvalidPiece);
    rme::renderer::ViewportWidget* vp = f.viewport();

    QStringList glErrors;
    QObject::connect(vp, &rme::renderer::ViewportWidget::diagnosticMessage,
                     f.window(), [&glErrors](const QString& level, const QString& message) {
                         if (level == QStringLiteral("error")) glErrors << message;
                     });

    QVERIFY(f.context()->commit(QStringLiteral("Appearance smoke"), [&](rme::Model& m) {
        rme::Piece* turret = m.findPiece(ids.turret);
        rme::Piece* optic = m.findPiece(ids.optic);
        if (!turret || !optic) return false;
        turret->editorColor = rme::Vec3(0.95f, 0.2f, 0.15f);
        turret->editorOpacity = 0.45f;
        turret->editorWireframe = true;
        optic->editorColor = rme::Vec3(0.2f, 0.9f, 0.3f);
        optic->editorOpacity = 0.0f;
        return true;
    }));
    f.context()->setSelection({ids.turret}, ids.turret);
    f.showAndActivate();
    QCoreApplication::processEvents();
    vp->repaint();
    QCoreApplication::processEvents();
    if (vp->isValid()) {
        const QImage frame = vp->grabFramebuffer();
        QVERIFY(!frame.isNull());
        QVERIFY(frame.width() > 0 && frame.height() > 0);
    }

    for (const char* actionName : {"rmeFixedViewPosX", "rmeFixedViewNegY", "rmeFixedViewPosZ"}) {
        QAction* action = f.action(actionName);
        QVERIFY(action != nullptr);
        action->trigger();
        QCoreApplication::processEvents();
        vp->repaint();
        QCoreApplication::processEvents();
        if (vp->isValid()) QVERIFY(!vp->grabFramebuffer().isNull());
    }
    QVERIFY2(glErrors.isEmpty(), qPrintable(glErrors.join(QStringLiteral("; "))));
}
