#include "gui_tests.h"

#include "gui_test_support.h"

#include "app/ImportDialog.h"
#include "core/Geometry.h"
#include "core/Model.h"
#include "importers/Importers.h"
#include "scene/SceneOps.h"
#include "scene/TransformOps.h"

#include <QAction>
#include <QComboBox>
#include <QCoreApplication>
#include <QPointF>
#include <QString>
#include <QTest>
#include <QWidget>

#include <cmath>
#include <string>
#include <vector>

using namespace gui_test;

namespace {

rme::Model makeOffsetHierarchy(rme::PieceId* parentId = nullptr, rme::PieceId* childId = nullptr) {
    rme::Model model = rme::Model::makeDefault("offset_hierarchy");
    rme::Transform parentTransform;
    parentTransform.position = rme::Vec3(5.0f, 2.0f, -3.0f);
    auto parent = rme::addPiece(model, rme::kRootPieceId, "parent",
                                makeQuadMesh(-1.0f, -1.0f, 1.0f, 1.0f), parentTransform);
    rme::Transform childTransform;
    childTransform.position = rme::Vec3(2.0f, 1.0f, 0.0f);
    auto child = rme::addPiece(model, parent.ok() ? *parent : rme::kRootPieceId, "child",
                               makeQuadMesh(-0.5f, -0.5f, 0.5f, 0.5f), childTransform);
    if (!parent.ok() || !child.ok()) return rme::Model::makeDefault("broken");
    if (parentId) *parentId = *parent;
    if (childId) *childId = *child;
    return model;
}

rme::Model makeCenteredModel(rme::PieceId* pieceId = nullptr) {
    rme::Model model = rme::Model::makeDefault("centered");
    auto piece = rme::addPiece(model, rme::kRootPieceId, "quad",
                               makeQuadMesh(-1.0f, -1.0f, 1.0f, 1.0f), rme::Transform{});
    if (!piece.ok()) return rme::Model::makeDefault("broken");
    if (pieceId) *pieceId = *piece;
    return model;
}

rme::Model makeTransformedHierarchy(rme::PieceId* parentId = nullptr, rme::PieceId* childId = nullptr,
                                    rme::PieceId* markerId = nullptr) {
    rme::Model model = rme::Model::makeDefault("transformed_hierarchy");
    rme::Transform parentTransform;
    parentTransform.position = rme::Vec3(6.0f, -2.0f, 4.0f);
    parentTransform.rotation = glm::angleAxis(rme::kPi * 0.5f, rme::Vec3(0.0f, 1.0f, 0.0f));
    parentTransform.scale = rme::Vec3(1.5f, 2.0f, 1.0f);
    auto parent = rme::addPiece(model, rme::kRootPieceId, "parent",
                                makeQuadMesh(-1.0f, -1.0f, 1.0f, 1.0f), parentTransform);
    rme::Transform childTransform;
    childTransform.position = rme::Vec3(1.5f, 0.5f, -1.0f);
    auto child = rme::addPiece(model, parent.ok() ? *parent : rme::kRootPieceId, "child",
                               makeQuadMesh(-0.5f, -0.5f, 0.5f, 0.5f), childTransform);
    auto marker = rme::addMarker(model, rme::kRootPieceId, "marker", rme::Vec3(-4.0f, 3.0f, 2.0f));
    if (!parent.ok() || !child.ok() || !marker.ok()) return rme::Model::makeDefault("broken");
    if (parentId) *parentId = *parent;
    if (childId) *childId = *child;
    if (markerId) *markerId = *marker;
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

std::vector<rme::Vec3> shifted(const std::vector<rme::Vec3>& points, const rme::Vec3& delta) {
    std::vector<rme::Vec3> out;
    out.reserve(points.size());
    for (const rme::Vec3& p : points) out.push_back(p + delta);
    return out;
}

bool pivotNear(const rme::Model& model, rme::PieceId id, const rme::Vec3& expected, float eps = 1e-3f) {
    return vecNear(rme::worldPivot(model, id), expected, eps);
}

bool boundsNear(const rme::BoundingBox& a, const rme::BoundingBox& b, float eps = 1e-3f) {
    if (a.valid != b.valid) return false;
    if (!a.valid) return true;
    return vecNear(a.min, b.min, eps) && vecNear(a.max, b.max, eps);
}

} // namespace

void ModelImportUiTest::centerToOriginActionUndoRedoAndReframesCamera() {
    rme::PieceId parentId = rme::kInvalidPiece;
    rme::PieceId childId = rme::kInvalidPiece;
    GuiFixture f(makeOffsetHierarchy(&parentId, &childId));
    QVERIFY(parentId != rme::kInvalidPiece);
    QVERIFY(childId != rme::kInvalidPiece);
    rme::renderer::ViewportWidget* vp = f.viewport();
    QVERIFY(vp != nullptr);

    QAction* action = f.action("rmeModelCenterToOrigin");
    QVERIFY(action != nullptr);
    QCOMPARE(action->text(), QStringLiteral("Center to Origin"));
    QVERIFY(action->isEnabled());

    const rme::Model before = f.context()->document().model();
    const rme::BoundingBox boundsBefore = rme::modelBounds(before, true);
    QVERIFY(boundsBefore.valid);
    QVERIFY(vecNear(boundsBefore.center(), rme::Vec3(5.75f, 2.25f, -3.0f), 1e-4f));
    const rme::Vec3 delta = -boundsBefore.center();
    const rme::Vec3 parentPivotBefore = rme::worldPivot(before, parentId);
    const rme::Vec3 childPivotBefore = rme::worldPivot(before, childId);
    const std::vector<rme::Vec3> parentGeometryBefore = worldVertices(before, parentId);
    const std::vector<rme::Vec3> childGeometryBefore = worldVertices(before, childId);
    const rme::Vec3 childLocalBefore = before.findPiece(childId)->transform.position;

    action->trigger();
    QCoreApplication::processEvents();

    const rme::Model& centered = f.context()->document().model();
    const rme::BoundingBox boundsAfter = rme::modelBounds(centered, true);
    QVERIFY(boundsAfter.valid);
    QVERIFY(vecNear(boundsAfter.center(), rme::Vec3(0.0f), 1e-3f));
    QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 1);

