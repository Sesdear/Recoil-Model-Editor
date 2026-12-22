#include "gui_tests.h"

#include "gui_test_support.h"

#include "app/EditorSettings.h"
#include "app/SettingsDialog.h"
#include "core/Geometry.h"
#include "core/Transform.h"
#include "core/Validation.h"
#include "renderer/GizmoInteraction.h"
#include "renderer/RotateSnap.h"
#include "renderer/ViewportWidget.h"
#include "scene/TransformOps.h"

#include <QAction>
#include <QApplication>
#include <QCoreApplication>
#include <QDoubleSpinBox>
#include <QKeyEvent>
#include <QLabel>
#include <QPointF>
#include <QRegularExpression>
#include <QSettings>
#include <QString>
#include <QTest>

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>
#include <vector>

using namespace gui_test;

namespace {

constexpr float kSweepDegrees = 37.26f;
// Tolerance in degrees for snapped angle multiples and live-model agreement.
constexpr float kAngleTolerance = 0.02f;
constexpr float kPivotTolerance = 5e-3f;

void triggerTool(GuiFixture& fixture, rme::EditorTool tool) {
    QAction* action = toolAction(fixture.window(), tool);
    QVERIFY(action != nullptr);
    action->trigger();
    QCoreApplication::processEvents();
}

void sendKeyRelease(QWidget* widget, int key, Qt::KeyboardModifiers mods = Qt::NoModifier) {
    QKeyEvent event(QEvent::KeyRelease, key, mods);
    QApplication::sendEvent(widget, &event);
}

bool projectWorld(rme::renderer::ViewportWidget* viewport, const rme::Vec3& world, QPointF* out) {
    if (!viewport || !out) return false;
    const rme::renderer::ScreenPoint sp = viewport->projectToScreen(world);
    if (!sp.visible || !std::isfinite(sp.x) || !std::isfinite(sp.y)) return false;
    *out = QPointF(static_cast<qreal>(sp.x), static_cast<qreal>(sp.y));
    return true;
}

double pixelDistance(const QPointF& a, const QPointF& b) {
    return std::hypot(a.x() - b.x(), a.y() - b.y());
}

bool isAngleMultiple(float angleDegrees, float stepDegrees, float toleranceDegrees) {
    if (!std::isfinite(angleDegrees) || !std::isfinite(stepDegrees) || !(stepDegrees > 0.0f)) {
        return false;
    }
    const float nearest = std::round(angleDegrees / stepDegrees) * stepDegrees;
    return std::fabs(angleDegrees - nearest) <= toleranceDegrees;
}

/// Geometry of a rotation ring in screen space for the deterministic front
/// view used by these tests. The ring radius mirrors ViewportWidget's gizmo
/// layout (84 px at the gizmo origin), and points are projected through the
/// viewport itself so both perspective and orthographic cameras stay in sync.
struct RingGeometry {
    bool valid = false;
    rme::Vec3 origin{0.0f};
    rme::Mat3 basis = rme::Mat3(1.0f);
    rme::Vec3 axis{0.0f, 0.0f, 1.0f};
    QPointF pressPoint;
    QPointF dragPoint;
};

RingGeometry makeRingGeometry(rme::renderer::ViewportWidget* viewport, const rme::Model& model,
                              const std::vector<rme::PieceId>& selection, rme::PieceId active,
                              rme::RotationMode mode, bool localAxes, int axisIndex,
                              float startDegrees, float sweepDegrees) {
    RingGeometry result;
    if (!viewport || axisIndex < 0 || axisIndex > 2) return result;

    std::vector<rme::PieceId> targets;
    for (rme::PieceId id : selection) {
        if (!model.findPiece(id)) continue;
        if (std::find(targets.begin(), targets.end(), id) == targets.end()) targets.push_back(id);
    }
    if (targets.empty()) return result;
    rme::PieceId primary = active;
    if (primary == rme::kInvalidPiece ||
        std::find(targets.begin(), targets.end(), primary) == targets.end()) {
        primary = targets.front();
    }
    if (!model.findPiece(primary)) return result;

    rme::Vec3 origin(0.0f);
    if (mode == rme::RotationMode::WorldOrigin) {
        origin = rme::Vec3(0.0f);
    } else if (mode == rme::RotationMode::ActiveObject) {
        origin = rme::worldPivot(model, primary);
    } else {
        for (rme::PieceId id : targets) origin += rme::worldPivot(model, id);
        origin /= static_cast<float>(targets.size());
    }

    const rme::Mat3 basis = rme::renderer::gizmoBasisForMode(rme::worldMatrix(model, primary),
                                                             localAxes, false);
    rme::Vec3 axis = glm::normalize(basis[axisIndex]);
    rme::Vec3 u = basis[(axisIndex + 1) % 3];
    u -= axis * glm::dot(u, axis);
    const float uLen = glm::length(u);
    if (!(uLen > 1e-6f) || !std::isfinite(uLen)) return result;
    u /= uLen;
    rme::Vec3 v = glm::cross(axis, u);
    const float vLen = glm::length(v);
    if (!(vLen > 1e-6f) || !std::isfinite(vLen)) return result;
    v /= vLen;

    QPointF originPx;
    QPointF xProbePx;
    if (!projectWorld(viewport, origin, &originPx) ||
        !projectWorld(viewport, origin + rme::Vec3(1.0f, 0.0f, 0.0f), &xProbePx)) {
        return result;
    }
    const double pixelsPerWorld = pixelDistance(originPx, xProbePx);
    if (!(pixelsPerWorld > 1e-3)) return result;
    const float ringRadiusWorld = 84.0f / static_cast<float>(pixelsPerWorld);

    const float a0 = startDegrees * rme::kPi / 180.0f;
    const float a1 = (startDegrees + sweepDegrees) * rme::kPi / 180.0f;
    const rme::Vec3 pressWorld =
        origin + (u * std::cos(a0) + v * std::sin(a0)) * ringRadiusWorld;
    const rme::Vec3 dragWorld =
        origin + (u * std::cos(a1) + v * std::sin(a1)) * ringRadiusWorld;

    QPointF pressPx;
    QPointF dragPx;
    if (!projectWorld(viewport, pressWorld, &pressPx) ||
        !projectWorld(viewport, dragWorld, &dragPx)) {
        return result;
    }

    result.valid = true;
    result.origin = origin;
    result.basis = basis;
    result.axis = axis;
    result.pressPoint = pressPx;
    result.dragPoint = dragPx;
    return result;
}

bool beginRingDrag(rme::renderer::ViewportWidget* viewport, const RingGeometry& geometry,
                   Qt::KeyboardModifiers mods) {
    if (!viewport || !geometry.valid) return false;
    sendMousePress(viewport, geometry.pressPoint, mods);
    return viewport->isDragging();
}

void moveRingDrag(rme::renderer::ViewportWidget* viewport, const RingGeometry& geometry,
                  Qt::KeyboardModifiers mods) {
    sendMouseMove(viewport, geometry.dragPoint, mods);
}

void endRingDrag(rme::renderer::ViewportWidget* viewport, const RingGeometry& geometry,
                 Qt::KeyboardModifiers mods) {
    sendMouseRelease(viewport, geometry.dragPoint, mods);
    QCoreApplication::processEvents();
}

rme::Mat3 rotationBasis(const rme::Model& model, rme::PieceId id) {
    const rme::Quat q =
        rme::renderer::rotationFromMatrix(rme::worldMatrix(model, id));
    return glm::mat3_cast(q);
}

/// Signed world rotation angle of `id` from `before` to `after` projected onto
/// `worldAxis` (degrees). Uses world orientation matrices, so it works for
/// parented and pre-rotated pieces alike.
float signedRotationAngleDegrees(const rme::Model& before, const rme::Model& after,
                                 rme::PieceId id, const rme::Vec3& worldAxis) {
    const rme::Mat3 delta = rotationBasis(after, id) * glm::transpose(rotationBasis(before, id));
    rme::Vec3 axis = worldAxis;
    const float axisLen = glm::length(axis);
    if (!(axisLen > 1e-8f) || !std::isfinite(axisLen)) {
        return std::numeric_limits<float>::quiet_NaN();
    }
    axis /= axisLen;
    rme::Vec3 ref = std::fabs(axis.x) < 0.9f
                        ? glm::cross(axis, rme::Vec3(1.0f, 0.0f, 0.0f))
                        : glm::cross(axis, rme::Vec3(0.0f, 1.0f, 0.0f));
    float refLen = glm::length(ref);
    if (!(refLen > 1e-8f) || !std::isfinite(refLen)) {
        return std::numeric_limits<float>::quiet_NaN();
    }
    ref /= refLen;
    rme::Vec3 rotated = delta * ref;
    rotated -= axis * glm::dot(rotated, axis);
    refLen = glm::length(rotated);
    if (!(refLen > 1e-8f) || !std::isfinite(refLen)) {
        return std::numeric_limits<float>::quiet_NaN();
    }
    rotated /= refLen;
    const float sine = glm::dot(glm::cross(ref, rotated), axis);
    const float cosine = glm::dot(ref, rotated);
    const float angle = std::atan2(sine, cosine) * 180.0f / rme::kPi;
    return std::isfinite(angle) ? angle : std::numeric_limits<float>::quiet_NaN();
}

struct RotationAxisAngle {
    bool valid = false;
    rme::Vec3 axis{0.0f};
    float angleDegrees = 0.0f;
};

RotationAxisAngle worldRotationDelta(const rme::Model& before, const rme::Model& after,
                                     rme::PieceId id) {
    RotationAxisAngle result;
    const rme::Mat3 delta = rotationBasis(after, id) * glm::transpose(rotationBasis(before, id));
    const rme::Quat q = glm::normalize(glm::quat_cast(delta));
    if (!rme::isFinite(q)) return result;
    const rme::Vec3 v(q.x, q.y, q.z);
    const float vLen = glm::length(v);
    if (!(vLen > 1e-5f) || !std::isfinite(vLen)) return result;
    result.axis = v / vLen;
    result.angleDegrees = 2.0f * std::atan2(vLen, std::fabs(q.w)) * 180.0f / rme::kPi;
    result.valid = std::isfinite(result.angleDegrees) && std::isfinite(result.axis.x) &&
                   std::isfinite(result.axis.y) && std::isfinite(result.axis.z);
    return result;
}

bool modelTransformsFinite(const rme::Model& model) {
    for (const rme::Piece& piece : model.pieces) {
        if (!rme::isFinite(piece.transform) || !rme::isFinite(piece.restOriginLocal)) {
            return false;
        }
    }
    return true;
}

QString modelValidationErrors(const rme::Model& model) {
    const std::vector<rme::ValidationIssue> issues = rme::validateModel(model);
    if (!rme::hasValidationErrors(issues)) return QString();
    return QString::fromStdString(rme::formatValidationIssues(issues));
}

bool distancesToPointPreserved(const rme::Model& before, const rme::Model& after,
                               rme::PieceId id, const rme::Vec3& point, float tolerance) {
    const std::vector<rme::Vec3> a = worldVertices(before, id);
    const std::vector<rme::Vec3> b = worldVertices(after, id);
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        const float ra = glm::length(a[i] - point);
        const float rb = glm::length(b[i] - point);
        if (!std::isfinite(ra) || !std::isfinite(rb) || std::fabs(ra - rb) > tolerance) {
            return false;
        }
    }
    return true;
}

