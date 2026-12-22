#pragma once

#include "core/Primitives.h"
#include "editor/Document.h"
#include "editor/ToolManager.h"
#include "renderer/ViewportWidget.h"
#include "scene/TransformOps.h"

#include <QObject>
#include <QString>
#include <Qt>

#include <functional>
#include <optional>
#include <unordered_map>
#include <vector>

namespace rme {

/// Shared application state for panels: owns the Document, the tool state
/// machine, selection and the binding to the OpenGL viewport. Pure editing
/// operations are committed here as undoable Document modifications.
class EditorContext : public QObject {
    Q_OBJECT
public:
    struct SelectedVertex {
        PieceId piece = kInvalidPiece;
        uint32_t vertexIndex = 0;
        bool isValid() const noexcept { return piece != kInvalidPiece; }
        bool operator==(const SelectedVertex& other) const noexcept {
            return piece == other.piece && vertexIndex == other.vertexIndex;
        }
        bool operator!=(const SelectedVertex& other) const noexcept { return !(*this == other); }
    };

    explicit EditorContext(QObject* parent = nullptr);
    ~EditorContext() override;

    Document& document() noexcept { return document_; }
    const Document& document() const noexcept { return document_; }

    // --- tool state (single source of truth) ---
    ToolManager& toolManager() noexcept { return toolManager_; }
    const ToolManager& toolManager() const noexcept { return toolManager_; }
    EditorTool activeTool() const noexcept { return toolManager_.activeTool(); }
    bool setTool(EditorTool tool);
    bool triggerTool(EditorTool tool);
    void handleEscape();

    void setViewport(renderer::ViewportWidget* viewport);
    renderer::ViewportWidget* viewport() const noexcept { return viewport_; }

    const std::vector<PieceId>& selection() const noexcept { return selection_; }
    PieceId activePiece() const noexcept { return active_; }
    bool isSelected(PieceId id) const;
    void selectPiece(PieceId id, bool toggle = false, bool additive = false);
    void setSelection(std::vector<PieceId> ids, PieceId active = kInvalidPiece);
    void clearSelection();
    void pruneSelection();
    void applyBoxSelection(const std::vector<PieceId>& hits, Qt::KeyboardModifiers modifiers);

    /// Undoable change; prunes selection, refreshes viewport and emits modelChanged.
    bool commit(const QString& label, const std::function<bool(Model&)>& fn);
    bool undo();
    bool redo();
    void refreshViewport();

    /// Animation preview pose (non-persistent, not part of undo).
    void setAnimationPose(std::optional<AnimationPose> pose);
    void clearAnimationPose();
    const std::optional<AnimationPose>& animationPose() const noexcept { return pose_; }

    // --- selected vertex (for Set Pivot to Selected Vertex) ---
    const std::optional<SelectedVertex>& selectedVertex() const noexcept { return selectedVertex_; }
    void clearSelectedVertex();

    /// Adds a geometric primitive (or Empty marker) as an independent undoable
    /// piece under the active unlocked piece or root, then selects it.
    PieceId addPrimitive(PrimitiveType type, const PrimitiveParams& params = {},
                         QString* error = nullptr);

    // --- active move snap step (forwarded from the viewport) ---
    renderer::MoveSnapMode moveSnapMode() const noexcept;
    float moveSnapStep() const noexcept;
    renderer::MoveSnapSettings moveSnapSettings() const noexcept;

    // --- pivot operations applied to the current selection ---
    bool applyPivotPresetToSelection(PivotPreset preset, const QString& label = QString());
    bool resetPivotSelection();
    bool setPivotToSelectedVertex();
    bool copyPivotFromActive();
    bool pastePivotToSelection();
    bool hasClipboardPivot() const noexcept { return hasClipboardPivot_; }
    Vec3 clipboardPivot() const noexcept { return clipboardPivot_; }

    // --- live pivot preview (during gizmo drag; not written to the document) ---
    std::optional<Vec3> pivotPreviewWorld(PieceId id) const;
    Vec3 displayWorldPivot(PieceId id) const;

    void setStatusMessage(const QString& message, int timeoutMs = 5000);
    void notifySettingsChanged() { emit settingsChanged(); }

signals:
    void modelChanged();
    void selectionChanged();
    void toolChanged(rme::EditorTool current, rme::EditorTool previous);
    void pivotPreviewChanged();
    void selectedVertexChanged();
    void moveSnapChanged(rme::renderer::MoveSnapMode mode, float step);
    void settingsChanged();
    void statusMessage(const QString& message, int timeoutMs);

private slots:
    void onDocumentChanged();
    void onPieceClicked(rme::PieceId id, Qt::KeyboardModifiers modifiers);
    void onTransformDragFinished(rme::PieceId id, const rme::Transform& transform, const QString& description);
    void onSelectionTransformDragFinished(const std::vector<rme::PieceTransformChange>& changes,
                                          const QString& description);
    void onPivotDragFinished(rme::PieceId id, const rme::Vec3& newWorldPivot, const QString& description);
    void onPivotDragUpdated(rme::PieceId id, const rme::Vec3& newWorldPivot);
    void onSelectionPivotDragUpdated(const std::vector<rme::PiecePivotChange>& changes);
    void onSelectionPivotDragFinished(const std::vector<rme::PiecePivotChange>& changes,
                                      const QString& description);
    void onBoxSelectFinished(const std::vector<rme::PieceId>& pieces, Qt::KeyboardModifiers modifiers);
    void onVertexPicked(rme::PieceId piece, uint32_t vertexIndex);
    void onInteractionCanceled();
    void onCollisionDragFinished(rme::renderer::CollisionEditTarget target, rme::PieceId piece,
                                 const rme::CollisionVolume& volume, const QString& description);

private:
    void syncViewportSelection();
    void clearPivotPreview();
    void pruneSelectedVertex();
    void notifyPivotPreviewChanged();

    Document document_;
    ToolManager toolManager_;
    int toolListenerId_ = 0;
    renderer::ViewportWidget* viewport_ = nullptr;
    std::vector<PieceId> selection_;
    PieceId active_ = kInvalidPiece;
    std::optional<AnimationPose> pose_;
    std::optional<SelectedVertex> selectedVertex_;
    std::unordered_map<PieceId, Vec3> pivotPreview_;
    bool hasClipboardPivot_ = false;
    Vec3 clipboardPivot_{0.0f};
};

} // namespace rme

Q_DECLARE_METATYPE(rme::EditorTool)
Q_DECLARE_METATYPE(std::vector<rme::PieceId>)
