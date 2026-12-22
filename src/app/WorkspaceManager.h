#pragma once

#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>

#include <functional>
#include <memory>

class QAction;
class QDockWidget;
class QMainWindow;
class QMenu;
class QWidget;

namespace rme::ui {

/// Manages workspace layout profiles, dock registration and layout locking.
class WorkspaceManager : public QObject {
    Q_OBJECT
public:
    explicit WorkspaceManager(QMainWindow* window, QWidget* viewport, QObject* parent = nullptr);
    ~WorkspaceManager() override;

    void registerDock(QDockWidget* dock, const QString& key, const QString& title = {});
    QList<QDockWidget*> docks() const;
    void setDefaultLayoutCallback(std::function<void()> callback);

    void populateProfilesMenu(QMenu* menu);
    void refreshProfilesMenu();
    void applyProfile(const QString& name);
    bool saveCustomProfile(const QString& name);
    bool renameCustomProfile(const QString& oldName, const QString& newName);
    bool deleteCustomProfile(const QString& name);
    QStringList builtinProfileNames() const;
    QStringList customProfileNames() const;
    QStringList allProfileNames() const;
    bool isCustomProfile(const QString& name) const;

    void setLayoutLocked(bool locked);
    bool isLayoutLocked() const;

    void saveWorkspaceSettings();
    void restoreWorkspaceSettings();

    QAction* profileAction(const QString& name) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace rme::ui