bool parseHudAngleDegrees(const QString& hud, float* outAbsAngle) {
    static const QRegularExpression expression(
        QStringLiteral("Угол:\\s*(-?\\d+(?:\\.\\d+)?)\\s*°"));
    const QRegularExpressionMatch match = expression.match(hud);
    if (!match.hasMatch() || !outAbsAngle) return false;
    bool ok = false;
    const double value = match.captured(1).toDouble(&ok);
    if (!ok || !std::isfinite(value)) return false;
    *outAbsAngle = static_cast<float>(std::fabs(value));
    return true;
}

bool hasRotateSnapEvent(
    const std::vector<std::pair<rme::renderer::RotateSnapMode, float>>& events,
    rme::renderer::RotateSnapMode mode, float stepDegrees) {
    for (const auto& event : events) {
        if (event.first == mode && std::fabs(event.second - stepDegrees) <= 1e-5f) {
            return true;
        }
    }
    return false;
}

bool hasNonFreeRotateSnapEvent(
    const std::vector<std::pair<rme::renderer::RotateSnapMode, float>>& events) {
    for (const auto& event : events) {
        if (event.first == rme::renderer::RotateSnapMode::Standard ||
            event.first == rme::renderer::RotateSnapMode::Fine) {
            return true;
        }
    }
    return false;
}

bool hasLabelContaining(const QObject* root, const QString& text,
                        const QString& exclusion = QString()) {
    if (!root) return false;
    for (const QLabel* label : root->findChildren<QLabel*>()) {
        if (label->text().contains(text) &&
            (exclusion.isEmpty() || !label->text().contains(exclusion))) {
            return true;
        }
    }
    return false;
}

struct SettingsRestoreGuard {
    rme::ui::EditorSettingsData original = rme::ui::loadEditorSettings();
    ~SettingsRestoreGuard() { rme::ui::saveEditorSettings(original); }
};

/// Ensures each rotation test starts from default editor snap steps regardless
/// of persisted QSettings from other GUI tests or previous runs.
struct DefaultRotationSettingsGuard {
    SettingsRestoreGuard restore;
    DefaultRotationSettingsGuard() { rme::ui::saveEditorSettings(rme::ui::EditorSettingsData{}); }
};

} // namespace