    // Hierarchy and local transforms are preserved; world geometry/pivots shift rigidly.
    QVERIFY(centered.findPiece(parentId) != nullptr);
    QVERIFY(centered.findPiece(childId) != nullptr);
    QCOMPARE(centered.findPiece(parentId)->parent, rme::kRootPieceId);
    QCOMPARE(centered.findPiece(childId)->parent, parentId);
    QVERIFY(centered.findPiece(parentId)->children ==
            before.findPiece(parentId)->children);
    QVERIFY(vecNear(centered.findPiece(childId)->transform.position, childLocalBefore, 1e-5f));
    QVERIFY2(pivotNear(centered, parentId, parentPivotBefore + delta),
             "parent pivot must shift by centering delta");
    QVERIFY2(pivotNear(centered, childId, childPivotBefore + delta),
             "child pivot must shift by centering delta");
    QVERIFY2(positionsNear(worldVertices(centered, parentId), shifted(parentGeometryBefore, delta)),
             "parent world geometry must shift by centering delta");
    QVERIFY2(positionsNear(worldVertices(centered, childId), shifted(childGeometryBefore, delta)),
             "child world geometry must shift by centering delta");

    // The action calls frameAll(): the centered world origin must project to viewport center.
    const QPointF originPx = projectOrFail(vp, rme::Vec3(0.0f));
    const qreal centerX = static_cast<qreal>(vp->width()) * 0.5;
    const qreal centerY = static_cast<qreal>(vp->height()) * 0.5;
    QVERIFY2(std::fabs(originPx.x() - centerX) < 1.0 && std::fabs(originPx.y() - centerY) < 1.0,
             qPrintable(QStringLiteral("world origin must be centered after action: origin=(%1,%2) "
                                       "center=(%3,%4)")
                            .arg(originPx.x())
                            .arg(originPx.y())
                            .arg(centerX)
                            .arg(centerY)));

    const rme::BoundingBox centeredBounds = rme::modelBounds(centered, true);
    const float radius = centeredBounds.radiusFrom(centeredBounds.center());
    QVERIFY(radius > 0.1f);
    const QPointF radiusPx = projectOrFail(vp, rme::Vec3(radius, 0.0f, 0.0f));
    QVERIFY(radiusPx.x() > 0.0 && radiusPx.x() < static_cast<qreal>(vp->width()));
    QVERIFY(radiusPx.y() > 0.0 && radiusPx.y() < static_cast<qreal>(vp->height()));
    QVERIFY(pixelDistance(radiusPx, originPx) > 5.0);

