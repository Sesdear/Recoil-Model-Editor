#include "app/VisualEditorWindow.h"

#include <QAction>
#include <QByteArray>
#include <QCloseEvent>
#include <QDockWidget>
#include <QGuiApplication>
#include <QPoint>
#include <QRect>
#include <QScreen>
#include <QSettings>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QString>
#include <QToolBar>
#include <QVariant>

namespace rme::ui {
namespace {

constexpr int kDefaultWidth = 1100;
constexpr int kDefaultHeight = 820;
constexpr int kMinimumWidth = 640;
constexpr int kMinimumHeight = 480;

} // namespace

VisualEditorWindow::VisualEditorWindow(QWidget* parent)
    : QMainWindow(parent) {
    setObjectName(QStringLiteral("rmeVisualEditorWindow"));
    setWindowTitle(QStringLiteral("Recoil Model Editor — Визуальный редактор"));
    setMinimumSize(kMinimumWidth, kMinimumHeight);
    resize(kDefaultWidth, kDefaultHeight);

    toolBar_ = addToolBar(QStringLiteral("Визуальный редактор"));
    toolBar_->setObjectName(QStringLiteral("rmeVisualEditorToolbar"));

    reattachAction_ = new QAction(QStringLiteral("В основное окно"), this);
    reattachAction_->setObjectName(QStringLiteral("rmeVisualEditorReattachAction"));
    reattachAction_->setToolTip(QStringLiteral("Вернуть визуальный редактор в основное окно"));
    connect(reattachAction_, &QAction::triggered, this, [this]() {
        emit reattachRequested();
    });

    fullScreenAction_ = new QAction(QStringLiteral("Развернуть"), this);
    fullScreenAction_->setObjectName(QStringLiteral("rmeVisualEditorFullscreenAction"));
    fullScreenAction_->setCheckable(true);
    fullScreenAction_->setToolTip(QStringLiteral("Развернуть визуальный редактор на весь экран"));
    connect(fullScreenAction_, &QAction::toggled, this, [this](bool checked) {
        setFullScreenMode(checked);
    });

    toolBar_->addAction(reattachAction_);
    toolBar_->addAction(fullScreenAction_);

    animationDock_ = new QDockWidget(QStringLiteral("Анимации"), this);
    animationDock_->setObjectName(QStringLiteral("rmeVisualEditorAnimationDock"));
    animationDock_->setFeatures(QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetFloatable
                                | QDockWidget::DockWidgetClosable);
    animationDock_->setAllowedAreas(Qt::AllDockWidgetAreas);
    addDockWidget(Qt::RightDockWidgetArea, animationDock_);
    animationDock_->hide();
}

VisualEditorWindow::~VisualEditorWindow() {
    // Панели принадлежат MainWindow; не позволяем базовому деструктору удалить их.
    takeEditorWidget();
    takeAnimationWidget();
}

void VisualEditorWindow::setEditorWidget(QWidget* widget) {
    if (centralWidget() == widget) {
        if (widget) {
            widget->show();
        }
        return;
    }
    if (QWidget* previous = takeCentralWidget()) {
        previous->setParent(nullptr);
    }
    if (!widget) {
        return;
    }
    setCentralWidget(widget);
    widget->show();
}

QWidget* VisualEditorWindow::editorWidget() const {
    return centralWidget();
}

QWidget* VisualEditorWindow::takeEditorWidget() {
    return takeCentralWidget();
}

void VisualEditorWindow::setAnimationWidget(QWidget* widget) {
    if (!animationDock_) {
        return;
    }
    if (animationDock_->widget() == widget) {
        if (widget) {
            animationDock_->show();
            widget->show();
        } else {
            animationDock_->hide();
        }
        return;
    }
    if (QWidget* previous = animationDock_->widget()) {
        animationDock_->setWidget(nullptr);
        previous->setParent(nullptr);
    }
    if (!widget) {
        animationDock_->hide();
        return;
    }
    animationDock_->setWidget(widget);
    animationDock_->show();
    widget->show();
}

QWidget* VisualEditorWindow::takeAnimationWidget() {
    if (!animationDock_) {
        return nullptr;
    }
    QWidget* widget = animationDock_->widget();
    animationDock_->setWidget(nullptr);
    animationDock_->hide();
    if (widget) {
        widget->setParent(nullptr);
    }
    return widget;
}

void VisualEditorWindow::setDetachedActive(bool active) {
    detachedActive_ = active;
    setWindowTitle(QStringLiteral("Recoil Model Editor — Визуальный редактор"));
    if (detachedActive_ && isVisible()) {
        applyFullScreenToWindow();
        updateFullScreenAction();
    }
}

bool VisualEditorWindow::isDetachedActive() const noexcept {
    return detachedActive_;
}

void VisualEditorWindow::setFullScreenMode(bool fullscreen) {
    const bool changed = (fullScreenMode_ != fullscreen);
    fullScreenMode_ = fullscreen;
    if (isVisible()) {
        applyFullScreenToWindow();
    }
    updateFullScreenAction();
    if (changed) {
        emit fullScreenChanged(fullscreen);
    }
}

bool VisualEditorWindow::isFullScreenMode() const noexcept {
    return fullScreenMode_ || isFullScreen();
}

void VisualEditorWindow::setCloseAllowed(bool allowed) {
    closeAllowed_ = allowed;
}

void VisualEditorWindow::saveSettings(QSettings& settings) const {
    settings.setValue(QStringLiteral("visualEditor/geometry"), saveGeometry());
    settings.setValue(QStringLiteral("visualEditor/state"), saveState());
    settings.setValue(QStringLiteral("visualEditor/fullscreen"), isFullScreenMode());
    settings.setValue(QStringLiteral("visualEditor/detached"), detachedActive_);
}

void VisualEditorWindow::restoreSettings(QSettings& settings) {
    const QByteArray geometry = settings.value(QStringLiteral("visualEditor/geometry")).toByteArray();
    if (geometry.isEmpty() || !restoreGeometry(geometry)) {
        resetDefaultGeometry();
    }

    const QByteArray state = settings.value(QStringLiteral("visualEditor/state")).toByteArray();
    if (!state.isEmpty()) {
        restoreState(state);
    }
    if (animationDock_ && !animationDock_->widget()) {
        animationDock_->hide();
    }

    setDetachedActive(settings.value(QStringLiteral("visualEditor/detached"), false).toBool());

    fullScreenMode_ = settings.value(QStringLiteral("visualEditor/fullscreen"), false).toBool();
    if (detachedActive_ && isVisible()) {
        applyFullScreenToWindow();
    }
    updateFullScreenAction();
}

QAction* VisualEditorWindow::reattachAction() const {
    return reattachAction_;
}

QAction* VisualEditorWindow::fullScreenAction() const {
    return fullScreenAction_;
}

QDockWidget* VisualEditorWindow::animationDock() const {
    return animationDock_;
}

void VisualEditorWindow::closeEvent(QCloseEvent* event) {
    if (!closeAllowed_) {
        event->ignore();
        emit reattachRequested();
        return;
    }
    event->accept();
}

void VisualEditorWindow::showEvent(QShowEvent* event) {
    QMainWindow::showEvent(event);
    if (fullScreenMode_ && !isFullScreen() && !applyingFullScreen_) {
        applyingFullScreen_ = true;
        showFullScreen();
        applyingFullScreen_ = false;
    }
}

void VisualEditorWindow::applyFullScreenToWindow() {
    if (fullScreenMode_) {
        if (!isFullScreen()) {
            showFullScreen();
        }
    } else if (isFullScreen()) {
        showNormal();
    }
}

void VisualEditorWindow::updateFullScreenAction() {
    if (!fullScreenAction_) {
        return;
    }
    const QSignalBlocker blocker(fullScreenAction_);
    const bool fullscreen = fullScreenMode_ || isFullScreen();
    fullScreenAction_->setChecked(fullscreen);
    fullScreenAction_->setText(fullscreen ? QStringLiteral("Вернуть") : QStringLiteral("Развернуть"));
    fullScreenAction_->setToolTip(fullscreen
        ? QStringLiteral("Вернуть обычный размер окна")
        : QStringLiteral("Развернуть визуальный редактор на весь экран"));
}

void VisualEditorWindow::resetDefaultGeometry() {
    if (const QScreen* screen = QGuiApplication::primaryScreen()) {
        const QRect available = screen->availableGeometry();
        const int width = qMax(minimumWidth(), qMin(kDefaultWidth, available.width()));
        const int height = qMax(minimumHeight(), qMin(kDefaultHeight, available.height()));
        resize(width, height);
        move(available.center() - QPoint(width / 2, height / 2));
        return;
    }
    resize(kDefaultWidth, kDefaultHeight);
}

} // namespace rme::ui
