#include "gui_test_support.h"

#include "core/Geometry.h"
#include "scene/SceneOps.h"

#include <QApplication>
#include <QEvent>
#include <QEventLoop>
#include <QKeyEvent>
#include <QLayout>
#include <QMouseEvent>

#include <algorithm>
#include <cmath>

namespace gui_test {

namespace {

rme::PieceId addPieceOrFail(rme::Model& model, rme::PieceId parent, const char* name,
                            const rme::Mesh& mesh, const rme::Vec3& position) {
    rme::Transform transform;
    transform.position = position;
    auto result = rme::addPiece(model, parent, name, mesh, transform);
    if (!result.ok()) return rme::kInvalidPiece;
    return *result;
}

bool transformsNear(const rme::Transform& a, const rme::Transform& b, float eps) {
    if (!vecNear(a.position, b.position, eps)) return false;
    if (!vecNear(a.scale, b.scale, eps)) return false;
    if (std::fabs(a.rotation.w - b.rotation.w) > eps) return false;
    if (std::fabs(a.rotation.x - b.rotation.x) > eps) return false;
    if (std::fabs(a.rotation.y - b.rotation.y) > eps) return false;
    if (std::fabs(a.rotation.z - b.rotation.z) > eps) return false;
    return true;
}

bool meshesNear(const rme::Mesh& a, const rme::Mesh& b, float eps) {
    if (a.indices != b.indices) return false;
    if (a.vertices.size() != b.vertices.size()) return false;
    for (size_t i = 0; i < a.vertices.size(); ++i) {
        if (!vecNear(a.vertices[i].position, b.vertices[i].position, eps)) return false;
        if (!vecNear(a.vertices[i].normal, b.vertices[i].normal, eps)) return false;
        if (std::fabs(a.vertices[i].uv.x - b.vertices[i].uv.x) > eps) return false;
        if (std::fabs(a.vertices[i].uv.y - b.vertices[i].uv.y) > eps) return false;
    }
    return true;
}

} // namespace

rme::Mesh makeQuadMesh(float x0, float y0, float x1, float y1) {
    rme::Mesh mesh;
    mesh.vertices.resize(4);
    mesh.vertices[0].position = rme::Vec3(x0, y0, 0.0f);
    mesh.vertices[1].position = rme::Vec3(x1, y0, 0.0f);
    mesh.vertices[2].position = rme::Vec3(x1, y1, 0.0f);
    mesh.vertices[3].position = rme::Vec3(x0, y1, 0.0f);
    for (rme::Vertex& v : mesh.vertices) {
        v.normal = rme::Vec3(0.0f, 0.0f, 1.0f);
        v.uv = rme::Vec2(0.0f, 0.0f);
    }
    mesh.indices = {0, 1, 2, 0, 2, 3};
    return mesh;
}

rme::Mesh makeTriangleMesh(float x0, float y0, float x1, float y1, float x2, float y2) {
    rme::Mesh mesh;
    mesh.vertices.resize(3);
    mesh.vertices[0].position = rme::Vec3(x0, y0, 0.0f);
    mesh.vertices[1].position = rme::Vec3(x1, y1, 0.0f);
    mesh.vertices[2].position = rme::Vec3(x2, y2, 0.0f);
    for (rme::Vertex& v : mesh.vertices) {
        v.normal = rme::Vec3(0.0f, 0.0f, 1.0f);
        v.uv = rme::Vec2(0.0f, 0.0f);
    }
    mesh.indices = {0, 1, 2};
    return mesh;
}

rme::Model makeMainModel(MainModelIds* ids) {
    rme::Model model = rme::Model::makeDefault("unit");
    // Keep the root off-screen and non-marker so only named pieces are pickable.
    model.root().mesh = makeQuadMesh(50.0f, 50.0f, 51.0f, 51.0f);

    MainModelIds local;
    local.turret = addPieceOrFail(model, rme::kRootPieceId, "turret",
                                  makeQuadMesh(-1.0f, -0.5f, 1.0f, 0.5f), rme::Vec3(0.0f, 1.0f, 0.0f));
    local.barrel = addPieceOrFail(model, local.turret, "barrel",
                                  makeQuadMesh(-0.5f, -0.25f, 0.5f, 0.25f), rme::Vec3(2.0f, 0.0f, 0.0f));
    local.optic = addPieceOrFail(model, rme::kRootPieceId, "optic",
                                 makeQuadMesh(-0.4f, -0.4f, 0.4f, 0.4f), rme::Vec3(-2.0f, 1.5f, 0.0f));
    local.wheels = addPieceOrFail(model, rme::kRootPieceId, "wheels",
                                  makeQuadMesh(-1.2f, -0.3f, 1.2f, 0.3f), rme::Vec3(0.0f, -1.2f, 0.0f));
    if (ids) *ids = local;
    return model;
}

rme::Model makePresetModel(PresetModelIds* ids) {
    rme::Model model = rme::Model::makeDefault("preset");
    model.root().mesh = makeQuadMesh(50.0f, 50.0f, 51.0f, 51.0f);
    model.root().transform.position = rme::Vec3(2.0f, 1.0f, 0.0f);

    PresetModelIds local;
    local.hull = addPieceOrFail(model, rme::kRootPieceId, "hull",
                                makeTriangleMesh(0.0f, 0.0f, 2.0f, 0.0f, 0.0f, 1.0f),
                                rme::Vec3(1.0f, 0.0f, 0.0f));
    local.hullChild = addPieceOrFail(model, local.hull, "hull_child",
                                     makeQuadMesh(-0.15f, -0.15f, 0.15f, 0.15f),
                                     rme::Vec3(2.0f, 0.0f, 0.0f));
    local.satellite = addPieceOrFail(model, rme::kRootPieceId, "satellite",
                                     makeQuadMesh(-0.3f, -0.2f, 0.3f, 0.2f),
                                     rme::Vec3(0.0f, 1.5f, 0.0f));
    local.satelliteChild = addPieceOrFail(model, local.satellite, "satellite_child",
                                          makeQuadMesh(-0.1f, -0.1f, 0.1f, 0.1f),
                                          rme::Vec3(0.5f, 0.0f, 0.0f));
    if (ids) *ids = local;
    return model;
}

rme::Model makeBoxSelectModel(BoxModelIds* ids) {
    rme::Model model = rme::Model::makeDefault("box_select");
    model.root().mesh = makeQuadMesh(50.0f, 50.0f, 51.0f, 51.0f);

    BoxModelIds local;
    local.front = addPieceOrFail(model, rme::kRootPieceId, "front",
                                 makeQuadMesh(-2.0f, -2.0f, 2.0f, 2.0f), rme::Vec3(0.0f, 0.0f, 1.0f));
    local.back = addPieceOrFail(model, rme::kRootPieceId, "back",
                                makeQuadMesh(-1.0f, -1.0f, 1.0f, 1.0f), rme::Vec3(0.0f, 0.0f, -1.0f));
    local.leftSide = addPieceOrFail(model, rme::kRootPieceId, "left_side",
                                    makeQuadMesh(-0.4f, -0.4f, 0.4f, 0.4f), rme::Vec3(-4.0f, 1.0f, 0.0f));
    local.rightSide = addPieceOrFail(model, rme::kRootPieceId, "right_side",
                                     makeQuadMesh(-0.4f, -0.4f, 0.4f, 0.4f), rme::Vec3(4.0f, -1.0f, 0.0f));
    if (ids) *ids = local;
    return model;
}

rme::Model makePivotVertexModel(rme::PieceId* pieceId) {
    rme::Model model = rme::Model::makeDefault("pivot_vertex");
    model.root().mesh = makeQuadMesh(50.0f, 50.0f, 51.0f, 51.0f);
    const rme::PieceId id = addPieceOrFail(
        model, rme::kRootPieceId, "vertex_piece",
        makeTriangleMesh(0.0f, 0.0f, 2.0f, 0.0f, 0.0f, 2.0f), rme::Vec3(0.0f, 0.0f, 0.0f));
    if (pieceId) *pieceId = id;
    return model;
}

std::vector<rme::Vec3> worldVertices(const rme::Model& model, rme::PieceId id) {
    std::vector<rme::Vec3> out;
    const rme::Piece* piece = model.findPiece(id);
    if (!piece) return out;
    const rme::Mat4 world = rme::worldMatrix(model, id);
    out.reserve(piece->mesh.vertices.size());
    for (const rme::Vertex& v : piece->mesh.vertices) {
        out.push_back(rme::Vec3(world * rme::Vec4(v.position, 1.0f)));
    }
    return out;
}

bool vecNear(const rme::Vec3& a, const rme::Vec3& b, float eps) {
    return std::fabs(a.x - b.x) <= eps && std::fabs(a.y - b.y) <= eps &&
           std::fabs(a.z - b.z) <= eps;
}

bool positionsNear(const std::vector<rme::Vec3>& a, const std::vector<rme::Vec3>& b, float eps) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (!vecNear(a[i], b[i], eps)) return false;
    }
    return true;
}