void RotationSnapTest::rotationSnapModesFreeCtrlShiftAndShiftPriority() {
    DefaultRotationSettingsGuard defaultSettingsGuard;
    MainModelIds ids;
    GuiFixture f(makeMainModel(&ids));
    QVERIFY(ids.turret != rme::kInvalidPiece);
    rme::renderer::ViewportWidget* vp = f.viewport();
    QVERIFY(vp != nullptr);
    f.context()->setSelection({ids.turret}, ids.turret);
    QCoreApplication::processEvents();
    triggerTool(f, rme::EditorTool::Rotate);
    QCOMPARE(static_cast<int>(f.context()->activeTool()),
             static_cast<int>(rme::EditorTool::Rotate));

    const rme::Model baseline = f.context()->document().model();
    const rme::Vec3 zAxis(0.0f, 0.0f, 1.0f);
    const auto makeHandle = [&]() {
        return makeRingGeometry(vp, baseline, {ids.turret}, ids.turret,
                                rme::RotationMode::IndividualOrigins, false, 2, 30.0f,
                                kSweepDegrees);
    };

    // Ctrl: standard 1.0 degree step.
    {
        const RingGeometry handle = makeHandle();
        QVERIFY(handle.valid);
        QVERIFY(beginRingDrag(vp, handle, Qt::ControlModifier));
        QCOMPARE(static_cast<int>(vp->rotateSnapMode()),
                 static_cast<int>(rme::renderer::RotateSnapMode::Standard));
        QVERIFY2(std::fabs(vp->rotateSnapStep() - 1.0f) <= 1e-5f,
                 qPrintable(QStringLiteral("Ctrl step is %1").arg(vp->rotateSnapStep())));
        moveRingDrag(vp, handle, Qt::ControlModifier);
        QVERIFY(vp->isDragging());
        endRingDrag(vp, handle, Qt::ControlModifier);
        QVERIFY(!vp->isDragging());
        QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 1);
        const rme::Model& after = f.context()->document().model();
        const float angle = signedRotationAngleDegrees(baseline, after, ids.turret, zAxis);
        QVERIFY(std::isfinite(angle));
        QVERIFY2(std::fabs(angle) > 30.0f,
                 qPrintable(QStringLiteral("unexpected Ctrl rotation angle %1").arg(angle)));
        QVERIFY2(isAngleMultiple(angle, 1.0f, kAngleTolerance),
                 qPrintable(QStringLiteral("Ctrl angle %1 is not a multiple of 1 deg").arg(angle)));
        const QString validation = modelValidationErrors(after);
        QVERIFY2(validation.isEmpty(), qPrintable(validation));
        QVERIFY(f.context()->undo());
        QCoreApplication::processEvents();
        QVERIFY2(modelsEquivalent(f.context()->document().model(), baseline),
                 "undo did not restore model after Ctrl rotate");
    }

    // Shift: fine 0.1 degree step.
    {
        const RingGeometry handle = makeHandle();
        QVERIFY(handle.valid);
        QVERIFY(beginRingDrag(vp, handle, Qt::ShiftModifier));
        QCOMPARE(static_cast<int>(vp->rotateSnapMode()),
                 static_cast<int>(rme::renderer::RotateSnapMode::Fine));
        QVERIFY(std::fabs(vp->rotateSnapStep() - 0.1f) <= 1e-5f);
        moveRingDrag(vp, handle, Qt::ShiftModifier);
        QVERIFY(vp->isDragging());
        endRingDrag(vp, handle, Qt::ShiftModifier);
        QVERIFY(!vp->isDragging());
        QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 1);
        const rme::Model& after = f.context()->document().model();
        const float angle = signedRotationAngleDegrees(baseline, after, ids.turret, zAxis);
        QVERIFY(std::isfinite(angle));
        QVERIFY(std::fabs(angle) > 30.0f);
        QVERIFY2(isAngleMultiple(angle, 0.1f, kAngleTolerance),
                 qPrintable(QStringLiteral("Shift angle %1 is not a multiple of 0.1 deg").arg(angle)));
        QVERIFY(f.context()->undo());
        QCoreApplication::processEvents();
        QVERIFY(modelsEquivalent(f.context()->document().model(), baseline));
    }

    // Ctrl+Shift: Shift has priority, fine 0.1 degree step.
    {
        const RingGeometry handle = makeHandle();
        QVERIFY(handle.valid);
        const Qt::KeyboardModifiers mods = Qt::ControlModifier | Qt::ShiftModifier;
        QVERIFY(beginRingDrag(vp, handle, mods));
        QCOMPARE(static_cast<int>(vp->rotateSnapMode()),
                 static_cast<int>(rme::renderer::RotateSnapMode::Fine));
        QVERIFY(std::fabs(vp->rotateSnapStep() - 0.1f) <= 1e-5f);
        moveRingDrag(vp, handle, mods);
        QVERIFY(vp->isDragging());
        endRingDrag(vp, handle, mods);
        QVERIFY(!vp->isDragging());
        QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 1);
        const rme::Model& after = f.context()->document().model();
        const float angle = signedRotationAngleDegrees(baseline, after, ids.turret, zAxis);
        QVERIFY(std::isfinite(angle));
        QVERIFY(std::fabs(angle) > 30.0f);
        QVERIFY2(isAngleMultiple(angle, 0.1f, kAngleTolerance),
                 qPrintable(QStringLiteral("Ctrl+Shift angle %1 is not a multiple of 0.1 deg")
                                .arg(angle)));
        QVERIFY(f.context()->undo());
        QCoreApplication::processEvents();
        QVERIFY(modelsEquivalent(f.context()->document().model(), baseline));
    }

    // No modifiers: free rotation, not forced to any snap step.
    {
        const RingGeometry handle = makeHandle();
        QVERIFY(handle.valid);
        QVERIFY(beginRingDrag(vp, handle, Qt::NoModifier));
        QCOMPARE(static_cast<int>(vp->rotateSnapMode()),
                 static_cast<int>(rme::renderer::RotateSnapMode::Free));
        QVERIFY(std::fabs(vp->rotateSnapStep()) <= 1e-6f);
        moveRingDrag(vp, handle, Qt::NoModifier);
        QVERIFY(vp->isDragging());
        endRingDrag(vp, handle, Qt::NoModifier);
        QVERIFY(!vp->isDragging());
        QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 1);
        const rme::Model& after = f.context()->document().model();
        const float angle = signedRotationAngleDegrees(baseline, after, ids.turret, zAxis);
        QVERIFY(std::isfinite(angle));
        QVERIFY2(std::fabs(std::fabs(angle) - kSweepDegrees) < 0.2f,
                 qPrintable(QStringLiteral("free angle %1 expected about %2")
                                .arg(angle)
                                .arg(kSweepDegrees)));
        QVERIFY2(!isAngleMultiple(angle, 1.0f, kAngleTolerance),
                 "free drag was unexpectedly snapped to 1 degree");
        QVERIFY2(!isAngleMultiple(angle, 0.1f, kAngleTolerance),
                 "free drag was unexpectedly snapped to 0.1 degree");
        QVERIFY(f.context()->undo());
        QCoreApplication::processEvents();
        QVERIFY(modelsEquivalent(f.context()->document().model(), baseline));
    }

    // Live Ctrl/Shift key events during an active drag without releasing mouse.
    {
        const RingGeometry handle = makeHandle();
        QVERIFY(handle.valid);
        QVERIFY(beginRingDrag(vp, handle, Qt::NoModifier));
        moveRingDrag(vp, handle, Qt::NoModifier);
        QVERIFY(vp->isDragging());
        const float freeAngle = vp->currentRotationAngleDegrees();
        QVERIFY(std::isfinite(freeAngle));
        QCOMPARE(static_cast<int>(vp->rotateSnapMode()),
                 static_cast<int>(rme::renderer::RotateSnapMode::Free));

        sendKeyPress(vp, Qt::Key_Control, Qt::ControlModifier);
        QCoreApplication::processEvents();
        QVERIFY2(vp->isDragging(), "Ctrl press must not finish the drag");
        QCOMPARE(static_cast<int>(vp->rotateSnapMode()),
                 static_cast<int>(rme::renderer::RotateSnapMode::Standard));
        QVERIFY(std::fabs(vp->rotateSnapStep() - 1.0f) <= 1e-5f);
        const float ctrlAngle = vp->currentRotationAngleDegrees();
        QVERIFY(std::isfinite(ctrlAngle));
        QVERIFY(isAngleMultiple(ctrlAngle, 1.0f, kAngleTolerance));
        QVERIFY2(std::fabs(std::fabs(ctrlAngle) - std::fabs(freeAngle)) <= 0.5f + kAngleTolerance,
                 qPrintable(QStringLiteral("Ctrl live snap jump too large: %1 -> %2")
                                .arg(freeAngle)
                                .arg(ctrlAngle)));

        sendKeyRelease(vp, Qt::Key_Control, Qt::NoModifier);
        QCoreApplication::processEvents();
        QVERIFY(vp->isDragging());
        QCOMPARE(static_cast<int>(vp->rotateSnapMode()),
                 static_cast<int>(rme::renderer::RotateSnapMode::Free));
        const float backAngle = vp->currentRotationAngleDegrees();
        QVERIFY(std::isfinite(backAngle));
        QVERIFY2(std::fabs(backAngle - freeAngle) <= 0.02f,
                 qPrintable(QStringLiteral("releasing Ctrl did not restore free angle: %1 vs %2")
                                .arg(backAngle)
                                .arg(freeAngle)));
        QVERIFY2(std::fabs(std::fabs(backAngle) - std::fabs(ctrlAngle)) <= 0.5f + kAngleTolerance,
                 "releasing Ctrl live snap jump too large");

        sendKeyPress(vp, Qt::Key_Shift, Qt::ShiftModifier);
        QCoreApplication::processEvents();
        QVERIFY(vp->isDragging());
        QCOMPARE(static_cast<int>(vp->rotateSnapMode()),
                 static_cast<int>(rme::renderer::RotateSnapMode::Fine));
        QVERIFY(std::fabs(vp->rotateSnapStep() - 0.1f) <= 1e-5f);
        const float shiftAngle = vp->currentRotationAngleDegrees();
        QVERIFY(std::isfinite(shiftAngle));
        QVERIFY(isAngleMultiple(shiftAngle, 0.1f, kAngleTolerance));
        QVERIFY2(std::fabs(std::fabs(shiftAngle) - std::fabs(backAngle)) <= 0.05f + kAngleTolerance,
                 qPrintable(QStringLiteral("Shift live snap jump too large: %1 -> %2")
                                .arg(backAngle)
                                .arg(shiftAngle)));

        sendKeyRelease(vp, Qt::Key_Shift, Qt::NoModifier);
        QCoreApplication::processEvents();
        QVERIFY(vp->isDragging());
        QCOMPARE(static_cast<int>(vp->rotateSnapMode()),
                 static_cast<int>(rme::renderer::RotateSnapMode::Free));
        const float afterShiftRelease = vp->currentRotationAngleDegrees();
        QVERIFY(std::isfinite(afterShiftRelease));
        QVERIFY2(std::fabs(afterShiftRelease - freeAngle) <= 0.02f,
                 "releasing Shift did not restore free angle");
        QVERIFY2(std::fabs(std::fabs(afterShiftRelease) - std::fabs(shiftAngle)) <=
                     0.05f + kAngleTolerance,
                 "releasing Shift live snap jump too large");

        // Ctrl while Shift is held keeps Shift priority.
        sendKeyPress(vp, Qt::Key_Shift, Qt::ShiftModifier);
        sendKeyPress(vp, Qt::Key_Control, Qt::ControlModifier | Qt::ShiftModifier);
        QCoreApplication::processEvents();
        QVERIFY(vp->isDragging());
        QCOMPARE(static_cast<int>(vp->rotateSnapMode()),
                 static_cast<int>(rme::renderer::RotateSnapMode::Fine));
        QVERIFY(std::fabs(vp->rotateSnapStep() - 0.1f) <= 1e-5f);
        const float shiftCtrlAngle = vp->currentRotationAngleDegrees();
        QVERIFY(std::isfinite(shiftCtrlAngle));
        QVERIFY(std::fabs(std::fabs(shiftCtrlAngle) - std::fabs(shiftAngle)) <= 0.02f);

        // Releasing Ctrl while Shift is held stays in Fine mode.
        sendKeyRelease(vp, Qt::Key_Control, Qt::ShiftModifier);
        QCoreApplication::processEvents();
        QVERIFY(vp->isDragging());
        QCOMPARE(static_cast<int>(vp->rotateSnapMode()),
                 static_cast<int>(rme::renderer::RotateSnapMode::Fine));
        QVERIFY(std::fabs(vp->rotateSnapStep() - 0.1f) <= 1e-5f);
        QVERIFY(std::fabs(vp->currentRotationAngleDegrees() - shiftCtrlAngle) <= 0.02f);

        // Releasing Shift afterwards returns to Free.
        sendKeyRelease(vp, Qt::Key_Shift, Qt::NoModifier);
        QCoreApplication::processEvents();
        QVERIFY(vp->isDragging());
        QCOMPARE(static_cast<int>(vp->rotateSnapMode()),
                 static_cast<int>(rme::renderer::RotateSnapMode::Free));
        const float afterBothReleased = vp->currentRotationAngleDegrees();
        QVERIFY(std::isfinite(afterBothReleased));
        QVERIFY2(std::fabs(afterBothReleased - freeAngle) <= 0.02f,
                 "free angle after Ctrl+Shift released mismatch");
        QVERIFY2(std::fabs(std::fabs(afterBothReleased) - std::fabs(shiftCtrlAngle)) <=
                     0.05f + kAngleTolerance,
                 "releasing Shift from Fine jump too large");

        // Shift held over Ctrl then releasing Shift while Ctrl remains => Standard.
        sendKeyPress(vp, Qt::Key_Control, Qt::ControlModifier);
        QCoreApplication::processEvents();
        QCOMPARE(static_cast<int>(vp->rotateSnapMode()),
                 static_cast<int>(rme::renderer::RotateSnapMode::Standard));
        const float standardAngle = vp->currentRotationAngleDegrees();
        QVERIFY(std::isfinite(standardAngle));
        QVERIFY(isAngleMultiple(standardAngle, 1.0f, kAngleTolerance));
        QVERIFY2(std::fabs(std::fabs(standardAngle) - std::fabs(afterBothReleased)) <=
                     0.5f + kAngleTolerance,
                 "Ctrl live snap jump too large after Shift release");
        sendKeyPress(vp, Qt::Key_Shift, Qt::ControlModifier | Qt::ShiftModifier);
        QCoreApplication::processEvents();
        QCOMPARE(static_cast<int>(vp->rotateSnapMode()),
                 static_cast<int>(rme::renderer::RotateSnapMode::Fine));
        const float fineAgain = vp->currentRotationAngleDegrees();
        QVERIFY(std::isfinite(fineAgain));
        QVERIFY(isAngleMultiple(fineAgain, 0.1f, kAngleTolerance));
        QVERIFY2(std::fabs(std::fabs(fineAgain) - std::fabs(standardAngle)) <=
                     0.5f + kAngleTolerance,
                 "Shift live snap jump from Standard too large");
        sendKeyRelease(vp, Qt::Key_Shift, Qt::ControlModifier);
        QCoreApplication::processEvents();
        QCOMPARE(static_cast<int>(vp->rotateSnapMode()),
                 static_cast<int>(rme::renderer::RotateSnapMode::Standard));
        const float standardAgain = vp->currentRotationAngleDegrees();
        QVERIFY(std::isfinite(standardAgain));
        QVERIFY(isAngleMultiple(standardAgain, 1.0f, kAngleTolerance));
        QVERIFY2(std::fabs(std::fabs(standardAgain) - std::fabs(fineAgain)) <=
                     0.5f + kAngleTolerance,
                 "releasing Shift while Ctrl held jump too large");

        sendKeyRelease(vp, Qt::Key_Control, Qt::NoModifier);
        QCoreApplication::processEvents();
        QVERIFY(vp->isDragging());
        QCOMPARE(static_cast<int>(vp->rotateSnapMode()),
                 static_cast<int>(rme::renderer::RotateSnapMode::Free));
        const float freeAgain = vp->currentRotationAngleDegrees();
        QVERIFY(std::isfinite(freeAgain));
        QVERIFY2(std::fabs(freeAgain - freeAngle) <= 0.02f,
                 qPrintable(QStringLiteral("free angle after modifiers released: %1 vs %2")
                                .arg(freeAgain)
                                .arg(freeAngle)));
        QVERIFY2(std::fabs(std::fabs(freeAgain) - std::fabs(standardAgain)) <=
                     0.5f + kAngleTolerance,
                 "releasing Ctrl live snap jump too large");

        endRingDrag(vp, handle, Qt::NoModifier);
        QVERIFY(!vp->isDragging());
        const rme::Model& after = f.context()->document().model();
        const float finalAngle = signedRotationAngleDegrees(baseline, after, ids.turret, zAxis);
        QVERIFY(std::isfinite(finalAngle));
        QVERIFY(std::fabs(std::fabs(finalAngle) - kSweepDegrees) < 0.2f);
        QVERIFY(f.context()->undo());
        QCoreApplication::processEvents();
        QVERIFY(modelsEquivalent(f.context()->document().model(), baseline));
    }
}