    const rme::Model centeredSnapshot = centered;
    QVERIFY(f.context()->undo());
    QCoreApplication::processEvents();
    QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 0);
    QCOMPARE(static_cast<int>(f.context()->document().redoDepth()), 1);
    QVERIFY2(modelsEquivalent(f.context()->document().model(), before),
             "undo must restore original coordinates");
    QVERIFY(boundsNear(rme::modelBounds(f.context()->document().model(), true), boundsBefore));

    QVERIFY(f.context()->redo());
    QCoreApplication::processEvents();
    QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 1);
    QCOMPARE(static_cast<int>(f.context()->document().redoDepth()), 0);
    QVERIFY2(modelsEquivalent(f.context()->document().model(), centeredSnapshot),
             "redo must restore centered model");
    QVERIFY(vecNear(rme::modelBounds(f.context()->document().model(), true).center(),
                    rme::Vec3(0.0f), 1e-3f));
}

void ModelImportUiTest::placeOnGroundActionUndoRedo() {
    rme::PieceId parentId = rme::kInvalidPiece;
    rme::PieceId childId = rme::kInvalidPiece;
    GuiFixture f(makeOffsetHierarchy(&parentId, &childId));
    QVERIFY(parentId != rme::kInvalidPiece);
    QVERIFY(childId != rme::kInvalidPiece);

    QAction* action = f.action("rmeModelPlaceOnGround");
    QVERIFY(action != nullptr);
    QCOMPARE(action->text(), QStringLiteral("Place on Ground"));
    QVERIFY(action->isEnabled());

    const rme::Model before = f.context()->document().model();
    const rme::BoundingBox boundsBefore = rme::modelBounds(before, true);
    QVERIFY(boundsBefore.valid);
    const float heightBefore = boundsBefore.size().y;
    const rme::Vec3 delta(-boundsBefore.center().x, -boundsBefore.min.y, -boundsBefore.center().z);
    const rme::Vec3 childLocalBefore = before.findPiece(childId)->transform.position;
    const std::vector<rme::Vec3> childGeometryBefore = worldVertices(before, childId);

    action->trigger();
    QCoreApplication::processEvents();

    const rme::Model& placed = f.context()->document().model();
    const rme::BoundingBox boundsAfter = rme::modelBounds(placed, true);
    QVERIFY(boundsAfter.valid);
    QVERIFY2(std::fabs(boundsAfter.center().x) < 1e-3f, "X center must be 0");
    QVERIFY2(std::fabs(boundsAfter.center().z) < 1e-3f, "Z center must be 0");
    QVERIFY2(std::fabs(boundsAfter.min.y) < 1e-3f, "minimum Y must touch ground Y=0");
    QVERIFY(std::fabs(boundsAfter.size().y - heightBefore) < 1e-3f);
    QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 1);

    QVERIFY(placed.findPiece(parentId) != nullptr);
    QVERIFY(placed.findPiece(childId) != nullptr);
    QCOMPARE(placed.findPiece(childId)->parent, parentId);
    QVERIFY(vecNear(placed.findPiece(childId)->transform.position, childLocalBefore, 1e-5f));
    QVERIFY2(positionsNear(worldVertices(placed, childId), shifted(childGeometryBefore, delta)),
             "child world geometry must shift by ground placement delta");
    QVERIFY(pivotNear(placed, parentId, rme::worldPivot(before, parentId) + delta));
    QVERIFY(pivotNear(placed, childId, rme::worldPivot(before, childId) + delta));

    const rme::Model placedSnapshot = placed;
    QVERIFY(f.context()->undo());
    QCoreApplication::processEvents();
    QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 0);
    QCOMPARE(static_cast<int>(f.context()->document().redoDepth()), 1);
    QVERIFY2(modelsEquivalent(f.context()->document().model(), before),
             "undo must restore original placement");
    QVERIFY(boundsNear(rme::modelBounds(f.context()->document().model(), true), boundsBefore));

    QVERIFY(f.context()->redo());
    QCoreApplication::processEvents();
    QVERIFY2(modelsEquivalent(f.context()->document().model(), placedSnapshot),
             "redo must restore ground placement");
    QVERIFY(std::fabs(rme::modelBounds(f.context()->document().model(), true).min.y) < 1e-3f);
}

