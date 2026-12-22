#pragma once

#include "app/EditorContext.h"

#include <QWidget>
#include <memory>

namespace rme::ui {

/// Иерархия модели (Scene Tree).
class SceneTreePanel : public QWidget {
    Q_OBJECT
public:
    explicit SceneTreePanel(EditorContext* context, QWidget* parent = nullptr);
    ~SceneTreePanel() override;

public slots:
    /// Re-reads the document/selection. Panels also subscribe to
    /// EditorContext::modelChanged/selectionChanged themselves.
    void refresh();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace rme::ui