void RotationSnapTest::rotationHudAndSnapApi() {
    DefaultRotationSettingsGuard defaultSettingsGuard;
    MainModelIds ids;
    GuiFixture f(makeMainModel(&ids));
    QVERIFY(ids.turret != rme::kInvalidPiece);
    rme::renderer::ViewportWidget* vp = f.viewport();
    QVERIFY(vp != nullptr);
    f.context()->setSelection({ids.turret}, ids.turret);
    QCoreApplication::processEvents();
    triggerTool(f, rme::EditorTool::Rotate);

    const rme::Model before = f.context()->document().model();
    const rme::Vec3 zAxis(0.0f, 0.0f, 1.0f);
    const RingGeometry handle =
        makeRingGeometry(vp, before, {ids.turret}, ids.turret,
                         rme::RotationMode::IndividualOrigins, false, 2, 30.0f, kSweepDegrees);
    QVERIFY(handle.valid);

    std::vector<std::pair<rme::renderer::RotateSnapMode, float>> snapEvents;
    QObject::connect(vp, &rme::renderer::ViewportWidget::rotateSnapChanged, vp,
                     [&snapEvents](rme::renderer::RotateSnapMode mode, float step) {
                         snapEvents.emplace_back(mode, step);
                     });

    QVERIFY(vp->rotationHudText().isEmpty());
    QVERIFY(std::fabs(vp->rotateSnapStep()) <= 1e-6f);
    QCOMPARE(static_cast<int>(vp->rotateSnapMode()),
             static_cast<int>(rme::renderer::RotateSnapMode::Free));

    QVERIFY(beginRingDrag(vp, handle, Qt::NoModifier));
    moveRingDrag(vp, handle, Qt::NoModifier);
    QVERIFY(vp->isDragging());
    QCOMPARE(static_cast<int>(vp->rotateSnapMode()),
             static_cast<int>(rme::renderer::RotateSnapMode::Free));
    QVERIFY(std::fabs(vp->rotateSnapStep()) <= 1e-6f);
    const float freeAngle = vp->currentRotationAngleDegrees();
    QVERIFY(std::isfinite(freeAngle));
    QVERIFY(std::fabs(std::fabs(freeAngle) - kSweepDegrees) < 0.2f);
    QString hud = vp->rotationHudText();
    QVERIFY2(hud.contains(QStringLiteral("Угол:")), qPrintable(hud));
    QVERIFY2(hud.contains(QStringLiteral("Шаг: свободно")), qPrintable(hud));
    float hudAngle = 0.0f;
    QVERIFY2(parseHudAngleDegrees(hud, &hudAngle), qPrintable(hud));
    QVERIFY2(std::fabs(hudAngle - std::fabs(freeAngle)) <= 0.05f,
             qPrintable(QStringLiteral("HUD angle %1 does not match API angle %2")
                            .arg(hudAngle)
                            .arg(freeAngle)));

    // Live Ctrl key: Standard mode, API, HUD and signal update without finishing.
    snapEvents.clear();
    sendKeyPress(vp, Qt::Key_Control, Qt::ControlModifier);
    QCoreApplication::processEvents();
    QVERIFY(vp->isDragging());
    QCOMPARE(static_cast<int>(vp->rotateSnapMode()),
             static_cast<int>(rme::renderer::RotateSnapMode::Standard));
    QVERIFY2(std::fabs(vp->rotateSnapStep() - 1.0f) <= 1e-5f,
             qPrintable(QStringLiteral("Live Ctrl step is %1").arg(vp->rotateSnapStep())));
    QVERIFY2(hasRotateSnapEvent(snapEvents, rme::renderer::RotateSnapMode::Standard, 1.0f),
             "rotateSnapChanged did not emit Standard/1.0");
    const float ctrlAngle = vp->currentRotationAngleDegrees();
    QVERIFY(std::isfinite(ctrlAngle));
    QVERIFY(isAngleMultiple(ctrlAngle, 1.0f, kAngleTolerance));
    hud = vp->rotationHudText();
    QVERIFY2(hud.contains(QStringLiteral("Угол:")), qPrintable(hud));
    QVERIFY2(hud.contains(QStringLiteral("Шаг: 1.0° (Ctrl)")), qPrintable(hud));
    QVERIFY2(parseHudAngleDegrees(hud, &hudAngle), qPrintable(hud));
    QVERIFY(std::fabs(hudAngle - std::fabs(ctrlAngle)) <= 0.05f);

    sendKeyRelease(vp, Qt::Key_Control, Qt::NoModifier);
    QCoreApplication::processEvents();
    QCOMPARE(static_cast<int>(vp->rotateSnapMode()),
             static_cast<int>(rme::renderer::RotateSnapMode::Free));
    QVERIFY(std::fabs(vp->rotateSnapStep()) <= 1e-6f);
    QVERIFY(vp->rotationHudText().contains(QStringLiteral("Шаг: свободно")));

    // Live Shift key: Fine mode, API, HUD and signal update.
    snapEvents.clear();
    sendKeyPress(vp, Qt::Key_Shift, Qt::ShiftModifier);
    QCoreApplication::processEvents();
    QVERIFY(vp->isDragging());
    QCOMPARE(static_cast<int>(vp->rotateSnapMode()),
             static_cast<int>(rme::renderer::RotateSnapMode::Fine));
    QVERIFY(std::fabs(vp->rotateSnapStep() - 0.1f) <= 1e-5f);
    QVERIFY2(hasRotateSnapEvent(snapEvents, rme::renderer::RotateSnapMode::Fine, 0.1f),
             "rotateSnapChanged did not emit Fine/0.1");
    const float shiftAngle = vp->currentRotationAngleDegrees();
    QVERIFY(std::isfinite(shiftAngle));
    QVERIFY(isAngleMultiple(shiftAngle, 0.1f, kAngleTolerance));
    hud = vp->rotationHudText();
    QVERIFY2(hud.contains(QStringLiteral("Шаг: 0.1° (Shift)")), qPrintable(hud));
    QVERIFY2(parseHudAngleDegrees(hud, &hudAngle), qPrintable(hud));
    QVERIFY(std::fabs(hudAngle - std::fabs(shiftAngle)) <= 0.05f);

    // Ctrl+Shift keeps Shift priority in HUD/API.
    sendKeyPress(vp, Qt::Key_Control, Qt::ControlModifier | Qt::ShiftModifier);
    QCoreApplication::processEvents();
    QCOMPARE(static_cast<int>(vp->rotateSnapMode()),
             static_cast<int>(rme::renderer::RotateSnapMode::Fine));
    QVERIFY(std::fabs(vp->rotateSnapStep() - 0.1f) <= 1e-5f);
    QVERIFY(vp->rotationHudText().contains(QStringLiteral("Шаг: 0.1° (Shift)")));

    sendKeyRelease(vp, Qt::Key_Control, Qt::ShiftModifier);
    sendKeyRelease(vp, Qt::Key_Shift, Qt::NoModifier);
    QCoreApplication::processEvents();
    QCOMPARE(static_cast<int>(vp->rotateSnapMode()),
             static_cast<int>(rme::renderer::RotateSnapMode::Free));

    // Commit a snapped rotation; live angle must match the committed model.
    sendKeyPress(vp, Qt::Key_Control, Qt::ControlModifier);
    QCoreApplication::processEvents();
    const float liveAngle = vp->currentRotationAngleDegrees();
    QVERIFY(std::isfinite(liveAngle));
    QVERIFY(isAngleMultiple(liveAngle, 1.0f, kAngleTolerance));
    sendMouseRelease(vp, handle.dragPoint, Qt::ControlModifier);
    QCoreApplication::processEvents();
    QVERIFY(!vp->isDragging());
    QVERIFY2(vp->rotationHudText().isEmpty(), "HUD must clear after release");
    QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 1);
    const rme::Model& rotated = f.context()->document().model();
    const float committedAngle =
        signedRotationAngleDegrees(before, rotated, ids.turret, zAxis);
    QVERIFY(std::isfinite(committedAngle));
    QVERIFY2(std::fabs(committedAngle - liveAngle) <= 0.05f,
             qPrintable(QStringLiteral("committed angle %1 differs from live %2")
                            .arg(committedAngle)
                            .arg(liveAngle)));
    QVERIFY(f.context()->undo());
    QCoreApplication::processEvents();
    QVERIFY(modelsEquivalent(f.context()->document().model(), before));
    sendKeyRelease(vp, Qt::Key_Control, Qt::NoModifier);
    QCoreApplication::processEvents();
    QCOMPARE(static_cast<int>(vp->rotateSnapMode()),
             static_cast<int>(rme::renderer::RotateSnapMode::Free));
    QVERIFY(std::fabs(vp->rotateSnapStep()) <= 1e-6f);

    // Cancel via Escape clears HUD and leaves the model untouched.
    QVERIFY(beginRingDrag(vp, handle, Qt::ShiftModifier));
    moveRingDrag(vp, handle, Qt::ShiftModifier);
    QVERIFY(vp->isDragging());
    QVERIFY(vp->rotationHudText().contains(QStringLiteral("Шаг: 0.1° (Shift)")));
    sendKeyPress(vp, Qt::Key_Escape, Qt::NoModifier);
    QCoreApplication::processEvents();
    QVERIFY(!vp->isDragging());
    QVERIFY2(vp->rotationHudText().isEmpty(), "HUD must clear after cancel");
    QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 0);
    QVERIFY(modelsEquivalent(f.context()->document().model(), before));
    sendMouseRelease(vp, handle.dragPoint, Qt::NoModifier);
    sendKeyRelease(vp, Qt::Key_Shift, Qt::NoModifier);
    QCoreApplication::processEvents();
    QCOMPARE(static_cast<int>(vp->rotateSnapMode()),
             static_cast<int>(rme::renderer::RotateSnapMode::Free));
    QVERIFY(vp->rotationHudText().isEmpty());
}