void ModelImportUiTest::recalcBoundsActionUndoRedo() {
    rme::Model model = makeOffsetHierarchy();
    model.s3o.mid = rme::Vec3(9.0f, 9.0f, 9.0f);
    model.s3o.radius = 99.0f;
    model.s3o.height = 77.0f;
    model.s3o.autoFit = false;
    GuiFixture f(std::move(model));

    QAction* action = f.action("rmeModelRecalculateBounds");
    QVERIFY(action != nullptr);
    QCOMPARE(action->text(), QStringLiteral("Recalculate Bounding Box"));
    QVERIFY(action->isEnabled());

    const rme::Model before = f.context()->document().model();
    const rme::BoundingBox expected = rme::modelBounds(before, true);
    QVERIFY(expected.valid);
    const rme::Vec3 expectedMid = expected.center();
    const float expectedRadius = expected.radiusFrom(expectedMid);
    const float expectedHeight = expected.size().y;

    action->trigger();
    QCoreApplication::processEvents();

    const rme::Model& recalculated = f.context()->document().model();
    QVERIFY(vecNear(recalculated.s3o.mid, expectedMid, 1e-4f));
    QVERIFY(std::fabs(recalculated.s3o.radius - expectedRadius) < 1e-4f);
    QVERIFY(std::fabs(recalculated.s3o.height - expectedHeight) < 1e-4f);
    QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 1);

    const rme::Model recalculatedSnapshot = recalculated;
    QVERIFY(f.context()->undo());
    QCoreApplication::processEvents();
    const rme::Model& undone = f.context()->document().model();
    QVERIFY(vecNear(undone.s3o.mid, rme::Vec3(9.0f, 9.0f, 9.0f), 1e-5f));
    QVERIFY(std::fabs(undone.s3o.radius - 99.0f) < 1e-5f);
    QVERIFY(std::fabs(undone.s3o.height - 77.0f) < 1e-5f);
    QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 0);

    QVERIFY(f.context()->redo());
    QCoreApplication::processEvents();
    const rme::Model& redone = f.context()->document().model();
    QVERIFY(vecNear(redone.s3o.mid, expectedMid, 1e-4f));
    QVERIFY(std::fabs(redone.s3o.radius - expectedRadius) < 1e-4f);
    QVERIFY(std::fabs(redone.s3o.height - expectedHeight) < 1e-4f);
    QVERIFY(modelsEquivalent(redone, recalculatedSnapshot));

    // Manual bounds mode: recalculate must refresh boundsOverride too.
    QVERIFY(f.context()->commit(QStringLiteral("Enable manual bounds"), [](rme::Model& m) {
        m.s3o.manualBounds = true;
        m.s3o.boundsOverride = rme::BoundingBox{};
        return true;
    }));
    QCoreApplication::processEvents();
    const rme::BoundingBox expectedManual = rme::modelBounds(f.context()->document().model(), true);
    action->trigger();
    QCoreApplication::processEvents();
    const rme::Model& manual = f.context()->document().model();
    QVERIFY(manual.s3o.manualBounds);
    QVERIFY(manual.s3o.boundsOverride.valid);
    QVERIFY(boundsNear(manual.s3o.boundsOverride, expectedManual));
}

void ModelImportUiTest::importDialogCenteringDefaultsAndOptions() {
    const QStringList centeredExtensions = {
        QStringLiteral("obj"), QStringLiteral("fbx"), QStringLiteral("stl"),
        QStringLiteral("gltf"), QStringLiteral("glb"), QStringLiteral("dae"),
        QStringLiteral("OBJ"), QStringLiteral("Fbx"),
    };
    for (const QString& extension : centeredExtensions) {
        rme::ui::ImportDialog dialog(QStringLiteral("C:/tmp/model.%1").arg(extension));
        QComboBox* combo = dialog.findChild<QComboBox*>(QStringLiteral("rmeImportCentering"));
        QVERIFY2(combo != nullptr, qPrintable(extension));
        QCOMPARE(combo->count(), 3);
        QCOMPARE(combo->currentData().toInt(),
                 static_cast<int>(rme::ImportCentering::CenterToOrigin));
        const rme::ImportOptions options = dialog.options();
        QVERIFY2(options.centering.has_value(), qPrintable(extension));
        QCOMPARE(static_cast<int>(*options.centering),
                 static_cast<int>(rme::ImportCentering::CenterToOrigin));
    }

    const QStringList keepExtensions = {QStringLiteral("s3o"), QStringLiteral("S3O")};
    for (const QString& extension : keepExtensions) {
        rme::ui::ImportDialog dialog(QStringLiteral("C:/tmp/model.%1").arg(extension));
        QComboBox* combo = dialog.findChild<QComboBox*>(QStringLiteral("rmeImportCentering"));
        QVERIFY2(combo != nullptr, qPrintable(extension));
        QCOMPARE(combo->currentData().toInt(),
                 static_cast<int>(rme::ImportCentering::KeepOriginalCoordinates));
        const rme::ImportOptions options = dialog.options();
        QVERIFY(options.centering.has_value());
        QCOMPARE(static_cast<int>(*options.centering),
                 static_cast<int>(rme::ImportCentering::KeepOriginalCoordinates));
    }

    rme::ui::ImportDialog dialog(QStringLiteral("C:/tmp/model.obj"));
    QComboBox* combo = dialog.findChild<QComboBox*>(QStringLiteral("rmeImportCentering"));
    QVERIFY(combo != nullptr);
    const int bottomIndex = combo->findData(
        static_cast<int>(rme::ImportCentering::BottomCenterToOrigin));
    QVERIFY(bottomIndex >= 0);
    combo->setCurrentIndex(bottomIndex);
    QCOMPARE(static_cast<int>(*dialog.options().centering),
             static_cast<int>(rme::ImportCentering::BottomCenterToOrigin));

    const int keepIndex = combo->findData(
        static_cast<int>(rme::ImportCentering::KeepOriginalCoordinates));
    QVERIFY(keepIndex >= 0);
    combo->setCurrentIndex(keepIndex);
    QCOMPARE(static_cast<int>(*dialog.options().centering),
             static_cast<int>(rme::ImportCentering::KeepOriginalCoordinates));

    const int centerIndex = combo->findData(
        static_cast<int>(rme::ImportCentering::CenterToOrigin));
    QVERIFY(centerIndex >= 0);
    combo->setCurrentIndex(centerIndex);
    QCOMPARE(static_cast<int>(*dialog.options().centering),
             static_cast<int>(rme::ImportCentering::CenterToOrigin));
}

