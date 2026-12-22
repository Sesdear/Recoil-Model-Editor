#pragma once

#include <QMainWindow>

class QAction;
class QCloseEvent;
class QDockWidget;
class QSettings;
class QShowEvent;
class QToolBar;

namespace rme::ui {

/// Отдельное окно визуального редактора: временно размещает существующий
/// ScriptsPanel (и, при необходимости, AnimationPanel) без владения данными.
class VisualEditorWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit VisualEditorWindow(QWidget* parent = nullptr);
    ~VisualEditorWindow() override;

    void setEditorWidget(QWidget* widget);
    QWidget* editorWidget() const;
    QWidget* takeEditorWidget();

    void setAnimationWidget(QWidget* widget);
    QWidget* takeAnimationWidget();

    void setDetachedActive(bool active);
    bool isDetachedActive() const noexcept;

    void setFullScreenMode(bool fullscreen);
    bool isFullScreenMode() const noexcept;

    void setCloseAllowed(bool allowed);

    void saveSettings(QSettings& settings) const;
    void restoreSettings(QSettings& settings);

    QAction* reattachAction() const;
    QAction* fullScreenAction() const;
    QDockWidget* animationDock() const;

signals:
    void reattachRequested();
    void fullScreenChanged(bool fullscreen);

protected:
    void closeEvent(QCloseEvent* event) override;
    void showEvent(QShowEvent* event) override;

private:
    void applyFullScreenToWindow();
    void updateFullScreenAction();
    void resetDefaultGeometry();

    QAction* reattachAction_ = nullptr;
    QAction* fullScreenAction_ = nullptr;
    QToolBar* toolBar_ = nullptr;
    QDockWidget* animationDock_ = nullptr;
    bool detachedActive_ = false;
    bool fullScreenMode_ = false;
    bool applyingFullScreen_ = false;
    bool closeAllowed_ = false;
};

} // namespace rme::ui