void RotationSnapTest::rotationAllModesMultiSelection() {
    DefaultRotationSettingsGuard defaultSettingsGuard;
    const rme::RotationMode modes[4] = {
        rme::RotationMode::IndividualOrigins,
        rme::RotationMode::MedianPoint,
        rme::RotationMode::ActiveObject,
        rme::RotationMode::WorldOrigin,
    };
    const rme::Vec3 zAxis(0.0f, 0.0f, 1.0f);
    std::vector<rme::Model> results;
    results.reserve(4);

    for (int modeIndex = 0; modeIndex < 4; ++modeIndex) {
        MainModelIds ids;
        GuiFixture f(makeMainModel(&ids));
        QVERIFY(ids.turret != rme::kInvalidPiece);
        QVERIFY(ids.optic != rme::kInvalidPiece);
        QVERIFY(ids.barrel != rme::kInvalidPiece);
        rme::renderer::ViewportWidget* vp = f.viewport();
        QVERIFY(vp != nullptr);
        f.context()->setSelection({ids.turret, ids.optic}, ids.optic);
        QCoreApplication::processEvents();
        QCOMPARE(static_cast<int>(f.context()->selection().size()), 2);
        triggerTool(f, rme::EditorTool::Rotate);

        const QByteArray actionName =
            QStringLiteral("rmeRotationMode%1").arg(modeIndex).toLatin1();
        QAction* modeAction = f.action(actionName.constData());
        QVERIFY2(modeAction != nullptr, actionName.constData());
        modeAction->trigger();
        QCoreApplication::processEvents();
        QCOMPARE(static_cast<int>(vp->rotationMode()), static_cast<int>(modes[modeIndex]));

        const rme::Model before = f.context()->document().model();
        const rme::Vec3 turretPivot0 = rme::worldPivot(before, ids.turret);
        const rme::Vec3 opticPivot0 = rme::worldPivot(before, ids.optic);
        const rme::Vec3 barrelPivot0 = rme::worldPivot(before, ids.barrel);

        const RingGeometry handle =
            makeRingGeometry(vp, before, {ids.turret, ids.optic}, ids.optic, modes[modeIndex],
                             false, 2, 30.0f, kSweepDegrees);
        QVERIFY(handle.valid);
        QVERIFY2(beginRingDrag(vp, handle, Qt::ControlModifier),
                 "Ctrl press missed rotation ring");
        QCOMPARE(static_cast<int>(vp->rotateSnapMode()),
                 static_cast<int>(rme::renderer::RotateSnapMode::Standard));
        moveRingDrag(vp, handle, Qt::ControlModifier);
        QVERIFY(vp->isDragging());
        endRingDrag(vp, handle, Qt::ControlModifier);
        QVERIFY(!vp->isDragging());
        QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 1);

        const rme::Model after = f.context()->document().model();
        const float turretAngle =
            signedRotationAngleDegrees(before, after, ids.turret, zAxis);
        const float opticAngle =
            signedRotationAngleDegrees(before, after, ids.optic, zAxis);
        QVERIFY(std::isfinite(turretAngle));
        QVERIFY(std::isfinite(opticAngle));
        QVERIFY(std::fabs(turretAngle) > 30.0f);
        QVERIFY(std::fabs(opticAngle) > 30.0f);
        QVERIFY(isAngleMultiple(turretAngle, 1.0f, kAngleTolerance));
        QVERIFY(isAngleMultiple(opticAngle, 1.0f, kAngleTolerance));
        QVERIFY(std::fabs(std::fabs(turretAngle) - std::fabs(opticAngle)) <= 0.05f);
        QVERIFY(modelTransformsFinite(after));
        const QString validation = modelValidationErrors(after);
        QVERIFY2(validation.isEmpty(), qPrintable(validation));

        const rme::Vec3 turretPivot1 = rme::worldPivot(after, ids.turret);
        const rme::Vec3 opticPivot1 = rme::worldPivot(after, ids.optic);
        const rme::Vec3 barrelPivot1 = rme::worldPivot(after, ids.barrel);
        const std::vector<rme::Vec3> turretVerts0 = worldVertices(before, ids.turret);
        const std::vector<rme::Vec3> opticVerts0 = worldVertices(before, ids.optic);

        if (modes[modeIndex] == rme::RotationMode::IndividualOrigins) {
            QVERIFY2(vecNear(turretPivot1, turretPivot0, kPivotTolerance),
                     "IndividualOrigins moved turret pivot");
            QVERIFY2(vecNear(opticPivot1, opticPivot0, kPivotTolerance),
                     "IndividualOrigins moved optic pivot");
            QVERIFY(distancesToPointPreserved(before, after, ids.turret, turretPivot0,
                                              kPivotTolerance));
            QVERIFY(distancesToPointPreserved(before, after, ids.optic, opticPivot0,
                                              kPivotTolerance));
            QVERIFY(!positionsNear(worldVertices(after, ids.turret), turretVerts0, 1e-3f));
            QVERIFY(!positionsNear(worldVertices(after, ids.optic), opticVerts0, 1e-3f));
            QVERIFY(std::fabs(glm::length(barrelPivot1 - turretPivot0) -
                              glm::length(barrelPivot0 - turretPivot0)) <= kPivotTolerance);
            QVERIFY(!vecNear(barrelPivot1, barrelPivot0, 1e-2f));
        } else if (modes[modeIndex] == rme::RotationMode::MedianPoint) {
            const rme::Vec3 median = (turretPivot0 + opticPivot0) * 0.5f;
            QVERIFY(std::fabs(glm::length(turretPivot1 - median) -
                              glm::length(turretPivot0 - median)) <= kPivotTolerance);
            QVERIFY(std::fabs(glm::length(opticPivot1 - median) -
                              glm::length(opticPivot0 - median)) <= kPivotTolerance);
            QVERIFY(!vecNear(turretPivot1, turretPivot0, 1e-2f));
            QVERIFY(!vecNear(opticPivot1, opticPivot0, 1e-2f));
            QVERIFY(distancesToPointPreserved(before, after, ids.turret, median,
                                              kPivotTolerance));
            QVERIFY(distancesToPointPreserved(before, after, ids.optic, median,
                                              kPivotTolerance));
        } else if (modes[modeIndex] == rme::RotationMode::ActiveObject) {
            QVERIFY2(vecNear(opticPivot1, opticPivot0, kPivotTolerance),
                     "ActiveObject moved active piece pivot");
            QVERIFY(std::fabs(glm::length(turretPivot1 - opticPivot0) -
                              glm::length(turretPivot0 - opticPivot0)) <= kPivotTolerance);
            QVERIFY(!vecNear(turretPivot1, turretPivot0, 1e-2f));
            QVERIFY(distancesToPointPreserved(before, after, ids.optic, opticPivot0,
                                              kPivotTolerance));
            QVERIFY(distancesToPointPreserved(before, after, ids.turret, opticPivot0,
                                              kPivotTolerance));
            QVERIFY(!positionsNear(worldVertices(after, ids.turret), turretVerts0, 1e-3f));
        } else {
            const rme::Vec3 worldOrigin(0.0f);
            QVERIFY(std::fabs(glm::length(turretPivot1) - glm::length(turretPivot0)) <=
                    kPivotTolerance);
            QVERIFY(std::fabs(glm::length(opticPivot1) - glm::length(opticPivot0)) <=
                    kPivotTolerance);
            QVERIFY(!vecNear(turretPivot1, turretPivot0, 1e-2f));
            QVERIFY(!vecNear(opticPivot1, opticPivot0, 1e-2f));
            QVERIFY(distancesToPointPreserved(before, after, ids.turret, worldOrigin,
                                              kPivotTolerance));
            QVERIFY(distancesToPointPreserved(before, after, ids.optic, worldOrigin,
                                              kPivotTolerance));
        }

        results.push_back(after);
        QVERIFY(f.context()->undo());
        QCoreApplication::processEvents();
        QVERIFY2(modelsEquivalent(f.context()->document().model(), before),
                 "undo did not restore multi-selection rotation");
        QVERIFY(f.context()->redo());
        QCoreApplication::processEvents();
        QVERIFY2(modelsEquivalent(f.context()->document().model(), after),
                 "redo did not restore multi-selection rotation");
    }

    for (size_t i = 0; i < results.size(); ++i) {
        for (size_t j = i + 1; j < results.size(); ++j) {
            QVERIFY2(!modelsEquivalent(results[i], results[j]),
                     qPrintable(QStringLiteral("rotation modes %1 and %2 produced identical results")
                                    .arg(i)
                                    .arg(j)));
        }
    }
}

void RotationSnapTest::rotationIndividualPivotPoints() {
    DefaultRotationSettingsGuard defaultSettingsGuard;
    MainModelIds ids;
    GuiFixture f(makeMainModel(&ids));
    QVERIFY(ids.turret != rme::kInvalidPiece);
    QVERIFY(ids.optic != rme::kInvalidPiece);
    rme::renderer::ViewportWidget* vp = f.viewport();
    QVERIFY(vp != nullptr);

    const rme::Model original = f.context()->document().model();
    const std::vector<rme::Vec3> turretGeometry0 = worldVertices(original, ids.turret);
    const std::vector<rme::Vec3> opticGeometry0 = worldVertices(original, ids.optic);
    const rme::Vec3 customTurretPivot(0.6f, 1.35f, 0.2f);
    const rme::Vec3 customOpticPivot(-1.4f, 1.1f, 0.35f);

    QVERIFY(f.context()->commit(QStringLiteral("Set individual pivots"), [&](rme::Model& m) {
        return rme::setWorldPivotKeepGeometry(m, ids.turret, customTurretPivot) &&
               rme::setWorldPivotKeepGeometry(m, ids.optic, customOpticPivot);
    }));
    QCoreApplication::processEvents();

    const rme::Model preRotation = f.context()->document().model();
    QVERIFY(vecNear(rme::worldPivot(preRotation, ids.turret), customTurretPivot, 2e-3f));
    QVERIFY(vecNear(rme::worldPivot(preRotation, ids.optic), customOpticPivot, 2e-3f));
    QVERIFY(positionsNear(worldVertices(preRotation, ids.turret), turretGeometry0, 2e-3f));
    QVERIFY(positionsNear(worldVertices(preRotation, ids.optic), opticGeometry0, 2e-3f));
    QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 1);

    f.context()->setSelection({ids.turret, ids.optic}, ids.optic);
    QCoreApplication::processEvents();
    triggerTool(f, rme::EditorTool::Rotate);
    QAction* modeAction = f.action("rmeRotationMode0");
    QVERIFY(modeAction != nullptr);
    modeAction->trigger();
    QCoreApplication::processEvents();
    QCOMPARE(static_cast<int>(vp->rotationMode()),
             static_cast<int>(rme::RotationMode::IndividualOrigins));

    const rme::Vec3 zAxis(0.0f, 0.0f, 1.0f);
    const auto makeHandle = [&](const rme::Model& model) {
        return makeRingGeometry(vp, model, {ids.turret, ids.optic}, ids.optic,
                                rme::RotationMode::IndividualOrigins, false, 2, 30.0f,
                                kSweepDegrees);
    };

    // Ctrl rotation around the custom individual pivots.
    {
        const rme::Model before = f.context()->document().model();
        const rme::Vec3 turretPivot = rme::worldPivot(before, ids.turret);
        const rme::Vec3 opticPivot = rme::worldPivot(before, ids.optic);
        const std::vector<rme::Vec3> turretVerts = worldVertices(before, ids.turret);
        const std::vector<rme::Vec3> opticVerts = worldVertices(before, ids.optic);
        const RingGeometry handle = makeHandle(before);
        QVERIFY(handle.valid);
        QVERIFY(beginRingDrag(vp, handle, Qt::ControlModifier));
        moveRingDrag(vp, handle, Qt::ControlModifier);
        QVERIFY(vp->isDragging());
        endRingDrag(vp, handle, Qt::ControlModifier);
        QVERIFY(!vp->isDragging());
        QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 2);

        const rme::Model after = f.context()->document().model();
        QVERIFY(vecNear(rme::worldPivot(after, ids.turret), turretPivot, kPivotTolerance));
        QVERIFY(vecNear(rme::worldPivot(after, ids.optic), opticPivot, kPivotTolerance));
        QVERIFY(distancesToPointPreserved(before, after, ids.turret, turretPivot,
                                          kPivotTolerance));
        QVERIFY(distancesToPointPreserved(before, after, ids.optic, opticPivot,
                                          kPivotTolerance));
        QVERIFY(!positionsNear(worldVertices(after, ids.turret), turretVerts, 1e-3f));
        QVERIFY(!positionsNear(worldVertices(after, ids.optic), opticVerts, 1e-3f));
        const float turretAngle =
            signedRotationAngleDegrees(before, after, ids.turret, zAxis);
        const float opticAngle =
            signedRotationAngleDegrees(before, after, ids.optic, zAxis);
        QVERIFY(std::isfinite(turretAngle));
        QVERIFY(std::isfinite(opticAngle));
        QVERIFY(std::fabs(turretAngle) > 30.0f);
        QVERIFY(isAngleMultiple(turretAngle, 1.0f, kAngleTolerance));
        QVERIFY(isAngleMultiple(opticAngle, 1.0f, kAngleTolerance));
        QVERIFY(modelTransformsFinite(after));
        const QString validation = modelValidationErrors(after);
        QVERIFY2(validation.isEmpty(), qPrintable(validation));

        QVERIFY(f.context()->undo());
        QCoreApplication::processEvents();
        QVERIFY2(modelsEquivalent(f.context()->document().model(), preRotation),
                 "undo did not restore individual pivots before Ctrl rotate");
        QVERIFY(f.context()->redo());
        QCoreApplication::processEvents();
        QVERIFY2(modelsEquivalent(f.context()->document().model(), after),
                 "redo did not restore individual pivots after Ctrl rotate");
        QVERIFY(f.context()->undo());
        QCoreApplication::processEvents();
        QVERIFY(modelsEquivalent(f.context()->document().model(), preRotation));
    }

    // Shift fine rotation around the same individual pivots.
    {
        const rme::Model before = f.context()->document().model();
        const rme::Vec3 turretPivot = rme::worldPivot(before, ids.turret);
        const rme::Vec3 opticPivot = rme::worldPivot(before, ids.optic);
        const std::vector<rme::Vec3> turretVerts = worldVertices(before, ids.turret);
        const std::vector<rme::Vec3> opticVerts = worldVertices(before, ids.optic);
        const RingGeometry handle = makeHandle(before);
        QVERIFY(handle.valid);
        QVERIFY(beginRingDrag(vp, handle, Qt::ShiftModifier));
        QCOMPARE(static_cast<int>(vp->rotateSnapMode()),
                 static_cast<int>(rme::renderer::RotateSnapMode::Fine));
        moveRingDrag(vp, handle, Qt::ShiftModifier);
        QVERIFY(vp->isDragging());
        endRingDrag(vp, handle, Qt::ShiftModifier);
        QVERIFY(!vp->isDragging());
        QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 2);

        const rme::Model after = f.context()->document().model();
        QVERIFY(vecNear(rme::worldPivot(after, ids.turret), turretPivot, kPivotTolerance));
        QVERIFY(vecNear(rme::worldPivot(after, ids.optic), opticPivot, kPivotTolerance));
        QVERIFY(distancesToPointPreserved(before, after, ids.turret, turretPivot,
                                          kPivotTolerance));
        QVERIFY(distancesToPointPreserved(before, after, ids.optic, opticPivot,
                                          kPivotTolerance));
        QVERIFY(!positionsNear(worldVertices(after, ids.turret), turretVerts, 1e-3f));
        QVERIFY(!positionsNear(worldVertices(after, ids.optic), opticVerts, 1e-3f));
        const float turretAngle =
            signedRotationAngleDegrees(before, after, ids.turret, zAxis);
        const float opticAngle =
            signedRotationAngleDegrees(before, after, ids.optic, zAxis);
        QVERIFY(std::isfinite(turretAngle));
        QVERIFY(std::isfinite(opticAngle));
        QVERIFY(std::fabs(turretAngle) > 30.0f);
        QVERIFY2(isAngleMultiple(turretAngle, 0.1f, kAngleTolerance),
                 qPrintable(QStringLiteral("turret fine angle %1 is not a multiple of 0.1")
                                .arg(turretAngle)));
        QVERIFY2(isAngleMultiple(opticAngle, 0.1f, kAngleTolerance),
                 qPrintable(QStringLiteral("optic fine angle %1 is not a multiple of 0.1")
                                .arg(opticAngle)));
        QVERIFY(modelTransformsFinite(after));
        const QString validation = modelValidationErrors(after);
        QVERIFY2(validation.isEmpty(), qPrintable(validation));

        QVERIFY(f.context()->undo());
        QCoreApplication::processEvents();
        QVERIFY(modelsEquivalent(f.context()->document().model(), preRotation));
        QVERIFY(f.context()->redo());
        QCoreApplication::processEvents();
        QVERIFY(modelsEquivalent(f.context()->document().model(), after));
    }
}