void ModelImportUiTest::frameAllCentersOriginAndFitsRadius() {
    GuiFixture f(makeCenteredModel());
    rme::renderer::ViewportWidget* vp = f.viewport();
    QVERIFY(vp != nullptr);
    QVERIFY(vp->width() > 100 && vp->height() > 100);

    const rme::Model& model = f.context()->document().model();
    const rme::BoundingBox bounds = rme::modelBounds(model, true);
    QVERIFY(bounds.valid);
    QVERIFY(vecNear(bounds.center(), rme::Vec3(0.0f), 1e-4f));
    const float radius = bounds.radiusFrom(bounds.center());
    QVERIFY(radius > 0.1f);

    vp->frameAll();
    QCoreApplication::processEvents();

    const qreal centerX = static_cast<qreal>(vp->width()) * 0.5;
    const qreal centerY = static_cast<qreal>(vp->height()) * 0.5;
    const QPointF originPx = projectOrFail(vp, rme::Vec3(0.0f));
    QVERIFY2(std::fabs(originPx.x() - centerX) < 0.5 && std::fabs(originPx.y() - centerY) < 0.5,
             qPrintable(QStringLiteral("frameAll must center world origin: origin=(%1,%2) "
                                       "center=(%3,%4)")
                            .arg(originPx.x())
                            .arg(originPx.y())
                            .arg(centerX)
                            .arg(centerY)));

    const rme::Vec3 radiusPoints[] = {
        rme::Vec3(radius, 0.0f, 0.0f),
        rme::Vec3(-radius, 0.0f, 0.0f),
        rme::Vec3(0.0f, radius, 0.0f),
        rme::Vec3(0.0f, -radius, 0.0f),
    };
    for (const rme::Vec3& point : radiusPoints) {
        const QPointF px = projectOrFail(vp, point);
        QVERIFY2(px.x() > 0.0 && px.x() < static_cast<qreal>(vp->width()) &&
                     px.y() > 0.0 && px.y() < static_cast<qreal>(vp->height()),
                 qPrintable(QStringLiteral("bounds radius point outside viewport: (%1,%2)")
                                .arg(px.x())
                                .arg(px.y())));
        QVERIFY2(pixelDistance(px, originPx) > 5.0,
                 "framed model must not be vanishingly small");
    }
}