bool modelsEquivalent(const rme::Model& a, const rme::Model& b) {
    if (a.pieces.size() != b.pieces.size()) return false;
    if (a.nextPieceId != b.nextPieceId) return false;
    for (size_t i = 0; i < a.pieces.size(); ++i) {
        const rme::Piece& pa = a.pieces[i];
        const rme::Piece& pb = b.pieces[i];
        if (pa.id != pb.id || pa.name != pb.name || pa.parent != pb.parent) return false;
        if (pa.children != pb.children) return false;
        if (pa.visible != pb.visible || pa.locked != pb.locked || pa.marker != pb.marker) return false;
        if (pa.material != pb.material) return false;
        if (!transformsNear(pa.transform, pb.transform, 1e-5f)) return false;
        if (!vecNear(pa.restOriginLocal, pb.restOriginLocal, 1e-5f)) return false;
        if (!meshesNear(pa.mesh, pb.mesh, 1e-5f)) return false;
    }
    return true;
}

QString formatVec(const rme::Vec3& v) {
    return QStringLiteral("(%1, %2, %3)")
        .arg(static_cast<double>(v.x), 0, 'f', 5)
        .arg(static_cast<double>(v.y), 0, 'f', 5)
        .arg(static_cast<double>(v.z), 0, 'f', 5);
}

