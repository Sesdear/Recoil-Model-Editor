#pragma once

#include "animation/Animation.h"
#include "core/Model.h"
#include "editor/ToolManager.h"
#include "renderer/Camera.h"
#include "renderer/FpsCameraController.h"
#include "renderer/MoveSnap.h"
#include "renderer/RotateSnap.h"
#include "scene/TransformOps.h"

#include <QOpenGLFunctions_3_3_Core>
#include <QOpenGLWidget>
#include <QPoint>
#include <QString>
#include <Qt>

#include <memory>
#include <optional>
#include <vector>

class QKeyEvent;
class QMouseEvent;
class QResizeEvent;
class QShowEvent;
class QWheelEvent;
class QFocusEvent;

namespace rme::renderer {

enum class RenderMode {
    Solid,
    Wireframe,
    Textured,
    TexturedWireframe,
    Collision,
    Normals,
    TeamColor,
};

enum class PivotDisplayMode {
    SelectedOnly, // Show Selected Pivot
    All,          // Show All Pivots
    Hidden,       // Hide Pivots
};

enum class ViewPreset { Top, Bottom, Front, Back, Left, Right };

enum class CollisionEditTarget {
    None,
    UnitCollision,
    SelectionVolume,
    PieceCollision,
};

/// Ordered renderer self-check stages used to isolate which part of the
/// OpenGL pipeline is broken. Stages are cumulative.
enum class RenderDiagnosticStage {
    Off = 0,
    Background = 1,
    TestTriangle = 2,
    TestCube = 3,
    Grid = 4,
    Axes = 5,
    Geometry = 6,
    Textures = 7,
    CollisionsAndGizmos = 8,
};

struct ViewportOptions {
    bool showGrid = true;
    bool showAxes = true;
    bool showNormals = false;
    PivotDisplayMode pivotDisplayMode = PivotDisplayMode::All;
    bool showCollisions = true;
    bool showSelectionVolume = false;
    bool showBoundingVolumes = false; // legacy master: S3O bounding sphere/box + manual bounds
    bool showBoundingBox = false;     // bounding box only
    bool showBoundingSphere = false;  // bounding sphere only
    bool showWireframeOverlay = false;
    bool showEmptyMarkers = true;
    bool showOrientationGizmo = true; // Navigation Gizmo
    bool showTransformGizmo = true;   // Transform Gizmo
    bool showPivots = true;           // Pivot Points master toggle (works with pivotDisplayMode)
    bool showObjectNames = false;     // Object Names labels
    bool showFpsCounter = false;      // FPS Counter overlay
    bool gridSnap = false;
    float gridStep = 1.0f;
    bool vertexSnap = false;
    bool xraySelection = false; // false = Visible Only, true = X-Ray
    float standardMoveStep = 1.0f; // Ctrl snap step (editor settings, default 1.00)
    float fineMoveStep = 0.10f;    // Shift snap step (editor settings, default 0.10)
    float rotationSnapStep = 1.0f;      // Ctrl snap step (degrees)
    float fineRotationSnapStep = 0.1f;  // Shift snap step (degrees)
    float ambient = 0.35f;
    float diffuse = 0.85f;
    Vec3 lightDirection{-0.4f, -0.8f, -0.35f};
    Vec3 teamColor{0.25f, 0.6f, 1.0f};
    bool darkBackground = true;
    RenderDiagnosticStage diagnosticStage = RenderDiagnosticStage::Off;
};

/// Interactive OpenGL 3.3 viewport. The widget never owns or mutates the
/// model: editing results are reported through signals, and the application
/// applies them to the Document (which calls setModel again). Active tool
/// state comes from the attached ToolManager (single source of truth).
class ViewportWidget : public QOpenGLWidget, protected QOpenGLFunctions_3_3_Core {
    Q_OBJECT
public:
    explicit ViewportWidget(QWidget* parent = nullptr);
    ~ViewportWidget() override;

    // --- data inputs (non-owning pointers, valid until changed by caller) ---
    void setModel(const Model* model);
    void setAnimationPose(const AnimationPose* pose); // nullptr = rest pose
    void setSelectedPieces(const std::vector<PieceId>& selected);
    void setActivePiece(PieceId active);
    void setSelectedVertex(PieceId piece, int vertexIndex);

    // --- tool state ---
    void setToolManager(ToolManager* manager);
    ToolManager* toolManager() const;
    EditorTool tool() const;

    // --- display settings ---
    void setRenderMode(RenderMode mode);
    RenderMode renderMode() const;
    void setGizmoLocal(bool localSpace);
    bool gizmoLocal() const;
    void setRotationMode(RotationMode mode);
    RotationMode rotationMode() const;
    void setViewportOptions(const ViewportOptions& options);
    const ViewportOptions& viewportOptions() const;
    void setDarkTheme(bool dark);
    void setGizmoVisible(bool visible);