void ModelImportUiTest::firstGeometryFramesHierarchyInNaturalView() {
    rme::PieceId parentId = rme::kInvalidPiece;
    rme::PieceId childId = rme::kInvalidPiece;
    rme::PieceId markerId = rme::kInvalidPiece;
    rme::Model model = makeTransformedHierarchy(&parentId, &childId, &markerId);
    QVERIFY(parentId != rme::kInvalidPiece);
    QVERIFY(childId != rme::kInvalidPiece);
    QVERIFY(markerId != rme::kInvalidPiece);
    QCOMPARE(model.findPiece(childId)->parent, parentId);
    QVERIFY(rme::modelBounds(model, true).valid);

    GuiFixture f(std::move(model), false);
    rme::renderer::ViewportWidget* vp = f.viewport();
    QVERIFY(vp != nullptr);
    f.showAndActivate();
    vp->repaint();
    QCoreApplication::processEvents();
    QVERIFY(vp->width() > 100 && vp->height() > 100);

    const rme::BoundingBox bounds = rme::modelBounds(f.context()->document().model(), true);
    QVERIFY(bounds.valid);
    const rme::Vec3 center = bounds.center();
    QVERIFY(!vecNear(center, rme::Vec3(0.0f), 0.5f));

    const QPointF centerPx = projectOrFail(vp, center);
    const QPointF viewportCenter(static_cast<qreal>(vp->width()) * 0.5,
                                 static_cast<qreal>(vp->height()) * 0.5);
    QVERIFY2(pixelDistance(centerPx, viewportCenter) < 1.0,
             qPrintable(QStringLiteral("hierarchy center not centered: (%1,%2) vs (%3,%4)")
                            .arg(centerPx.x())
                            .arg(centerPx.y())
                            .arg(viewportCenter.x())
                            .arg(viewportCenter.y())));

    for (int i = 0; i < 8; ++i) {
        const rme::Vec3 corner((i & 1) ? bounds.max.x : bounds.min.x,
                               (i & 2) ? bounds.max.y : bounds.min.y,
                               (i & 4) ? bounds.max.z : bounds.min.z);
        const rme::renderer::ScreenPoint sp = vp->projectToScreen(corner);
        QVERIFY2(sp.visible, "hierarchy bounds corner must be in front of camera");
        QVERIFY2(sp.x > 0.0f && sp.x < static_cast<float>(vp->width()) && sp.y > 0.0f &&
                     sp.y < static_cast<float>(vp->height()),
                 qPrintable(QStringLiteral("hierarchy corner outside viewport: (%1,%2)")
                                .arg(sp.x)
                                .arg(sp.y)));
    }

    // Natural 3/4 front-right orientation: +X projects right, +Z projects left and +Y up.
    const QPointF xPx = projectOrFail(vp, center + rme::Vec3(1.0f, 0.0f, 0.0f));
    const QPointF yPx = projectOrFail(vp, center + rme::Vec3(0.0f, 1.0f, 0.0f));
    const QPointF zPx = projectOrFail(vp, center + rme::Vec3(0.0f, 0.0f, 1.0f));
    QVERIFY(xPx.x() > centerPx.x() + 0.5);
    QVERIFY(zPx.x() < centerPx.x() - 0.5);
    QVERIFY(yPx.y() < centerPx.y() - 0.5);
}