QAction* findAction(const QObject* root, const char* objectName) {
    if (!root) return nullptr;
    return root->findChild<QAction*>(QString::fromLatin1(objectName));
}

QAction* toolAction(const QObject* root, rme::EditorTool tool) {
    static const char* const kNames[] = {
        "rmeToolSelect", "rmeToolBoxSelect", "rmeToolMove",
        "rmeToolRotate", "rmeToolScale", "rmeToolEditPivot",
    };
    const int index = static_cast<int>(tool);
    if (index < 0 || index >= 6) return nullptr;
    return findAction(root, kNames[index]);
}

QStringList toolActionObjectNames() {
    return {
        QStringLiteral("rmeToolSelect"), QStringLiteral("rmeToolBoxSelect"),
        QStringLiteral("rmeToolMove"), QStringLiteral("rmeToolRotate"),
        QStringLiteral("rmeToolScale"), QStringLiteral("rmeToolEditPivot"),
    };
}

QString expectedStatusText(rme::EditorTool tool) {
    return QStringLiteral("Tool: %1").arg(QString::fromLatin1(rme::editorToolDisplayName(tool)));
}

int checkedToolCount(const QObject* root) {
    int count = 0;
    for (const QString& name : toolActionObjectNames()) {
        QAction* action = findAction(root, name.toLatin1().constData());
        if (action && action->isChecked()) ++count;
    }
    return count;
}

void sendMouseEvent(QWidget* widget, QEvent::Type type, const QPointF& pos, Qt::MouseButton button,
                    Qt::MouseButtons buttons, Qt::KeyboardModifiers mods) {
    QMouseEvent event(type, pos, pos, button, buttons, mods);
    QApplication::sendEvent(widget, &event);
}

void sendMousePress(QWidget* widget, const QPointF& pos, Qt::KeyboardModifiers mods) {
    sendMouseEvent(widget, QEvent::MouseButtonPress, pos, Qt::LeftButton, Qt::LeftButton, mods);
}

void sendMousePressButton(QWidget* widget, const QPointF& pos, Qt::MouseButton button,
                          Qt::KeyboardModifiers mods) {
    sendMouseEvent(widget, QEvent::MouseButtonPress, pos, button, button, mods);
}

void sendMouseMove(QWidget* widget, const QPointF& pos, Qt::KeyboardModifiers mods) {
    sendMouseMoveWithButtons(widget, pos, Qt::LeftButton, mods);
}

