#pragma once

#include "app/EditorContext.h"

#include <QWidget>
#include <memory>

namespace rme::ui {

/// Инспектор свойств.
class InspectorPanel : public QWidget {
    Q_OBJECT
public:
    explicit InspectorPanel(EditorContext* context, QWidget* parent = nullptr);
    ~InspectorPanel() override;

public slots:
    /// Re-reads the document/selection. Panels also subscribe to
    /// EditorContext::modelChanged/selectionChanged themselves.
    void refresh();

signals:
    /// Emitted by the Export section buttons; MainWindow owns the file dialogs.
    void exportS3ORequested();
    void exportPackageRequested();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace rme::ui