void ModelImportUiTest::frameAllFocusSelectionAndResetCamera() {
    rme::PieceId parentId = rme::kInvalidPiece;
    rme::PieceId childId = rme::kInvalidPiece;
    rme::PieceId markerId = rme::kInvalidPiece;
    GuiFixture f(makeTransformedHierarchy(&parentId, &childId, &markerId));
    QVERIFY(parentId != rme::kInvalidPiece);
    QVERIFY(childId != rme::kInvalidPiece);
    QVERIFY(markerId != rme::kInvalidPiece);
    rme::renderer::ViewportWidget* vp = f.viewport();
    QVERIFY(vp != nullptr);
    f.showAndActivate();
    vp->repaint();
    QCoreApplication::processEvents();
    const qreal vw = static_cast<qreal>(vp->width());
    const qreal vh = static_cast<qreal>(vp->height());
    QVERIFY(vw > 100.0 && vh > 100.0);
    const QPointF viewportCenter(vw * 0.5, vh * 0.5);

    auto boundsFitViewport = [vp, vw, vh](const rme::BoundingBox& b) -> bool {
        if (!b.valid) return false;
        const rme::renderer::ScreenPoint center = vp->projectToScreen(b.center());
        if (!center.visible || !std::isfinite(center.x) || !std::isfinite(center.y)) return false;
        if (std::fabs(static_cast<qreal>(center.x) - vw * 0.5) > 1.0) return false;
        if (std::fabs(static_cast<qreal>(center.y) - vh * 0.5) > 1.0) return false;
        for (int i = 0; i < 8; ++i) {
            const rme::Vec3 corner((i & 1) ? b.max.x : b.min.x,
                                   (i & 2) ? b.max.y : b.min.y,
                                   (i & 4) ? b.max.z : b.min.z);
            const rme::renderer::ScreenPoint sp = vp->projectToScreen(corner);
            if (!sp.visible || !std::isfinite(sp.x) || !std::isfinite(sp.y)) return false;
            if (!(sp.x > 0.0f && sp.x < static_cast<float>(vw) && sp.y > 0.0f &&
                  sp.y < static_cast<float>(vh))) {
                return false;
            }
        }
        return true;
    };
    auto naturalOrientation = [vp](const rme::Vec3& center) -> bool {
        const rme::renderer::ScreenPoint c = vp->projectToScreen(center);
        const rme::renderer::ScreenPoint x = vp->projectToScreen(center + rme::Vec3(1.0f, 0.0f, 0.0f));
        const rme::renderer::ScreenPoint z = vp->projectToScreen(center + rme::Vec3(0.0f, 0.0f, 1.0f));
        const rme::renderer::ScreenPoint y = vp->projectToScreen(center + rme::Vec3(0.0f, 1.0f, 0.0f));
        return c.visible && x.visible && z.visible && y.visible &&
               x.x > c.x + 0.5f && z.x < c.x - 0.5f && y.y < c.y - 0.5f;
    };
    auto screenDirection = [vp](const rme::Vec3& from, const rme::Vec3& to) -> QPointF {
        const rme::renderer::ScreenPoint a = vp->projectToScreen(from);
        const rme::renderer::ScreenPoint b = vp->projectToScreen(to);
        const qreal dx = static_cast<qreal>(b.x - a.x);
        const qreal dy = static_cast<qreal>(b.y - a.y);
        const qreal len = std::hypot(dx, dy);
        if (!(len > 1e-6)) return QPointF(0.0, 0.0);
        return QPointF(dx / len, dy / len);
    };

    const rme::Model& model = f.context()->document().model();
    const rme::BoundingBox bounds = rme::modelBounds(model, true);
    const rme::BoundingBox childBounds = rme::subtreeWorldBounds(model, childId);
    QVERIFY(bounds.valid);
    QVERIFY(childBounds.valid);

    // frameAll keeps an active fixed view and its orthographic projection.
    vp->setFixedView(rme::renderer::FixedView::PosX);
    QVERIFY(vp->activeFixedView().has_value());
    QCOMPARE(static_cast<int>(*vp->activeFixedView()),
             static_cast<int>(rme::renderer::FixedView::PosX));
    QVERIFY(vp->isOrthographic());
    vp->frameAll();
    QCoreApplication::processEvents();
    QVERIFY(vp->activeFixedView().has_value());
    QCOMPARE(static_cast<int>(*vp->activeFixedView()),
             static_cast<int>(rme::renderer::FixedView::PosX));
    QVERIFY(vp->isOrthographic());
    QVERIFY2(boundsFitViewport(bounds), "frameAll must frame the hierarchy bounds in fixed view");

    // frameAll preserves a free-camera orientation (direction of +X stays fixed).
    vp->setViewPreset(rme::renderer::ViewPreset::Top);
    QCoreApplication::processEvents();
    const rme::Vec3 center = bounds.center();
    const QPointF xBefore = screenDirection(center, center + rme::Vec3(1.0f, 0.0f, 0.0f));
    const QPointF zBefore = screenDirection(center, center + rme::Vec3(0.0f, 0.0f, 1.0f));
    vp->frameAll();
    QCoreApplication::processEvents();
    const QPointF xAfter = screenDirection(center, center + rme::Vec3(1.0f, 0.0f, 0.0f));
    const QPointF zAfter = screenDirection(center, center + rme::Vec3(0.0f, 0.0f, 1.0f));
    QVERIFY2((xBefore - xAfter).manhattanLength() < 1e-3,
             "frameAll must preserve camera orientation of +X");
    QVERIFY2((zBefore - zAfter).manhattanLength() < 1e-3,
             "frameAll must preserve camera orientation of +Z");
    QVERIFY2(boundsFitViewport(bounds), "frameAll must frame the model in Top view");

    // Reset camera restores the natural perspective 3/4 view and frames all.
    vp->setFixedView(rme::renderer::FixedView::PosZ);
    vp->setFovYDegrees(60.0f);
    vp->resetCamera();
    QCoreApplication::processEvents();
    QVERIFY(!vp->activeFixedView().has_value());
    QVERIFY(!vp->isOrthographic());
    QVERIFY(std::fabs(vp->fovYDegrees() - 60.0f) < 1e-3f);
    QVERIFY2(boundsFitViewport(bounds), "resetCamera must frame the hierarchy bounds");
    QVERIFY2(naturalOrientation(center), "resetCamera must restore natural 3/4 view");

    vp->resetFov();
    QVERIFY(std::fabs(vp->fovYDegrees() - 45.0f) < 1e-3f);

    // Frame Selected fits the selected subtree and preserves orientation.
    f.context()->setSelection({childId}, childId);
    QCoreApplication::processEvents();
    vp->setViewPreset(rme::renderer::ViewPreset::Front);
    QCoreApplication::processEvents();
    const rme::Vec3 childCenter = childBounds.center();
    const QPointF childDirBefore =
        screenDirection(childCenter, childCenter + rme::Vec3(1.0f, 0.0f, 0.0f));
    vp->focusOnSelection();
    QCoreApplication::processEvents();
    QVERIFY2(boundsFitViewport(childBounds),
             "focusOnSelection must frame the selected piece subtree bounds");
    const QPointF childDirAfter =
        screenDirection(childCenter, childCenter + rme::Vec3(1.0f, 0.0f, 0.0f));
    QVERIFY2((childDirBefore - childDirAfter).manhattanLength() < 1e-3,
             "focusOnSelection must preserve camera orientation");

    // Selected marker + geometry frames their union, not just the mesh.
    rme::BoundingBox unionBounds = childBounds;
    unionBounds.expand(rme::worldPivot(model, markerId));
    f.context()->setSelection({childId, markerId}, childId);
    QCoreApplication::processEvents();
    vp->focusOnSelection();
    QCoreApplication::processEvents();
    QVERIFY2(boundsFitViewport(unionBounds),
             "focusOnSelection must include selected empty marker pivots");

    // A marker-only selection frames the marker pivot at the viewport center.
    f.context()->setSelection({markerId}, markerId);
    QCoreApplication::processEvents();
    vp->focusOnSelection();
    QCoreApplication::processEvents();
    const QPointF markerPx = projectOrFail(vp, rme::worldPivot(model, markerId));
    QVERIFY2(pixelDistance(markerPx, viewportCenter) < 1.0,
             "focusOnSelection must center a selected marker pivot");
}