void sendMouseMoveWithButtons(QWidget* widget, const QPointF& pos, Qt::MouseButtons buttons,
                              Qt::KeyboardModifiers mods) {
    sendMouseEvent(widget, QEvent::MouseMove, pos, Qt::NoButton, buttons, mods);
}

void sendMouseRelease(QWidget* widget, const QPointF& pos, Qt::KeyboardModifiers mods) {
    sendMouseEvent(widget, QEvent::MouseButtonRelease, pos, Qt::LeftButton, Qt::NoButton, mods);
}

void sendMouseReleaseButton(QWidget* widget, const QPointF& pos, Qt::MouseButton button,
                            Qt::KeyboardModifiers mods) {
    sendMouseEvent(widget, QEvent::MouseButtonRelease, pos, button, Qt::NoButton, mods);
}

void sendMouseDoubleClick(QWidget* widget, const QPointF& pos, Qt::KeyboardModifiers mods) {
    sendMouseEvent(widget, QEvent::MouseButtonDblClick, pos, Qt::LeftButton, Qt::LeftButton, mods);
}

void sendKeyPress(QWidget* widget, int key, Qt::KeyboardModifiers mods) {
    QKeyEvent event(QEvent::KeyPress, key, mods);
    QApplication::sendEvent(widget, &event);
}

QPointF screenPoint(const rme::renderer::ScreenPoint& sp) {
    return QPointF(static_cast<qreal>(sp.x), static_cast<qreal>(sp.y));
}

AxisHandleGeometry xAxisHandleGeometry(rme::renderer::ViewportWidget* viewport, const rme::Vec3& pivot) {
    AxisHandleGeometry g;
    if (!viewport) return g;
    const rme::renderer::ScreenPoint origin = viewport->projectToScreen(pivot);
    const rme::renderer::ScreenPoint along = viewport->projectToScreen(pivot + rme::Vec3(1.0f, 0.0f, 0.0f));
    if (!origin.visible || !along.visible) return g;
    const qreal dx = static_cast<qreal>(along.x - origin.x);
    const qreal dy = static_cast<qreal>(along.y - origin.y);
    const qreal len = std::sqrt(dx * dx + dy * dy);
    if (!(len > 1e-6)) return g;
    g.valid = true;
    g.origin = QPointF(static_cast<qreal>(origin.x), static_cast<qreal>(origin.y));
    g.axisDir = QPointF(dx / len, dy / len);
    g.pressPoint = g.origin + g.axisDir * 45.0;
    g.dragPoint = g.pressPoint + g.axisDir * 50.0;
    return g;
}

GuiFixture::GuiFixture(rme::Model model, bool frontView) {
    window_ = std::make_unique<rme::ui::MainWindow>();
    context_ = window_->findChild<rme::EditorContext*>();
    viewport_ = window_->findChild<rme::renderer::ViewportWidget*>(QStringLiteral("rmeViewport"));
    statusLabel_ = window_->findChild<QLabel*>(QStringLiteral("rmeStatusGizmo"));
    sceneTree_ = window_->findChild<QTreeWidget*>(QStringLiteral("sceneTree"));

    window_->resize(1024, 640);
    if (window_->layout()) window_->layout()->activate();
    viewport_->resize(800, 600);

    if (context_) {
        context_->clearSelection();
        context_->document().load(std::move(model));
    }
    if (viewport_ && frontView) {
        viewport_->setViewPreset(rme::renderer::ViewPreset::Front);
        viewport_->resize(800, 600);
    }
}

GuiFixture::~GuiFixture() = default;

QAction* GuiFixture::action(const char* objectName) const {
    return findAction(window_.get(), objectName);
}

QAction* GuiFixture::triggerAction(const char* objectName) const {
    QAction* a = action(objectName);
    if (!a) return nullptr;
    a->trigger();
    return a;
}

rme::EditorTool GuiFixture::activeTool() const {
    return context_->activeTool();
}

void GuiFixture::showAndActivate() {
    window_->show();
    window_->raise();
    window_->activateWindow();
    QCoreApplication::processEvents(QEventLoop::AllEvents);
    viewport_->setFocus(Qt::OtherFocusReason);
    QCoreApplication::processEvents(QEventLoop::AllEvents);
    viewport_->resize(800, 600);
}

} // namespace gui_test
