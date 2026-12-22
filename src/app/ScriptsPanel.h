#pragma once

#include "app/EditorContext.h"

#include <QString>
#include <QWidget>
#include <memory>

namespace rme::ui {

/// Right-panel "Скрипты" tab: integrated file generator/workspace, Lua editor
/// with Code/Visual modes, piece role assignment, validation, diff-protected
/// regeneration and game project export.
class ScriptsPanel : public QWidget {
    Q_OBJECT
public:
    explicit ScriptsPanel(EditorContext* context, QWidget* parent = nullptr);
    ~ScriptsPanel() override;

    /// Commits any unsaved editor buffers into model.scripting so project
    /// save/autosave/export includes created Lua files. Returns true when
    /// commits succeeded.
    bool flushPendingEdits();

    /// Updates UI after workspace expansion state change (button label etc.).
    void setFullWorkspaceExpanded(bool expanded);
    bool isFullWorkspaceExpanded() const noexcept;

    /// Updates detach/reattach controls when the visual editor is moved
    /// between the main workspace and its own window.
    void setDetached(bool detached);
    bool isDetached() const noexcept;

public slots:
    void refresh();

signals:
    void statusMessage(const QString& message, int timeoutMs = 5000);
    void logMessage(const QString& message, int severity); // 0 info,1 warn,2 error,3 success
    void workspaceExpandRequested(bool expanded);
    void detachRequested();
    void reattachRequested();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace rme::ui
