#pragma once

#include <QAction>
#include <QList>
#include <QObject>
#include <QString>

#include <functional>
#include <memory>

class QDockWidget;
class QMainWindow;
class QMenu;
class QSettings;
class QToolBar;
class QWidget;

namespace rme::renderer {
class ViewportWidget;
struct ViewportOptions;
} // namespace rme::renderer

namespace rme::ui {

/// Builds and maintains the application "Toolbox" menu: panel, toolbar,
/// status bar and viewport overlay visibility toggles with QSettings
/// persistence.
class ToolboxMenu : public QObject {
    Q_OBJECT
public:
    explicit ToolboxMenu(QMainWindow* window, rme::renderer::ViewportWidget* viewport,
                         QObject* parent = nullptr);
    ~ToolboxMenu() override;

    QMenu* createMenu();
    QMenu* menu() const;
    QMenu* viewportOverlaysMenu() const;

    QAction* addPanelToggle(const QString& key, const QString& label, QDockWidget* dock);
    QAction* addPanelToggle(const QString& key, const QString& label, QWidget* panel);
    QAction* addToolBarToggle(const QString& key, const QString& label,
                              const QList<QToolBar*>& toolBars);
    QAction* addStatusBarToggle(const QString& key, const QString& label);
    QAction* addViewportToggle(const QString& key, const QString& label,
                               bool rme::renderer::ViewportOptions::* member);
    QAction* addViewportToggle(const QString& key, const QString& label,
                               std::function<bool()> getter, std::function<void(bool)> setter);

    QAction* action(const QString& key) const;

    void saveSettings(QSettings& settings) const;
    void restoreSettings(QSettings& settings);
    void syncFromState();

private:
    struct Impl;
    std::unique_ptr<Impl> d_;
};

} // namespace rme::ui
