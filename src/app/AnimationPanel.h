#pragma once

#include "app/EditorContext.h"

#include <QWidget>
#include <memory>

namespace rme::ui {

/// Редактор анимаций.
class AnimationPanel : public QWidget {
    Q_OBJECT
public:
    explicit AnimationPanel(EditorContext* context, QWidget* parent = nullptr);
    ~AnimationPanel() override;

    /// Detaches the timeline widget so it can be hosted in a separate dock.
    /// Returns nullptr if the timeline has already been taken.
    QWidget* takeTimelineWidget();

public slots:
    /// Re-reads the document/selection. Panels also subscribe to
    /// EditorContext::modelChanged/selectionChanged themselves.
    void refresh();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace rme::ui
