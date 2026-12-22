#include "app/ToolboxMenu.h"

#include "renderer/ViewportWidget.h"

#include <QAction>
#include <QDockWidget>
#include <QHash>
#include <QMainWindow>
#include <QMenu>
#include <QMenuBar>
#include <QPointer>
#include <QSettings>
#include <QSignalBlocker>
#include <QStatusBar>
#include <QToolBar>
#include <QWidget>

#include <memory>
#include <utility>
#include <vector>

namespace rme::ui {

namespace {

QString panelActionObjectName(const QString& key) {
    return QStringLiteral("rmeToolboxPanel_") + key;
}

QString viewportActionObjectName(const QString& key) {
    return QStringLiteral("rmeToolboxViewport_") + key;
}

QString panelSettingsPath(const QString& key) {
    return QStringLiteral("toolbox/panel/") + key;
}

QString viewportSettingsPath(const QString& key) {
    return QStringLiteral("toolbox/viewport/") + key;
}

QString toggleToolTip(const QString& label, bool viewport) {
    return viewport ? QStringLiteral("Show or hide %1 in the viewport").arg(label)
                    : QStringLiteral("Show or hide %1").arg(label);
}

} // namespace

struct ToolboxMenu::Impl {
    enum class Kind {
        DockPanel,
        WidgetPanel,
        ToolBars,
        StatusBar,
        Viewport,
    };

    struct Entry {
        QString key;
        Kind kind = Kind::WidgetPanel;
        QPointer<QAction> action;
        QPointer<QDockWidget> dock;
        QPointer<QWidget> panel;
        QList<QPointer<QToolBar>> toolBars;
        std::function<bool()> getter;
        std::function<void(bool)> setter;
    };

    QPointer<QMainWindow> window;
    QPointer<rme::renderer::ViewportWidget> viewport;
    QPointer<QMenu> menu;
    QPointer<QMenu> overlaysMenu;
    std::vector<std::unique_ptr<Entry>> entries;
    QHash<QString, Entry*> byKey;

    QString settingsPath(const Entry& entry) const {
        return entry.kind == Kind::Viewport ? viewportSettingsPath(entry.key)
                                            : panelSettingsPath(entry.key);
    }

    Entry* remember(std::unique_ptr<Entry> entry) {
        Entry* raw = entry.get();
        entries.push_back(std::move(entry));
        byKey.insert(raw->key, raw);
        return raw;
    }

    void appendActionToMenu(Entry& entry) {
        QAction* act = entry.action.data();
        if (!act) return;
        if (entry.kind == Kind::Viewport) {
            if (overlaysMenu) overlaysMenu->addAction(act);
        } else if (menu) {
            menu->addAction(act);
        }
    }

    void applyState(Entry& entry, bool checked) {
        QAction* act = entry.action.data();
        if (!act) {
            applyToggled(entry, checked);
            return;
        }
        const QSignalBlocker blocker(act);
        act->setChecked(checked);
        applyToggled(entry, checked);
    }

    void applyToggled(const Entry& entry, bool checked) {
        switch (entry.kind) {
        case Kind::DockPanel:
            if (entry.dock) entry.dock->setVisible(checked);
            break;
        case Kind::WidgetPanel:
            if (entry.panel) entry.panel->setVisible(checked);
            break;
        case Kind::ToolBars:
            for (const QPointer<QToolBar>& toolBar : entry.toolBars) {
                if (toolBar) toolBar->setVisible(checked);
            }
            break;
        case Kind::StatusBar:
            if (window) {
                if (QStatusBar* statusBar = window->statusBar()) {
                    statusBar->setVisible(checked);
                }
            }
            break;
        case Kind::Viewport:
            if (entry.setter) entry.setter(checked);
            break;
        }
    }