void RotationSnapTest::rotationLocalAndGlobalAxes() {
    DefaultRotationSettingsGuard defaultSettingsGuard;
    MainModelIds ids;
    GuiFixture f(makeMainModel(&ids));
    QVERIFY(ids.turret != rme::kInvalidPiece);
    rme::renderer::ViewportWidget* vp = f.viewport();
    QVERIFY(vp != nullptr);

    QVERIFY(f.context()->commit(QStringLiteral("Pre-rotate turret"), [&](rme::Model& m) {
        return rme::setPieceRotationEuler(m, ids.turret, rme::Vec3(0.0f, 60.0f, 0.0f));
    }));
    QCoreApplication::processEvents();
    const size_t undoBaseline = f.context()->document().undoDepth();

    f.context()->setSelection({ids.turret}, ids.turret);
    QCoreApplication::processEvents();
    triggerTool(f, rme::EditorTool::Rotate);

    const rme::Vec3 zAxis(0.0f, 0.0f, 1.0f);

    // Local axes: pre-rotated local X ring is a visible ellipse in front view.
    QAction* localAction = f.action("rmeGizmoLocalAction");
    QVERIFY(localAction != nullptr);
    if (!localAction->isChecked()) localAction->trigger();
    QCoreApplication::processEvents();
    QVERIFY(localAction->isChecked());
    QVERIFY(vp->gizmoLocal());

    const rme::Model beforeLocal = f.context()->document().model();
    const rme::Mat3 localBasis = rme::renderer::gizmoBasisForMode(
        rme::worldMatrix(beforeLocal, ids.turret), true, false);
    const rme::Vec3 localX = glm::normalize(localBasis[0]);
    QVERIFY2(glm::length(glm::cross(localX, zAxis)) > 0.1f,
             "pre-rotated piece local axis must differ from global axes");

    const RingGeometry localHandle =
        makeRingGeometry(vp, beforeLocal, {ids.turret}, ids.turret,
                         rme::RotationMode::IndividualOrigins, true, 0, 60.0f, kSweepDegrees);
    QVERIFY(localHandle.valid);
    QVERIFY2(beginRingDrag(vp, localHandle, Qt::ControlModifier),
             "press missed the local-axis rotation ring");
    QCOMPARE(static_cast<int>(vp->rotateSnapMode()),
             static_cast<int>(rme::renderer::RotateSnapMode::Standard));
    moveRingDrag(vp, localHandle, Qt::ControlModifier);
    QVERIFY(vp->isDragging());
    endRingDrag(vp, localHandle, Qt::ControlModifier);
    QVERIFY(!vp->isDragging());
    QCOMPARE(static_cast<int>(f.context()->document().undoDepth()),
             static_cast<int>(undoBaseline + 1));

    const rme::Model afterLocal = f.context()->document().model();
    const float localAngle =
        signedRotationAngleDegrees(beforeLocal, afterLocal, ids.turret, localX);
    QVERIFY(std::isfinite(localAngle));
    QVERIFY(std::fabs(localAngle) > 20.0f);
    QVERIFY(isAngleMultiple(localAngle, 1.0f, kAngleTolerance));
    const RotationAxisAngle localDelta =
        worldRotationDelta(beforeLocal, afterLocal, ids.turret);
    QVERIFY(localDelta.valid);
    QVERIFY2(std::fabs(glm::dot(localDelta.axis, localX)) > 0.999f,
             "local-axis rotate did not rotate around the local X axis");
    QVERIFY(modelTransformsFinite(afterLocal));
    const QString localValidation = modelValidationErrors(afterLocal);
    QVERIFY2(localValidation.isEmpty(), qPrintable(localValidation));

    QVERIFY(f.context()->undo());
    QCoreApplication::processEvents();
    QVERIFY(modelsEquivalent(f.context()->document().model(), beforeLocal));

    // Global axes via rmeGizmoLocalAction off.
    if (localAction->isChecked()) localAction->trigger();
    QCoreApplication::processEvents();
    QVERIFY(!localAction->isChecked());
    QVERIFY(!vp->gizmoLocal());

    const rme::Model beforeGlobal = f.context()->document().model();
    const RingGeometry globalHandle =
        makeRingGeometry(vp, beforeGlobal, {ids.turret}, ids.turret,
                         rme::RotationMode::IndividualOrigins, false, 2, 30.0f, kSweepDegrees);
    QVERIFY(globalHandle.valid);
    QVERIFY2(beginRingDrag(vp, globalHandle, Qt::ControlModifier),
             "press missed the global-axis rotation ring");
    moveRingDrag(vp, globalHandle, Qt::ControlModifier);
    QVERIFY(vp->isDragging());
    endRingDrag(vp, globalHandle, Qt::ControlModifier);
    QVERIFY(!vp->isDragging());
    QCOMPARE(static_cast<int>(f.context()->document().undoDepth()),
             static_cast<int>(undoBaseline + 1));

    const rme::Model afterGlobal = f.context()->document().model();
    const float globalAngle =
        signedRotationAngleDegrees(beforeGlobal, afterGlobal, ids.turret, zAxis);
    QVERIFY(std::isfinite(globalAngle));
    QVERIFY(std::fabs(globalAngle) > 20.0f);
    QVERIFY(isAngleMultiple(globalAngle, 1.0f, kAngleTolerance));
    const RotationAxisAngle globalDelta =
        worldRotationDelta(beforeGlobal, afterGlobal, ids.turret);
    QVERIFY(globalDelta.valid);
    QVERIFY2(std::fabs(glm::dot(globalDelta.axis, zAxis)) > 0.999f,
             "global-axis rotate did not rotate around global Z");
    QVERIFY(!modelsEquivalent(afterLocal, afterGlobal));
    QVERIFY(modelTransformsFinite(afterGlobal));
    const QString globalValidation = modelValidationErrors(afterGlobal);
    QVERIFY2(globalValidation.isEmpty(), qPrintable(globalValidation));
    QVERIFY(f.context()->undo());
    QCoreApplication::processEvents();
    QVERIFY(modelsEquivalent(f.context()->document().model(), beforeGlobal));
}