void ModelImportUiTest::firstGeometryAppearingAfterEmptyModelFramesNaturally() {
    GuiFixture f(rme::Model::makeDefault("empty"), false);
    rme::renderer::ViewportWidget* vp = f.viewport();
    QVERIFY(vp != nullptr);
    f.showAndActivate();
    vp->repaint();
    QCoreApplication::processEvents();

    rme::PieceId pieceId = rme::kInvalidPiece;
    QVERIFY(f.context()->commit(QStringLiteral("Add first piece"), [&pieceId](rme::Model& model) {
        rme::Transform transform;
        transform.position = rme::Vec3(3.0f, 2.0f, -1.0f);
        auto piece = rme::addPiece(model, rme::kRootPieceId, "late_piece",
                                   makeQuadMesh(-2.0f, -1.0f, 2.0f, 1.0f), transform);
        if (!piece.ok()) return false;
        pieceId = *piece;
        return true;
    }));
    QVERIFY(pieceId != rme::kInvalidPiece);
    QCoreApplication::processEvents();
    vp->repaint();
    QCoreApplication::processEvents();
    QVERIFY(vp->width() > 100 && vp->height() > 100);

    const rme::BoundingBox bounds = rme::modelBounds(f.context()->document().model(), true);
    QVERIFY(bounds.valid);
    const rme::Vec3 center = bounds.center();
    const QPointF centerPx = projectOrFail(vp, center);
    const QPointF viewportCenter(static_cast<qreal>(vp->width()) * 0.5,
                                 static_cast<qreal>(vp->height()) * 0.5);
    QVERIFY2(pixelDistance(centerPx, viewportCenter) < 1.0,
             "first geometry must be framed when it appears");
    for (int i = 0; i < 8; ++i) {
        const rme::Vec3 corner((i & 1) ? bounds.max.x : bounds.min.x,
                               (i & 2) ? bounds.max.y : bounds.min.y,
                               (i & 4) ? bounds.max.z : bounds.min.z);
        const rme::renderer::ScreenPoint sp = vp->projectToScreen(corner);
        QVERIFY2(sp.visible && sp.x > 0.0f && sp.x < static_cast<float>(vp->width()) &&
                     sp.y > 0.0f && sp.y < static_cast<float>(vp->height()),
                 "first geometry frame must contain hierarchy bounds");
    }
    const QPointF zPx = projectOrFail(vp, center + rme::Vec3(0.0f, 0.0f, 1.0f));
    QVERIFY2(zPx.x() < centerPx.x() - 0.5,
             "first-geometry auto-frame must use the natural 3/4 view");
}
