#pragma once

#include "app/EditorContext.h"
#include "app/MainWindow.h"
#include "core/Model.h"
#include "renderer/ViewportWidget.h"

#include <QAction>
#include <QCoreApplication>
#include <QEvent>
#include <QLabel>
#include <QPointF>
#include <QString>
#include <QTreeWidget>

#include <memory>
#include <vector>

namespace gui_test {

struct MainModelIds {
    rme::PieceId turret = rme::kInvalidPiece;
    rme::PieceId barrel = rme::kInvalidPiece;
    rme::PieceId optic = rme::kInvalidPiece;
    rme::PieceId wheels = rme::kInvalidPiece;
};

struct PresetModelIds {
    rme::PieceId hull = rme::kInvalidPiece;
    rme::PieceId hullChild = rme::kInvalidPiece;
    rme::PieceId satellite = rme::kInvalidPiece;
    rme::PieceId satelliteChild = rme::kInvalidPiece;
};

struct BoxModelIds {
    rme::PieceId front = rme::kInvalidPiece;
    rme::PieceId back = rme::kInvalidPiece;
    rme::PieceId leftSide = rme::kInvalidPiece;
    rme::PieceId rightSide = rme::kInvalidPiece;
};

rme::Mesh makeQuadMesh(float x0, float y0, float x1, float y1);
rme::Mesh makeTriangleMesh(float x0, float y0, float x1, float y1, float x2, float y2);

rme::Model makeMainModel(MainModelIds* ids = nullptr);
rme::Model makePresetModel(PresetModelIds* ids = nullptr);
rme::Model makeBoxSelectModel(BoxModelIds* ids = nullptr);
/// Mesh piece whose vertex 0 coincides with its pivot (world origin under the
/// default front view).
rme::Model makePivotVertexModel(rme::PieceId* pieceId = nullptr);

std::vector<rme::Vec3> worldVertices(const rme::Model& model, rme::PieceId id);
bool vecNear(const rme::Vec3& a, const rme::Vec3& b, float eps = 1e-3f);
bool positionsNear(const std::vector<rme::Vec3>& a, const std::vector<rme::Vec3>& b, float eps = 1e-3f);
bool modelsEquivalent(const rme::Model& a, const rme::Model& b);
QString formatVec(const rme::Vec3& v);

QAction* findAction(const QObject* root, const char* objectName);
QAction* toolAction(const QObject* root, rme::EditorTool tool);
QStringList toolActionObjectNames();
QString expectedStatusText(rme::EditorTool tool);
int checkedToolCount(const QObject* root);

void sendMouseEvent(QWidget* widget, QEvent::Type type, const QPointF& pos, Qt::MouseButton button,
                    Qt::MouseButtons buttons, Qt::KeyboardModifiers mods = Qt::NoModifier);
void sendMousePress(QWidget* widget, const QPointF& pos, Qt::KeyboardModifiers mods = Qt::NoModifier);
void sendMousePressButton(QWidget* widget, const QPointF& pos, Qt::MouseButton button,
                          Qt::KeyboardModifiers mods = Qt::NoModifier);
void sendMouseMove(QWidget* widget, const QPointF& pos, Qt::KeyboardModifiers mods = Qt::NoModifier);
void sendMouseMoveWithButtons(QWidget* widget, const QPointF& pos, Qt::MouseButtons buttons,
                              Qt::KeyboardModifiers mods = Qt::NoModifier);
void sendMouseRelease(QWidget* widget, const QPointF& pos, Qt::KeyboardModifiers mods = Qt::NoModifier);
void sendMouseReleaseButton(QWidget* widget, const QPointF& pos, Qt::MouseButton button,
                            Qt::KeyboardModifiers mods = Qt::NoModifier);
void sendMouseDoubleClick(QWidget* widget, const QPointF& pos, Qt::KeyboardModifiers mods = Qt::NoModifier);
void sendKeyPress(QWidget* widget, int key, Qt::KeyboardModifiers mods = Qt::NoModifier);

QPointF screenPoint(const rme::renderer::ScreenPoint& sp);

/// Returns a point 45 logical pixels from the projected pivot along the
/// projected +X gizmo axis, plus the screen-space direction of that axis.
struct AxisHandleGeometry {
    bool valid = false;
    QPointF origin;
    QPointF axisDir;
    QPointF pressPoint;
    QPointF dragPoint;
};

AxisHandleGeometry xAxisHandleGeometry(rme::renderer::ViewportWidget* viewport, const rme::Vec3& pivot);

/// Fixture owning MainWindow, EditorContext and ViewportWidget with a loaded
/// model and deterministic viewport geometry.
class GuiFixture {
public:
    explicit GuiFixture(rme::Model model, bool frontView = true);
    ~GuiFixture();

    GuiFixture(const GuiFixture&) = delete;
    GuiFixture& operator=(const GuiFixture&) = delete;

    rme::ui::MainWindow* window() const { return window_.get(); }
    rme::EditorContext* context() const { return context_; }
    rme::renderer::ViewportWidget* viewport() const { return viewport_; }
    QLabel* statusLabel() const { return statusLabel_; }
    QTreeWidget* sceneTree() const { return sceneTree_; }

    QAction* action(const char* objectName) const;
    QAction* triggerAction(const char* objectName) const;
    rme::EditorTool activeTool() const;
    void showAndActivate();

private:
    std::unique_ptr<rme::ui::MainWindow> window_;
    rme::EditorContext* context_ = nullptr;
    rme::renderer::ViewportWidget* viewport_ = nullptr;
    QLabel* statusLabel_ = nullptr;
    QTreeWidget* sceneTree_ = nullptr;
};

} // namespace gui_test