void RotationSnapTest::rotationPerspectiveAndOrthographic() {
    DefaultRotationSettingsGuard defaultSettingsGuard;
    MainModelIds ids;
    GuiFixture f(makeMainModel(&ids));
    QVERIFY(ids.turret != rme::kInvalidPiece);
    rme::renderer::ViewportWidget* vp = f.viewport();
    QVERIFY(vp != nullptr);
    f.context()->setSelection({ids.turret}, ids.turret);
    QCoreApplication::processEvents();
    triggerTool(f, rme::EditorTool::Rotate);

    const rme::Vec3 zAxis(0.0f, 0.0f, 1.0f);

    // Default perspective camera.
    {
        QVERIFY(!vp->isOrthographic());
        const rme::Model before = f.context()->document().model();
        const RingGeometry handle =
            makeRingGeometry(vp, before, {ids.turret}, ids.turret,
                             rme::RotationMode::IndividualOrigins, false, 2, 30.0f,
                             kSweepDegrees);
        QVERIFY(handle.valid);
        QVERIFY2(beginRingDrag(vp, handle, Qt::ControlModifier),
                 "perspective ring press missed");
        moveRingDrag(vp, handle, Qt::ControlModifier);
        QVERIFY(vp->isDragging());
        endRingDrag(vp, handle, Qt::ControlModifier);
        QVERIFY(!vp->isDragging());
        QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 1);
        const rme::Model after = f.context()->document().model();
        const float angle = signedRotationAngleDegrees(before, after, ids.turret, zAxis);
        QVERIFY(std::isfinite(angle));
        QVERIFY(std::fabs(angle) > 20.0f);
        QVERIFY(isAngleMultiple(angle, 1.0f, kAngleTolerance));
        QVERIFY(modelTransformsFinite(after));
        const QString validation = modelValidationErrors(after);
        QVERIFY2(validation.isEmpty(), qPrintable(validation));
        QVERIFY(f.context()->undo());
        QCoreApplication::processEvents();
        QVERIFY(modelsEquivalent(f.context()->document().model(), before));
    }

    // Orthographic projection without a fixed view.
    {
        vp->setProjectionOrthographic(true);
        QCoreApplication::processEvents();
        QVERIFY(vp->isOrthographic());
        const rme::Model before = f.context()->document().model();
        const RingGeometry handle =
            makeRingGeometry(vp, before, {ids.turret}, ids.turret,
                             rme::RotationMode::IndividualOrigins, false, 2, 30.0f,
                             kSweepDegrees);
        QVERIFY(handle.valid);
        QVERIFY2(beginRingDrag(vp, handle, Qt::ControlModifier),
                 "orthographic ring press missed");
        moveRingDrag(vp, handle, Qt::ControlModifier);
        QVERIFY(vp->isDragging());
        endRingDrag(vp, handle, Qt::ControlModifier);
        QVERIFY(!vp->isDragging());
        QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 1);
        const rme::Model after = f.context()->document().model();
        const float angle = signedRotationAngleDegrees(before, after, ids.turret, zAxis);
        QVERIFY(std::isfinite(angle));
        QVERIFY(std::fabs(angle) > 20.0f);
        QVERIFY(isAngleMultiple(angle, 1.0f, kAngleTolerance));
        QVERIFY(modelTransformsFinite(after));
        const QString validation = modelValidationErrors(after);
        QVERIFY2(validation.isEmpty(), qPrintable(validation));
        QVERIFY(f.context()->undo());
        QCoreApplication::processEvents();
        QVERIFY(modelsEquivalent(f.context()->document().model(), before));
    }

    // Fixed orthographic PosZ view through the UI action.
    {
        QAction* fixedAction = f.action("rmeFixedViewPosZ");
        QVERIFY(fixedAction != nullptr);
        fixedAction->trigger();
        QCoreApplication::processEvents();
        QVERIFY(vp->activeFixedView().has_value());
        QCOMPARE(static_cast<int>(*vp->activeFixedView()),
                 static_cast<int>(rme::renderer::FixedView::PosZ));
        QVERIFY(vp->isOrthographic());
        const rme::Model before = f.context()->document().model();
        const RingGeometry handle =
            makeRingGeometry(vp, before, {ids.turret}, ids.turret,
                             rme::RotationMode::IndividualOrigins, false, 2, 30.0f,
                             kSweepDegrees);
        QVERIFY(handle.valid);
        QVERIFY2(beginRingDrag(vp, handle, Qt::ControlModifier),
                 "fixed-view ring press missed");
        moveRingDrag(vp, handle, Qt::ControlModifier);
        QVERIFY(vp->isDragging());
        endRingDrag(vp, handle, Qt::ControlModifier);
        QVERIFY(!vp->isDragging());
        QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 1);
        const rme::Model after = f.context()->document().model();
        const float angle = signedRotationAngleDegrees(before, after, ids.turret, zAxis);
        QVERIFY(std::isfinite(angle));
        QVERIFY(std::fabs(angle) > 20.0f);
        QVERIFY(isAngleMultiple(angle, 1.0f, kAngleTolerance));
        QVERIFY(modelTransformsFinite(after));
        const QString validation = modelValidationErrors(after);
        QVERIFY2(validation.isEmpty(), qPrintable(validation));
        QVERIFY(f.context()->undo());
        QCoreApplication::processEvents();
        QVERIFY(modelsEquivalent(f.context()->document().model(), before));
        QVERIFY(f.context()->redo());
        QCoreApplication::processEvents();
        QVERIFY(modelsEquivalent(f.context()->document().model(), after));
    }
}

void RotationSnapTest::rotationSettingsPersistenceAndOptions() {
    SettingsRestoreGuard restoreGuard;

    // Defaults and sanitization.
    const rme::ui::EditorSettingsData defaults;
    QVERIFY(std::fabs(defaults.rotationSnapStep - 1.0) < 1e-12);
    QVERIFY(std::fabs(defaults.fineRotationSnapStep - 0.1) < 1e-12);
    {
        rme::ui::EditorSettingsData bad;
        bad.rotationSnapStep = 0.0;
        bad.fineRotationSnapStep = -2.0;
        rme::ui::EditorSettingsData sanitized = rme::ui::sanitizeEditorSettings(bad);
        QVERIFY(std::fabs(sanitized.rotationSnapStep - 1.0) < 1e-12);
        QVERIFY(std::fabs(sanitized.fineRotationSnapStep - 0.1) < 1e-12);

        bad.rotationSnapStep = std::numeric_limits<double>::quiet_NaN();
        bad.fineRotationSnapStep = std::numeric_limits<double>::infinity();
        sanitized = rme::ui::sanitizeEditorSettings(bad);
        QVERIFY(std::fabs(sanitized.rotationSnapStep - 1.0) < 1e-12);
        QVERIFY(std::fabs(sanitized.fineRotationSnapStep - 0.1) < 1e-12);
    }

    // Settings dialog widgets, labels and set/get round-trip.
    {
        rme::ui::SettingsDialog dialog;
        QDoubleSpinBox* rotationSpin =
            dialog.findChild<QDoubleSpinBox*>(QStringLiteral("rmeRotationSnapStepSpin"));
        QDoubleSpinBox* fineRotationSpin =
            dialog.findChild<QDoubleSpinBox*>(QStringLiteral("rmeFineRotationSnapStepSpin"));
        QVERIFY(rotationSpin != nullptr);
        QVERIFY(fineRotationSpin != nullptr);
        QVERIFY(hasLabelContaining(&dialog, QStringLiteral("Rotation Snap Step"),
                                   QStringLiteral("Fine Rotation Snap Step")));
        QVERIFY(hasLabelContaining(&dialog, QStringLiteral("Fine Rotation Snap Step")));
        QVERIFY(std::fabs(rotationSpin->value() - 1.0) < 1e-9);
        QVERIFY(std::fabs(fineRotationSpin->value() - 0.1) < 1e-9);

        rme::ui::EditorSettingsData custom;
        custom.rotationSnapStep = 2.0;
        custom.fineRotationSnapStep = 0.25;
        dialog.setSettings(custom);
        QVERIFY(std::fabs(rotationSpin->value() - 2.0) < 1e-9);
        QVERIFY(std::fabs(fineRotationSpin->value() - 0.25) < 1e-9);
        rme::ui::EditorSettingsData readBack = dialog.settings();
        QVERIFY(std::fabs(readBack.rotationSnapStep - 2.0) < 1e-9);
        QVERIFY(std::fabs(readBack.fineRotationSnapStep - 0.25) < 1e-9);

        rotationSpin->setValue(1.5);
        fineRotationSpin->setValue(0.05);
        readBack = dialog.settings();
        QVERIFY(std::fabs(readBack.rotationSnapStep - 1.5) < 1e-9);
        QVERIFY(std::fabs(readBack.fineRotationSnapStep - 0.05) < 1e-9);
    }

    // QSettings keys, save/load and invalid stored values fallback.
    rme::ui::EditorSettingsData custom;
    custom.rotationSnapStep = 2.0;
    custom.fineRotationSnapStep = 0.25;
    rme::ui::saveEditorSettings(custom);
    {
        rme::ui::EditorSettingsData loaded = rme::ui::loadEditorSettings();
        QVERIFY(std::fabs(loaded.rotationSnapStep - 2.0) < 1e-9);
        QVERIFY(std::fabs(loaded.fineRotationSnapStep - 0.25) < 1e-9);
        QSettings raw;
        QVERIFY(std::fabs(raw.value(QStringLiteral("editor/rotationSnapStep")).toDouble() - 2.0) <
                1e-9);
        QVERIFY(std::fabs(
                    raw.value(QStringLiteral("editor/fineRotationSnapStep")).toDouble() - 0.25) <
                1e-9);
        raw.setValue(QStringLiteral("editor/rotationSnapStep"), -5.0);
        raw.setValue(QStringLiteral("editor/fineRotationSnapStep"), 0.0);
        raw.sync();
        loaded = rme::ui::loadEditorSettings();
        QVERIFY(std::fabs(loaded.rotationSnapStep - 1.0) < 1e-9);
        QVERIFY(std::fabs(loaded.fineRotationSnapStep - 0.1) < 1e-9);
    }

    // Defaults/custom editor settings applied to viewport options.
    rme::ui::saveEditorSettings(rme::ui::EditorSettingsData{});
    MainModelIds ids;
    GuiFixture optionsFixture(makeMainModel(&ids));
    QVERIFY(ids.turret != rme::kInvalidPiece);
    rme::renderer::ViewportWidget* vp = optionsFixture.viewport();
    QVERIFY(vp != nullptr);
    {
        const rme::renderer::ViewportOptions options = vp->viewportOptions();
        QVERIFY(std::fabs(options.rotationSnapStep - 1.0f) < 1e-4f);
        QVERIFY(std::fabs(options.fineRotationSnapStep - 0.1f) < 1e-4f);
    }
    rme::ui::saveEditorSettings(custom);
    {
        GuiFixture customFixture(makeMainModel());
        const rme::renderer::ViewportOptions options =
            customFixture.viewport()->viewportOptions();
        QVERIFY(std::fabs(options.rotationSnapStep - 2.0f) < 1e-4f);
        QVERIFY(std::fabs(options.fineRotationSnapStep - 0.25f) < 1e-4f);
    }

    // Direct viewport option changes affect API, HUD-level step and drag result.
    rme::renderer::ViewportOptions options = vp->viewportOptions();
    options.rotationSnapStep = 2.0f;
    options.fineRotationSnapStep = 0.25f;
    vp->setViewportOptions(options);
    QVERIFY(std::fabs(vp->viewportOptions().rotationSnapStep - 2.0f) < 1e-5f);
    QVERIFY(std::fabs(vp->viewportOptions().fineRotationSnapStep - 0.25f) < 1e-5f);

    sendKeyPress(vp, Qt::Key_Control, Qt::ControlModifier);
    QCOMPARE(static_cast<int>(vp->rotateSnapMode()),
             static_cast<int>(rme::renderer::RotateSnapMode::Standard));
    QVERIFY(std::fabs(vp->rotateSnapStep() - 2.0f) < 1e-5f);
    sendKeyRelease(vp, Qt::Key_Control, Qt::NoModifier);
    sendKeyPress(vp, Qt::Key_Shift, Qt::ShiftModifier);
    QCOMPARE(static_cast<int>(vp->rotateSnapMode()),
             static_cast<int>(rme::renderer::RotateSnapMode::Fine));
    QVERIFY(std::fabs(vp->rotateSnapStep() - 0.25f) < 1e-5f);
    sendKeyRelease(vp, Qt::Key_Shift, Qt::NoModifier);
    QCOMPARE(static_cast<int>(vp->rotateSnapMode()),
             static_cast<int>(rme::renderer::RotateSnapMode::Free));

    optionsFixture.context()->setSelection({ids.turret}, ids.turret);
    QCoreApplication::processEvents();
    triggerTool(optionsFixture, rme::EditorTool::Rotate);
    const rme::Vec3 zAxis(0.0f, 0.0f, 1.0f);
    {
        const rme::Model before = optionsFixture.context()->document().model();
        const RingGeometry handle =
            makeRingGeometry(vp, before, {ids.turret}, ids.turret,
                             rme::RotationMode::IndividualOrigins, false, 2, 30.0f,
                             kSweepDegrees);
        QVERIFY(handle.valid);
        QVERIFY(beginRingDrag(vp, handle, Qt::ControlModifier));
        QCOMPARE(static_cast<int>(vp->rotateSnapMode()),
                 static_cast<int>(rme::renderer::RotateSnapMode::Standard));
        QVERIFY(std::fabs(vp->rotateSnapStep() - 2.0f) < 1e-5f);
        moveRingDrag(vp, handle, Qt::ControlModifier);
        QVERIFY(vp->isDragging());
        endRingDrag(vp, handle, Qt::ControlModifier);
        QVERIFY(!vp->isDragging());
        QCOMPARE(static_cast<int>(optionsFixture.context()->document().undoDepth()), 1);
        const rme::Model& after = optionsFixture.context()->document().model();
        const float angle = signedRotationAngleDegrees(before, after, ids.turret, zAxis);
        QVERIFY(std::isfinite(angle));
        const float expected = std::round(kSweepDegrees / 2.0f) * 2.0f;
        QVERIFY2(std::fabs(std::fabs(angle) - expected) <= 0.05f,
                 qPrintable(QStringLiteral("custom Ctrl step 2.0 expected %1 got %2")
                                .arg(expected)
                                .arg(angle)));
        QVERIFY(isAngleMultiple(angle, 2.0f, 0.03f));
        QVERIFY(optionsFixture.context()->undo());
        QCoreApplication::processEvents();
        QVERIFY(modelsEquivalent(optionsFixture.context()->document().model(), before));
    }
    {
        const rme::Model before = optionsFixture.context()->document().model();
        const RingGeometry handle =
            makeRingGeometry(vp, before, {ids.turret}, ids.turret,
                             rme::RotationMode::IndividualOrigins, false, 2, 30.0f,
                             kSweepDegrees);
        QVERIFY(handle.valid);
        QVERIFY(beginRingDrag(vp, handle, Qt::ShiftModifier));
        QCOMPARE(static_cast<int>(vp->rotateSnapMode()),
                 static_cast<int>(rme::renderer::RotateSnapMode::Fine));
        QVERIFY(std::fabs(vp->rotateSnapStep() - 0.25f) < 1e-5f);
        moveRingDrag(vp, handle, Qt::ShiftModifier);
        QVERIFY(vp->isDragging());
        endRingDrag(vp, handle, Qt::ShiftModifier);
        QVERIFY(!vp->isDragging());
        QCOMPARE(static_cast<int>(optionsFixture.context()->document().undoDepth()), 1);
        const rme::Model& after = optionsFixture.context()->document().model();
        const float angle = signedRotationAngleDegrees(before, after, ids.turret, zAxis);
        QVERIFY(std::isfinite(angle));
        const float expected = std::round(kSweepDegrees / 0.25f) * 0.25f;
        QVERIFY2(std::fabs(std::fabs(angle) - expected) <= 0.05f,
                 qPrintable(QStringLiteral("custom Shift step 0.25 expected %1 got %2")
                                .arg(expected)
                                .arg(angle)));
        QVERIFY(isAngleMultiple(angle, 0.25f, 0.03f));
        QVERIFY(optionsFixture.context()->undo());
        QCoreApplication::processEvents();
        QVERIFY(modelsEquivalent(optionsFixture.context()->document().model(), before));
    }
}