    // --- camera ---
    void setViewPreset(ViewPreset preset);
    /// Switches to an exact orthographic axis view. Selecting the already
    /// active fixed view again restores the free camera mode.
    void setFixedView(FixedView view);
    std::optional<FixedView> activeFixedView() const;
    /// Hit-tests the interactive XYZ navigation indicator (logical pixels).
    bool orientationGizmoHitTest(const Vec2& mouse, FixedView* outView) const;
    MoveSnapMode moveSnapMode() const;
    float moveSnapStep() const;
    RotateSnapMode rotateSnapMode() const;
    float rotateSnapStep() const;
    float currentRotationAngleDegrees() const;
    QString rotationHudText() const;
    void setProjectionOrthographic(bool orthographic);
    bool isOrthographic() const;
    void setFpsCameraSettings(const rme::renderer::FpsCameraSettings& settings);
    rme::renderer::FpsCameraSettings fpsCameraSettings() const;
    /// True while RMB FPS/free-fly navigation is active.
    bool isFpsNavigationActive() const;
    void focusOnPiece(PieceId piece);
    void focusOnSelection();
    void frameAll();
    /// Restores the natural 3/4 perspective camera and frames the whole model.
    /// FOV and camera control settings are preserved.
    void resetCamera();
    void setFovYDegrees(float degrees);
    float fovYDegrees() const;
    void resetFov();
    ScreenPoint projectToScreen(const Vec3& world) const;

    // --- interaction state / cancellation ---
    bool isDragging() const;
    bool cancelActiveOperation();

    // --- collision gizmo editing ---
    void setCollisionEditTarget(CollisionEditTarget target, PieceId piece = kInvalidPiece);
    CollisionEditTarget collisionEditTarget() const;
    PieceId collisionEditPiece() const;

    /// Identifier of the currently displayed model; increments are not
    /// required, the widget re-uploads on setModel().
    std::vector<PieceId> selectedPieces() const;

signals:
    /// Left click in Select mode. id == kInvalidPiece means empty space.
    void pieceClicked(rme::PieceId id, Qt::KeyboardModifiers modifiers);
    void pieceDoubleClicked(rme::PieceId id);

    /// Display mode changed (also when set programmatically by another panel).
    void renderModeChanged(rme::renderer::RenderMode mode);

    /// Live transform preview during gizmo dragging (model not yet changed).
    void transformDragUpdated(rme::PieceId id, const rme::Transform& transform);
    /// Final transform on mouse release; application should commit it to the
    /// document. viewport keeps its override until setModel() is called.
    void transformDragFinished(rme::PieceId id, const rme::Transform& transform, const QString& description);
    void selectionTransformDragUpdated(const std::vector<rme::PieceTransformChange>& changes);
    void selectionTransformDragFinished(const std::vector<rme::PieceTransformChange>& changes,
                                        const QString& description);

    /// Pivot gizmo drag: new world-space pivot. Geometry must stay in place.
    void pivotDragUpdated(rme::PieceId id, const rme::Vec3& newWorldPivot);
    void pivotDragFinished(rme::PieceId id, const rme::Vec3& newWorldPivot, const QString& description);
    void selectionPivotDragUpdated(const std::vector<rme::PiecePivotChange>& changes);
    void selectionPivotDragFinished(const std::vector<rme::PiecePivotChange>& changes,
                                    const QString& description);

    /// Box selection finished with the pieces hit inside the rectangle.
    void boxSelectFinished(const std::vector<rme::PieceId>& pieces, Qt::KeyboardModifiers modifiers);
    /// Ctrl+Click vertex pick in Edit Pivot tool.
    void vertexPicked(rme::PieceId piece, uint32_t vertexIndex);
    /// Active drag was canceled (Esc, tool switch, focus loss, selection change).
    void interactionCanceled();

    /// Collision volume drag (Move/Scale gizmo while a collision target is set).
    void collisionDragUpdated(rme::renderer::CollisionEditTarget target, rme::PieceId piece,
                              const rme::CollisionVolume& volume);
    void collisionDragFinished(rme::renderer::CollisionEditTarget target, rme::PieceId piece,
                               const rme::CollisionVolume& volume, const QString& description);

    /// Views/statistics changed (e.g. camera moved).
    void cameraChanged();

    /// Active move snap step changed (Ctrl/Shift modifiers or settings).
    void moveSnapChanged(rme::renderer::MoveSnapMode mode, float step);
    /// Active rotation snap step changed (Ctrl/Shift modifiers or settings).
    void rotateSnapChanged(rme::renderer::RotateSnapMode mode, float stepDegrees);

    /// Diagnostic log from the OpenGL renderer. `level` is one of
    /// "info", "success", "warning" or "error".
    void diagnosticMessage(const QString& level, const QString& message);

protected:
    void initializeGL() override;
    void resizeGL(int w, int h) override;
    void paintGL() override;
    void showEvent(QShowEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void keyReleaseEvent(QKeyEvent* event) override;
    void focusOutEvent(QFocusEvent* event) override;
    void leaveEvent(QEvent* event) override;
    bool event(QEvent* event) override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace rme::renderer

Q_DECLARE_METATYPE(rme::Vec3)
Q_DECLARE_METATYPE(rme::Transform)
Q_DECLARE_METATYPE(rme::CollisionVolume)
Q_DECLARE_METATYPE(rme::PieceTransformChange)
Q_DECLARE_METATYPE(rme::PiecePivotChange)
Q_DECLARE_METATYPE(std::vector<rme::PieceTransformChange>)
Q_DECLARE_METATYPE(std::vector<rme::PiecePivotChange>)
Q_DECLARE_METATYPE(rme::renderer::CollisionEditTarget)
Q_DECLARE_METATYPE(rme::renderer::MoveSnapMode)
Q_DECLARE_METATYPE(rme::renderer::RotateSnapMode)
