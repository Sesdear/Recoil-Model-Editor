#pragma once

#include "app/EditorContext.h"

#include <QWidget>
#include <memory>

namespace rme::ui {

/// Редактор коллизий и bounding volumes.
class CollisionPanel : public QWidget {
    Q_OBJECT
public:
    explicit CollisionPanel(EditorContext* context, QWidget* parent = nullptr);
    ~CollisionPanel() override;

public slots:
    /// Re-reads the document/selection. Panels also subscribe to
    /// EditorContext::modelChanged/selectionChanged themselves.
    void refresh();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace rme::ui