    bool currentState(const Entry& entry) const {
        switch (entry.kind) {
        case Kind::DockPanel:
            return entry.dock && !entry.dock->isHidden();
        case Kind::WidgetPanel:
            return entry.panel && !entry.panel->isHidden();
        case Kind::ToolBars:
            for (const QPointer<QToolBar>& toolBar : entry.toolBars) {
                if (toolBar && !toolBar->isHidden()) return true;
            }
            return false;
        case Kind::StatusBar:
            if (!window) return false;
            if (QStatusBar* statusBar = window->statusBar()) {
                return !statusBar->isHidden();
            }
            return false;
        case Kind::Viewport:
            return entry.getter ? entry.getter() : false;
        }
        return false;
    }
};

ToolboxMenu::ToolboxMenu(QMainWindow* window, rme::renderer::ViewportWidget* viewport,
                         QObject* parent)
    : QObject(parent), d_(std::make_unique<Impl>()) {
    d_->window = window;
    d_->viewport = viewport;
}

ToolboxMenu::~ToolboxMenu() = default;

QMenu* ToolboxMenu::createMenu() {
    if (d_->menu) return d_->menu.data();
    if (!d_->window) return nullptr;
    QMenuBar* menuBar = d_->window->menuBar();
    if (!menuBar) return nullptr;

    QMenu* toolboxMenu = menuBar->addMenu(QStringLiteral("Toolbox"));
    if (!toolboxMenu) return nullptr;
    toolboxMenu->setObjectName(QStringLiteral("rmeToolboxMenu"));

    QMenu* overlaysMenu = toolboxMenu->addMenu(QStringLiteral("Viewport Overlays"));
    if (overlaysMenu) {
        overlaysMenu->setObjectName(QStringLiteral("rmeToolboxViewportOverlaysMenu"));
    }

    d_->menu = toolboxMenu;
    d_->overlaysMenu = overlaysMenu;
    return toolboxMenu;
}

QMenu* ToolboxMenu::menu() const {
    return d_->menu.data();
}

QMenu* ToolboxMenu::viewportOverlaysMenu() const {
    return d_->overlaysMenu.data();
}

QAction* ToolboxMenu::addPanelToggle(const QString& key, const QString& label, QDockWidget* dock) {
    if (!dock) return nullptr;
    createMenu();

    QAction* toggle = dock->toggleViewAction();
    if (!toggle) return nullptr;
    const QString tooltip = toggleToolTip(label, false);
    toggle->setObjectName(panelActionObjectName(key));
    toggle->setText(label);
    toggle->setToolTip(tooltip);
    toggle->setStatusTip(tooltip);
    toggle->setCheckable(true);

    auto entry = std::make_unique<Impl::Entry>();
    entry->key = key;
    entry->kind = Impl::Kind::DockPanel;
    entry->action = toggle;
    entry->dock = dock;
    Impl::Entry* raw = d_->remember(std::move(entry));

    {
        const QSignalBlocker blocker(toggle);
        toggle->setChecked(!dock->isHidden());
    }
    d_->appendActionToMenu(*raw);
    connect(toggle, &QAction::toggled, this, [this, raw](bool checked) {
        d_->applyToggled(*raw, checked);
    });
    return toggle;
}

QAction* ToolboxMenu::addPanelToggle(const QString& key, const QString& label, QWidget* panel) {
    if (!panel) return nullptr;
    createMenu();

    auto* act = new QAction(label, this);
    const QString tooltip = toggleToolTip(label, false);
    act->setObjectName(panelActionObjectName(key));
    act->setToolTip(tooltip);
    act->setStatusTip(tooltip);
    act->setCheckable(true);

    auto entry = std::make_unique<Impl::Entry>();
    entry->key = key;
    entry->kind = Impl::Kind::WidgetPanel;
    entry->action = act;
    entry->panel = panel;
    Impl::Entry* raw = d_->remember(std::move(entry));

    {
        const QSignalBlocker blocker(act);
        act->setChecked(!panel->isHidden());
    }
    d_->appendActionToMenu(*raw);
    connect(act, &QAction::toggled, this, [this, raw](bool checked) {
        d_->applyToggled(*raw, checked);
    });
    return act;
}

QAction* ToolboxMenu::addToolBarToggle(const QString& key, const QString& label,
                                       const QList<QToolBar*>& toolBars) {
    createMenu();

    auto* act = new QAction(label, this);
    const QString tooltip = toggleToolTip(label, false);
    act->setObjectName(panelActionObjectName(key));
    act->setToolTip(tooltip);
    act->setStatusTip(tooltip);
    act->setCheckable(true);

    auto entry = std::make_unique<Impl::Entry>();
    entry->key = key;
    entry->kind = Impl::Kind::ToolBars;
    entry->action = act;
    for (QToolBar* toolBar : toolBars) {
        if (toolBar) entry->toolBars.append(toolBar);
    }
    Impl::Entry* raw = d_->remember(std::move(entry));

    {
        const QSignalBlocker blocker(act);
        act->setChecked(d_->currentState(*raw));
    }
    d_->appendActionToMenu(*raw);
    connect(act, &QAction::toggled, this, [this, raw](bool checked) {
        d_->applyToggled(*raw, checked);
    });
    return act;
}

QAction* ToolboxMenu::addStatusBarToggle(const QString& key, const QString& label) {
    createMenu();

    auto* act = new QAction(label, this);
    const QString tooltip = toggleToolTip(label, false);
    act->setObjectName(panelActionObjectName(key));
    act->setToolTip(tooltip);
    act->setStatusTip(tooltip);
    act->setCheckable(true);

    auto entry = std::make_unique<Impl::Entry>();
    entry->key = key;
    entry->kind = Impl::Kind::StatusBar;
    entry->action = act;
    Impl::Entry* raw = d_->remember(std::move(entry));

    {
        const QSignalBlocker blocker(act);
        act->setChecked(d_->currentState(*raw));
    }
    d_->appendActionToMenu(*raw);
    connect(act, &QAction::toggled, this, [this, raw](bool checked) {
        d_->applyToggled(*raw, checked);
    });
    return act;
}

QAction* ToolboxMenu::addViewportToggle(const QString& key, const QString& label,
                                        bool rme::renderer::ViewportOptions::* member) {
    if (member == nullptr) {
        return addViewportToggle(key, label, [] { return false; }, [](bool) {});
    }
    createMenu();

    auto* act = new QAction(label, this);
    const QString tooltip = toggleToolTip(label, true);
    act->setObjectName(viewportActionObjectName(key));
    act->setToolTip(tooltip);
    act->setStatusTip(tooltip);
    act->setCheckable(true);

    auto entry = std::make_unique<Impl::Entry>();
    entry->key = key;
    entry->kind = Impl::Kind::Viewport;
    entry->action = act;
    entry->getter = [this, member]() -> bool {
        if (!d_->viewport) return false;
        const rme::renderer::ViewportOptions& options = d_->viewport->viewportOptions();
        return options.*member;
    };
    entry->setter = [this, member](bool checked) {
        if (!d_->viewport) return;
        rme::renderer::ViewportOptions options = d_->viewport->viewportOptions();
        options.*member = checked;
        d_->viewport->setViewportOptions(options);
        d_->viewport->update();
    };
    Impl::Entry* raw = d_->remember(std::move(entry));

    {
        const QSignalBlocker blocker(act);
        act->setChecked(d_->currentState(*raw));
    }
    d_->appendActionToMenu(*raw);
    connect(act, &QAction::toggled, this, [this, raw](bool checked) {
        d_->applyToggled(*raw, checked);
    });
    return act;
}

QAction* ToolboxMenu::addViewportToggle(const QString& key, const QString& label,
                                        std::function<bool()> getter,
                                        std::function<void(bool)> setter) {
    createMenu();

    auto* act = new QAction(label, this);
    const QString tooltip = toggleToolTip(label, true);
    act->setObjectName(viewportActionObjectName(key));
    act->setToolTip(tooltip);
    act->setStatusTip(tooltip);
    act->setCheckable(true);

    auto entry = std::make_unique<Impl::Entry>();
    entry->key = key;
    entry->kind = Impl::Kind::Viewport;
    entry->action = act;
    entry->getter = std::move(getter);
    entry->setter = std::move(setter);
    Impl::Entry* raw = d_->remember(std::move(entry));

    {
        const QSignalBlocker blocker(act);
        act->setChecked(d_->currentState(*raw));
    }
    d_->appendActionToMenu(*raw);
    connect(act, &QAction::toggled, this, [this, raw](bool checked) {
        d_->applyToggled(*raw, checked);
    });
    return act;
}

QAction* ToolboxMenu::action(const QString& key) const {
    Impl::Entry* entry = d_->byKey.value(key, nullptr);
    return entry && entry->action ? entry->action.data() : nullptr;
}

void ToolboxMenu::saveSettings(QSettings& settings) const {
    for (const std::unique_ptr<Impl::Entry>& entry : d_->entries) {
        if (!entry || !entry->action) continue;
        settings.setValue(d_->settingsPath(*entry), entry->action->isChecked());
    }
}

void ToolboxMenu::restoreSettings(QSettings& settings) {
    for (const std::unique_ptr<Impl::Entry>& entry : d_->entries) {
        if (!entry || !entry->action) continue;
        const QString path = d_->settingsPath(*entry);
        if (!settings.contains(path)) continue;
        d_->applyState(*entry, settings.value(path).toBool());
    }
    syncFromState();
}

void ToolboxMenu::syncFromState() {
    for (const std::unique_ptr<Impl::Entry>& entry : d_->entries) {
        if (!entry) continue;
        QAction* act = entry->action.data();
        if (!act) continue;
        const bool checked = d_->currentState(*entry);
        const QSignalBlocker blocker(act);
        act->setChecked(checked);
    }
}

} // namespace rme::ui
