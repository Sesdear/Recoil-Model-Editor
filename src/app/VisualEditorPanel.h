#pragma once

#include "app/EditorContext.h"
#include "app/UnitVisualForm.h"

#include <QString>
#include <QWidget>

namespace rme::ui {

/// Standalone visual UnitDef editor operating directly on the shared
/// EditorContext model so ScriptsPanel and other panels stay synchronized.
class VisualEditorPanel : public QWidget {
    Q_OBJECT
public:
    explicit VisualEditorPanel(EditorContext* context, QWidget* parent = nullptr);
    ~VisualEditorPanel() override;

    UnitVisualForm* visualForm() const;

public slots:
    void refresh();

signals:
    void statusMessage(const QString& message, int timeoutMs = 5000);

private:
    const ScriptFile* currentUnitDefFile(const Model& model) const;
    void syncVisualForm();
    void onVisualConfigEdited();

    EditorContext* context_ = nullptr;
    UnitVisualForm* visualForm_ = nullptr;
    bool refreshing_ = false;
    bool visualSyncing_ = false;
    QString lastAnnouncedWarning_;
};

} // namespace rme::ui