void RotationSnapTest::rotationRmbFpsModifiersDoNotSnap() {
    DefaultRotationSettingsGuard defaultSettingsGuard;
    MainModelIds ids;
    GuiFixture f(makeMainModel(&ids));
    QVERIFY(ids.turret != rme::kInvalidPiece);
    rme::renderer::ViewportWidget* vp = f.viewport();
    QVERIFY(vp != nullptr);
    f.context()->setSelection({ids.turret}, ids.turret);
    QCoreApplication::processEvents();
    triggerTool(f, rme::EditorTool::Rotate);

    const rme::Model before = f.context()->document().model();
    const QPointF center(static_cast<qreal>(vp->width()) * 0.5,
                         static_cast<qreal>(vp->height()) * 0.5);
    QVERIFY(center.x() > 100.0 && center.y() > 100.0);
    QCOMPARE(static_cast<int>(vp->rotateSnapMode()),
             static_cast<int>(rme::renderer::RotateSnapMode::Free));
    QVERIFY(std::fabs(vp->rotateSnapStep()) <= 1e-6f);
    QVERIFY(vp->rotationHudText().isEmpty());

    std::vector<std::pair<rme::renderer::RotateSnapMode, float>> snapEvents;
    QObject::connect(vp, &rme::renderer::ViewportWidget::rotateSnapChanged, vp,
                     [&snapEvents](rme::renderer::RotateSnapMode mode, float step) {
                         snapEvents.emplace_back(mode, step);
                     });

    // RMB press with Ctrl must start FPS navigation without enabling rotation snap.
    sendMousePressButton(vp, center, Qt::RightButton, Qt::ControlModifier);
    QVERIFY2(vp->isFpsNavigationActive(), "RMB press must start FPS navigation");
    QVERIFY(vp->isDragging());
    QCOMPARE(static_cast<int>(vp->rotateSnapMode()),
             static_cast<int>(rme::renderer::RotateSnapMode::Free));
    QVERIFY(std::fabs(vp->rotateSnapStep()) <= 1e-6f);
    QVERIFY(vp->rotationHudText().isEmpty());
    QVERIFY(modelsEquivalent(f.context()->document().model(), before));

    // Ctrl/Shift key events during FPS belong to FPS input, not rotation snap.
    sendKeyPress(vp, Qt::Key_Control, Qt::ControlModifier);
    sendKeyPress(vp, Qt::Key_Shift, Qt::ControlModifier | Qt::ShiftModifier);
    QCoreApplication::processEvents();
    QVERIFY(vp->isFpsNavigationActive());
    QCOMPARE(static_cast<int>(vp->rotateSnapMode()),
             static_cast<int>(rme::renderer::RotateSnapMode::Free));
    QVERIFY(std::fabs(vp->rotateSnapStep()) <= 1e-6f);
    QVERIFY(vp->rotationHudText().isEmpty());
    QVERIFY(!hasNonFreeRotateSnapEvent(snapEvents));

    // Mouse movement while RMB is held rotates the camera, not the model.
    sendMouseMoveWithButtons(vp, center + QPointF(60.0, 30.0), Qt::RightButton,
                             Qt::ControlModifier | Qt::ShiftModifier);
    QCoreApplication::processEvents();
    QVERIFY(vp->isFpsNavigationActive());
    QCOMPARE(static_cast<int>(vp->rotateSnapMode()),
             static_cast<int>(rme::renderer::RotateSnapMode::Free));
    QVERIFY(std::fabs(vp->rotateSnapStep()) <= 1e-6f);
    QVERIFY(vp->rotationHudText().isEmpty());
    QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 0);
    QVERIFY(modelsEquivalent(f.context()->document().model(), before));
    QVERIFY(!hasNonFreeRotateSnapEvent(snapEvents));

    sendKeyRelease(vp, Qt::Key_Control, Qt::ShiftModifier);
    sendKeyRelease(vp, Qt::Key_Shift, Qt::NoModifier);
    sendMouseReleaseButton(vp, center + QPointF(60.0, 30.0), Qt::RightButton,
                           Qt::NoModifier);
    QCoreApplication::processEvents();
    QVERIFY(!vp->isFpsNavigationActive());
    QVERIFY(!vp->isDragging());
    QVERIFY(vp->cursor().shape() != Qt::BlankCursor);
    QCOMPARE(static_cast<int>(vp->rotateSnapMode()),
             static_cast<int>(rme::renderer::RotateSnapMode::Free));
    QVERIFY(std::fabs(vp->rotateSnapStep()) <= 1e-6f);
    QVERIFY(vp->rotationHudText().isEmpty());
    QCOMPARE(static_cast<int>(f.context()->document().undoDepth()), 0);
    QVERIFY(modelsEquivalent(f.context()->document().model(), before));
    QVERIFY(!hasNonFreeRotateSnapEvent(snapEvents));

    // After leaving FPS, modifier-driven rotation snap responds normally again.
    snapEvents.clear();
    sendKeyPress(vp, Qt::Key_Control, Qt::ControlModifier);
    QCoreApplication::processEvents();
    QCOMPARE(static_cast<int>(vp->rotateSnapMode()),
             static_cast<int>(rme::renderer::RotateSnapMode::Standard));
    QVERIFY2(std::fabs(vp->rotateSnapStep() - 1.0f) <= 1e-5f,
             qPrintable(QStringLiteral("Post-FPS Ctrl step is %1").arg(vp->rotateSnapStep())));
    QVERIFY(hasRotateSnapEvent(snapEvents, rme::renderer::RotateSnapMode::Standard, 1.0f));
    sendKeyRelease(vp, Qt::Key_Control, Qt::NoModifier);
    QCoreApplication::processEvents();
    QCOMPARE(static_cast<int>(vp->rotateSnapMode()),
             static_cast<int>(rme::renderer::RotateSnapMode::Free));
    QVERIFY(std::fabs(vp->rotateSnapStep()) <= 1e-6f);
}
