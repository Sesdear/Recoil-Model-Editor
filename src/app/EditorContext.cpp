#include "app/EditorContext.h"

#include "collision/CollisionVolumes.h"
#include "core/Geometry.h"
#include "scene/SceneOps.h"
#include "scene/TransformOps.h"

#include <QStringList>

#include <algorithm>
#include <cmath>

namespace rme {

namespace {

QString pivotPresetLabel(PivotPreset preset) {
    switch (preset) {
        case PivotPreset::GeometryCenter: return QStringLiteral("Set Pivot to Geometry Center");
        case PivotPreset::BoundsCenter: return QStringLiteral("Set Pivot to Bounding Box Center");
        case PivotPreset::WorldOrigin: return QStringLiteral("Set Pivot to World Origin");
        case PivotPreset::ParentOrigin: return QStringLiteral("Set Pivot to Parent Origin");
    }
    return QStringLiteral("Move pivot");
}

} // namespace

EditorContext::EditorContext(QObject* parent) : QObject(parent) {
    document_.addListener([this]() { onDocumentChanged(); });
    toolListenerId_ = toolManager_.addListener([this](EditorTool current, EditorTool previous) {
        Q_UNUSED(previous);
        clearPivotPreview();
        if (viewport_) {
            // Move and Scale both support collision gizmo editing; other tools must
            // never leave a stale collision target that would conflict with them.
            if (current != EditorTool::Move && current != EditorTool::Scale &&
                viewport_->collisionEditTarget() != renderer::CollisionEditTarget::None) {
                viewport_->setCollisionEditTarget(renderer::CollisionEditTarget::None);
            }
        }
        emit toolChanged(current, previous);
    });
}

EditorContext::~EditorContext() {
    // The viewport outlives EditorContext (it is a child of MainWindow), so detach
    // its non-owning ToolManager pointer before toolManager_ is destroyed.
    if (viewport_) viewport_->setToolManager(nullptr);
    toolManager_.removeListener(toolListenerId_);
}

bool EditorContext::setTool(EditorTool tool) {
    return toolManager_.setTool(tool);
}

bool EditorContext::triggerTool(EditorTool tool) {
    return toolManager_.triggerTool(tool);
}

void EditorContext::handleEscape() {
    clearPivotPreview();
    toolManager_.escape();
}

void EditorContext::setViewport(renderer::ViewportWidget* viewport) {
    viewport_ = viewport;
    if (!viewport_) return;
    viewport_->setToolManager(&toolManager_);
    connect(viewport_, &renderer::ViewportWidget::pieceClicked, this, &EditorContext::onPieceClicked);
    connect(viewport_, &renderer::ViewportWidget::transformDragFinished, this, &EditorContext::onTransformDragFinished);
    connect(viewport_, &renderer::ViewportWidget::selectionTransformDragFinished, this,
            &EditorContext::onSelectionTransformDragFinished);
    connect(viewport_, &renderer::ViewportWidget::pivotDragUpdated, this, &EditorContext::onPivotDragUpdated);
    connect(viewport_, &renderer::ViewportWidget::pivotDragFinished, this, &EditorContext::onPivotDragFinished);
    connect(viewport_, &renderer::ViewportWidget::selectionPivotDragUpdated, this,
            &EditorContext::onSelectionPivotDragUpdated);
    connect(viewport_, &renderer::ViewportWidget::selectionPivotDragFinished, this,
            &EditorContext::onSelectionPivotDragFinished);
    connect(viewport_, &renderer::ViewportWidget::boxSelectFinished, this, &EditorContext::onBoxSelectFinished);
    connect(viewport_, &renderer::ViewportWidget::vertexPicked, this, &EditorContext::onVertexPicked);
    connect(viewport_, &renderer::ViewportWidget::interactionCanceled, this, &EditorContext::onInteractionCanceled);
    connect(viewport_, &renderer::ViewportWidget::collisionDragFinished, this, &EditorContext::onCollisionDragFinished);
    connect(viewport_, &renderer::ViewportWidget::moveSnapChanged, this,
            [this](renderer::MoveSnapMode mode, float step) { emit moveSnapChanged(mode, step); });
    viewport_->setModel(&document_.model());
    viewport_->setAnimationPose(pose_ ? &*pose_ : nullptr);
    syncViewportSelection();
    viewport_->update();
}

bool EditorContext::isSelected(PieceId id) const {
    return std::find(selection_.begin(), selection_.end(), id) != selection_.end();
}

void EditorContext::syncViewportSelection() {
    if (!viewport_) return;
    viewport_->setSelectedPieces(selection_);
    viewport_->setActivePiece(active_);
    if (selectedVertex_ && selectedVertex_->isValid()) {
        viewport_->setSelectedVertex(selectedVertex_->piece, static_cast<int>(selectedVertex_->vertexIndex));
    } else {
        viewport_->setSelectedVertex(kInvalidPiece, -1);
    }
}

void EditorContext::selectPiece(PieceId id, bool toggle, bool additive) {
    if (id != kInvalidPiece && !document_.model().findPiece(id)) return;
    std::vector<PieceId> next = selection_;
    PieceId nextActive = active_;
    if (id == kInvalidPiece) {
        if (toggle || additive) return; // modified empty-space click keeps selection/active
        next.clear();
        nextActive = kInvalidPiece;
    } else if (toggle) {
        const auto it = std::find(next.begin(), next.end(), id);
        if (it != next.end()) {
            next.erase(it);
            if (nextActive == id) nextActive = next.empty() ? kInvalidPiece : next.back();
        } else {
            next.push_back(id);
            nextActive = id;
        }
    } else if (additive) {
        if (std::find(next.begin(), next.end(), id) == next.end()) next.push_back(id);
        nextActive = id;
    } else {
        next = {id};
        nextActive = id;
    }
    if (next == selection_ && nextActive == active_) return;
    selection_ = std::move(next);
    active_ = nextActive;
    if (selectedVertex_ && (selectedVertex_->piece != active_ ||
                            !document_.model().findPiece(selectedVertex_->piece))) {
        selectedVertex_.reset();
        emit selectedVertexChanged();
    }
    syncViewportSelection();
    if (viewport_) viewport_->update();
    emit selectionChanged();
}

void EditorContext::setSelection(std::vector<PieceId> ids, PieceId active) {
    const Model& m = document_.model();
    std::vector<PieceId> filtered;
    for (PieceId id : ids) {
        if (m.findPiece(id) && std::find(filtered.begin(), filtered.end(), id) == filtered.end()) filtered.push_back(id);
    }
    PieceId nextActive = kInvalidPiece;
    if (m.findPiece(active) &&
        std::find(filtered.begin(), filtered.end(), active) != filtered.end()) {
        nextActive = active;
    } else if (active == kInvalidPiece && filtered.empty()) {
        nextActive = kInvalidPiece;
    } else if (!filtered.empty()) {
        nextActive = filtered.back();
    }
    if (filtered == selection_ && nextActive == active_) return;
    selection_ = std::move(filtered);
    active_ = nextActive;
    pruneSelectedVertex();
    syncViewportSelection();
    if (viewport_) viewport_->update();
    emit selectionChanged();
}

void EditorContext::clearSelection() {
    setSelection({}, kInvalidPiece);
    if (selectedVertex_) {
        selectedVertex_.reset();
        syncViewportSelection();
        emit selectedVertexChanged();
    }
}

void EditorContext::pruneSelection() {
    const Model& m = document_.model();
    std::vector<PieceId> kept;
    for (PieceId id : selection_) {
        if (m.findPiece(id)) kept.push_back(id);
    }
    PieceId active = active_;
    if (!m.findPiece(active) || std::find(kept.begin(), kept.end(), active) == kept.end()) {
        active = kept.empty() ? kInvalidPiece : kept.back();
    }
    if (kept == selection_ && active == active_) return;
    selection_ = std::move(kept);
    active_ = active;
    pruneSelectedVertex();
    syncViewportSelection();
    emit selectionChanged();
}

void EditorContext::applyBoxSelection(const std::vector<PieceId>& hits, Qt::KeyboardModifiers modifiers) {
    const Model& m = document_.model();
    std::vector<PieceId> validHits;
    for (PieceId id : hits) {
        if (!m.findPiece(id)) continue;
        if (std::find(validHits.begin(), validHits.end(), id) == validHits.end()) validHits.push_back(id);
    }

    std::vector<PieceId> next = selection_;
    const bool subtract = modifiers.testFlag(Qt::ControlModifier);
    const bool additive = modifiers.testFlag(Qt::ShiftModifier) && !subtract;
    if (subtract) {
        next.erase(std::remove_if(next.begin(), next.end(),
                                  [&](PieceId id) {
                                      return std::find(validHits.begin(), validHits.end(), id) != validHits.end();
                                  }),
                   next.end());
    } else if (additive) {
        for (PieceId id : validHits) {
            if (std::find(next.begin(), next.end(), id) == next.end()) next.push_back(id);
        }
    } else {
        next = validHits;
    }

    PieceId nextActive = active_;
    if (std::find(next.begin(), next.end(), nextActive) == next.end()) {
        nextActive = next.empty() ? kInvalidPiece : next.back();
    }
    // When replacing/adding a non-empty box, make the last hit active if it is selected.
    if (!validHits.empty() && !subtract &&
        std::find(next.begin(), next.end(), validHits.back()) != next.end()) {
        nextActive = validHits.back();
    }
    setSelection(std::move(next), nextActive);
}

bool EditorContext::commit(const QString& label, const std::function<bool(Model&)>& fn) {
    if (!fn) return false;
    bool ok = false;
    try {
        ok = document_.modify(label.toStdString(), [&](Model& m) { return fn(m); });
    } catch (const std::exception& e) {
        emit statusMessage(QStringLiteral("Operation failed: ") + QString::fromUtf8(e.what()), 6000);
        refreshViewport();
        return false;
    }
    if (!ok) {
        emit statusMessage(QStringLiteral("Operation failed: ") + label, 5000);
        refreshViewport();
    }
    return ok;
}

bool EditorContext::undo() {
    clearPivotPreview();
    const bool ok = document_.undo();
    if (!ok) emit statusMessage(tr("Nothing to undo"), 2500);
    return ok;
}

bool EditorContext::redo() {
    clearPivotPreview();
    const bool ok = document_.redo();
    if (!ok) emit statusMessage(tr("Nothing to redo"), 2500);
    return ok;
}

void EditorContext::refreshViewport() {
    if (!viewport_) return;
    viewport_->setModel(&document_.model());
    viewport_->setAnimationPose(pose_ ? &*pose_ : nullptr);
    syncViewportSelection();
    viewport_->update();
}

void EditorContext::setAnimationPose(std::optional<AnimationPose> pose) {
    pose_ = std::move(pose);
    if (viewport_) {
        viewport_->setAnimationPose(pose_ ? &*pose_ : nullptr);
        viewport_->update();
    }
}

void EditorContext::clearAnimationPose() {
    setAnimationPose(std::nullopt);
}

void EditorContext::clearSelectedVertex() {
    if (!selectedVertex_) return;
    selectedVertex_.reset();
    syncViewportSelection();
    emit selectedVertexChanged();
}

void EditorContext::clearPivotPreview() {
    if (pivotPreview_.empty()) return;
    pivotPreview_.clear();
    emit pivotPreviewChanged();
}

void EditorContext::notifyPivotPreviewChanged() {
    emit pivotPreviewChanged();
}

std::optional<Vec3> EditorContext::pivotPreviewWorld(PieceId id) const {
    const auto it = pivotPreview_.find(id);
    if (it == pivotPreview_.end()) return std::nullopt;
    return it->second;
}

Vec3 EditorContext::displayWorldPivot(PieceId id) const {
    if (const auto preview = pivotPreviewWorld(id)) return *preview;
    return worldPivot(document_.model(), id);
}

PieceId EditorContext::addPrimitive(PrimitiveType type, const PrimitiveParams& params, QString* error) {
    // New primitives are independent siblings under the root, even if another
    // piece is currently active/selected. Parent-child links remain available
    // afterwards through the Scene Tree/Inspector reparenting actions.
    const PieceId parent = kRootPieceId;
    PieceId created = kInvalidPiece;
    QString failure;
    const QString label = QStringLiteral("Добавить %1").arg(QString::fromUtf8(primitiveDisplayName(type)));
    const bool ok = commit(label, [&](Model& m) {
        const Result<PieceId> result = rme::addPrimitive(m, type, params, parent, {});
        if (!result) {
            const auto& diags = result.diagnostics;
            for (const Diagnostic& d : diags) {
                if (d.severity == Severity::Error) {
                    failure = QString::fromStdString(d.message);
                    break;
                }
            }
            return false;
        }
        created = *result;
        return true;
    });
    if (!ok) {
        if (error) *error = failure.isEmpty() ? QStringLiteral("Не удалось добавить примитив.") : failure;
        return kInvalidPiece;
    }
    setSelection({created}, created);
    return created;
}

renderer::MoveSnapMode EditorContext::moveSnapMode() const noexcept {
    return viewport_ ? viewport_->moveSnapMode() : renderer::MoveSnapMode::Free;
}

float EditorContext::moveSnapStep() const noexcept {
    return viewport_ ? viewport_->moveSnapStep() : 0.0f;
}

renderer::MoveSnapSettings EditorContext::moveSnapSettings() const noexcept {
    renderer::MoveSnapSettings s;
    if (!viewport_) return s;
    const renderer::ViewportOptions& options = viewport_->viewportOptions();
    s.standardStep = options.standardMoveStep;
    s.fineStep = options.fineMoveStep;
    s.gridStep = options.gridStep;
    s.gridSnapEnabled = options.gridSnap;
    return s;
}

bool EditorContext::applyPivotPresetToSelection(PivotPreset preset, const QString& label) {
    const std::vector<PieceId> ids = selection_;
    if (ids.empty()) {
        emit statusMessage(tr("No selected pieces"), 3000);
        return false;
    }
    const QString opLabel = label.isEmpty() ? pivotPresetLabel(preset) : label;
    const bool ok = commit(opLabel, [&](Model& m) {
        return applyPivotPresetToPieces(m, ids, preset);
    });
    if (!ok) emit statusMessage(tr("Cannot move pivot: piece is locked, a child is locked, or transform is singular."), 5000);
    return ok;
}

bool EditorContext::resetPivotSelection() {
    const std::vector<PieceId> ids = selection_;
    if (ids.empty()) {
        emit statusMessage(tr("No selected pieces"), 3000);
        return false;
    }
    const bool ok = commit(QStringLiteral("Reset Pivot"), [&](Model& m) {
        bool changed = false;
        for (PieceId id : ids) {
            const Piece* piece = m.findPiece(id);
            if (!piece || piece->locked) return false;
            if (!resetPivot(m, id)) return false;
            changed = true;
        }
        return changed;
    });
    if (!ok) emit statusMessage(tr("Cannot reset pivot: piece is locked or a child is locked."), 5000);
    return ok;
}

bool EditorContext::setPivotToSelectedVertex() {
    if (!selectedVertex_ || !selectedVertex_->isValid()) {
        emit statusMessage(tr("No selected vertex: use Edit Pivot and Ctrl+Click a vertex in the viewport."), 5000);
        return false;
    }
    const SelectedVertex sv = *selectedVertex_;
    const bool ok = commit(QStringLiteral("Set Pivot to Selected Vertex"), [&](Model& m) {
        return setPivotToVertex(m, sv.piece, sv.vertexIndex);
    });
    if (!ok) emit statusMessage(tr("Cannot move pivot to selected vertex."), 5000);
    return ok;
}

bool EditorContext::copyPivotFromActive() {
    PieceId id = active_;
    if (id == kInvalidPiece && !selection_.empty()) id = selection_.back();
    const Piece* piece = document_.model().findPiece(id);
    if (!piece) {
        emit statusMessage(tr("No active piece to copy pivot from."), 3000);
        return false;
    }
    clipboardPivot_ = displayWorldPivot(id);
    hasClipboardPivot_ = true;
    emit statusMessage(tr("Pivot copied."), 2500);
    return true;
}

bool EditorContext::pastePivotToSelection() {
    if (!hasClipboardPivot_) {
        emit statusMessage(tr("Pivot clipboard is empty: Copy Pivot first."), 3000);
        return false;
    }
    const std::vector<PieceId> ids = selection_;
    if (ids.empty()) {
        emit statusMessage(tr("No selected pieces"), 3000);
        return false;
    }
    const Vec3 target = clipboardPivot_;
    const bool ok = commit(QStringLiteral("Paste Pivot"), [&](Model& m) {
        bool changed = false;
        for (PieceId id : ids) {
            if (!setWorldPivotKeepGeometry(m, id, target)) return false;
            changed = true;
        }
        return changed;
    });
    if (!ok) emit statusMessage(tr("Cannot paste pivot: piece is locked or a child is locked."), 5000);
    return ok;
}

void EditorContext::pruneSelectedVertex() {
    if (!selectedVertex_) return;
    bool changed = false;
    const Model& m = document_.model();
    const Piece* piece = m.findPiece(selectedVertex_->piece);
    if (!piece || selectedVertex_->vertexIndex >= piece->mesh.vertices.size() ||
        !isSelected(selectedVertex_->piece)) {
        selectedVertex_.reset();
        changed = true;
    }
    if (changed) emit selectedVertexChanged();
}

void EditorContext::setStatusMessage(const QString& message, int timeoutMs) {
    emit statusMessage(message, timeoutMs);
}

void EditorContext::onDocumentChanged() {
    const Model& m = document_.model();
    // Prune selection without emitting a separate redundant selectionChanged before modelChanged.
    std::vector<PieceId> kept;
    for (PieceId id : selection_) {
        if (m.findPiece(id)) kept.push_back(id);
    }
    const bool selectionDiffers = kept != selection_;
    if (selectionDiffers) selection_ = std::move(kept);
    bool activeChanged = false;
    if (!m.findPiece(active_) || std::find(selection_.begin(), selection_.end(), active_) == selection_.end()) {
        active_ = selection_.empty() ? kInvalidPiece : selection_.back();
        activeChanged = true;
    }
    pruneSelectedVertex();
    clearPivotPreview();

    if (viewport_) {
        viewport_->setModel(&m);
        viewport_->setAnimationPose(pose_ ? &*pose_ : nullptr);
        syncViewportSelection();
        viewport_->update();
    }
    if (selectionDiffers || activeChanged) emit selectionChanged();
    emit modelChanged();
}

void EditorContext::onPieceClicked(PieceId id, Qt::KeyboardModifiers modifiers) {
    const bool toggle = modifiers.testFlag(Qt::ControlModifier);
    const bool additive = modifiers.testFlag(Qt::ShiftModifier);
    selectPiece(id, toggle, additive);
}

void EditorContext::onTransformDragFinished(PieceId id, const Transform& transform, const QString& description) {
    if (!document_.model().findPiece(id)) return;
    const QString label = description.isEmpty() ? tr("Transform piece") : description;
    if (!commit(label, [&](Model& m) { return setPieceTransform(m, id, transform); })) {
        emit statusMessage(tr("Cannot transform piece: it may be locked or the transform is invalid."), 5000);
    }
}

void EditorContext::onSelectionTransformDragFinished(const std::vector<PieceTransformChange>& changes,
                                                     const QString& description) {
    if (changes.empty()) return;
    const QString label = description.isEmpty() ? tr("Transform pieces") : description;
    if (!commit(label, [&](Model& m) { return applyTransformChanges(m, changes); })) {
        emit statusMessage(tr("Cannot transform pieces: a piece may be locked or the transform is invalid."), 5000);
    }
}

void EditorContext::onPivotDragUpdated(PieceId id, const Vec3& newWorldPivot) {
    pivotPreview_[id] = newWorldPivot;
    notifyPivotPreviewChanged();
}

void EditorContext::onSelectionPivotDragUpdated(const std::vector<PiecePivotChange>& changes) {
    if (changes.empty()) return;
    bool changed = false;
    for (const PiecePivotChange& change : changes) {
        if (change.piece == kInvalidPiece) continue;
        if (pivotPreview_.find(change.piece) == pivotPreview_.end() ||
            pivotPreview_[change.piece] != change.worldPivot) {
            pivotPreview_[change.piece] = change.worldPivot;
            changed = true;
        }
    }
    if (changed) notifyPivotPreviewChanged();
}

void EditorContext::onPivotDragFinished(PieceId id, const Vec3& newWorldPivot, const QString& description) {
    clearPivotPreview();
    if (!document_.model().findPiece(id)) return;
    const QString label = description.isEmpty() ? tr("Move pivot") : description;
    if (!commit(label, [&](Model& m) { return setWorldPivotKeepGeometry(m, id, newWorldPivot); })) {
        emit statusMessage(tr("Cannot move pivot: piece is locked or transform is singular."), 5000);
    }
}

void EditorContext::onSelectionPivotDragFinished(const std::vector<PiecePivotChange>& changes,
                                                 const QString& description) {
    clearPivotPreview();
    if (changes.empty()) return;
    const QString label = description.isEmpty() ? tr("Move pivot") : description;
    const bool ok = commit(label, [&](Model& m) {
        bool any = false;
        for (const PiecePivotChange& change : changes) {
            if (change.piece == kInvalidPiece) continue;
            if (!setWorldPivotKeepGeometry(m, change.piece, change.worldPivot)) return false;
            any = true;
        }
        return any;
    });
    if (!ok) emit statusMessage(tr("Cannot move pivot: piece or child is locked, or transform is singular."), 5000);
}

void EditorContext::onBoxSelectFinished(const std::vector<PieceId>& pieces, Qt::KeyboardModifiers modifiers) {
    applyBoxSelection(pieces, modifiers);
}

void EditorContext::onVertexPicked(PieceId piece, uint32_t vertexIndex) {
    const Model& m = document_.model();
    const Piece* p = m.findPiece(piece);
    if (!p || vertexIndex >= p->mesh.vertices.size()) return;
    if (!isSelected(piece)) selectPiece(piece, false, false);
    SelectedVertex sv{piece, vertexIndex};
    if (selectedVertex_ && *selectedVertex_ == sv) return;
    selectedVertex_ = sv;
    syncViewportSelection();
    emit selectedVertexChanged();
    if (viewport_) viewport_->update();
}

void EditorContext::onInteractionCanceled() {
    clearPivotPreview();
}

void EditorContext::onCollisionDragFinished(renderer::CollisionEditTarget target, PieceId piece,
                                            const CollisionVolume& volume, const QString& description) {
    if (target == renderer::CollisionEditTarget::None) return;
    const QString label = description.isEmpty() ? tr("Edit collision volume") : description;
    bool locked = false;
    const bool ok = commit(label, [&](Model& m) {
        CollisionVolume sanitized = volume;
        if (!sanitizeCollisionVolume(sanitized)) return false;
        switch (target) {
            case renderer::CollisionEditTarget::UnitCollision:
                m.unitCollision = sanitized;
                return true;
            case renderer::CollisionEditTarget::SelectionVolume:
                m.selectionCollision = sanitized;
                return true;
            case renderer::CollisionEditTarget::PieceCollision: {
                Piece* p = m.findPiece(piece);
                if (!p || p->locked) { locked = true; return false; }
                p->collision = sanitized;
                return true;
            }
            case renderer::CollisionEditTarget::None:
                break;
        }
        return false;
    });
    if (!ok) emit statusMessage(locked ? tr("Piece is locked.") : tr("Collision volume edit failed."), 5000);
}

} // namespace rme
