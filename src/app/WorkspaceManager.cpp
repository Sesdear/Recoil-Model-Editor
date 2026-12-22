#include "app/WorkspaceManager.h"

#include <QAction>
#include <QByteArray>
#include <QDockWidget>
#include <QInputDialog>
#include <QLineEdit>
#include <QMainWindow>
#include <QMenu>
#include <QSettings>
#include <QSignalBlocker>
#include <QStatusBar>
#include <QToolBar>
#include <QUrl>
#include <QVariant>
#include <QVariantMap>
#include <QWidget>

#include <initializer_list>
#include <utility>

namespace rme::ui {
namespace {

const QStringList& builtinNames() {
    static const QStringList names = {
        QStringLiteral("Default"), QStringLiteral("Modeling"), QStringLiteral("Animation"),
        QStringLiteral("Scripting"), QStringLiteral("Texturing"), QStringLiteral("Minimal")};
    return names;
}

QString canonicalBuiltinName(const QString& name) {
    for (const QString& builtin : builtinNames()) {
        if (QString::compare(name, builtin, Qt::CaseInsensitive) == 0) return builtin;
    }
    return {};
}

QString encodedProfileName(const QString& name) {
    return QString::fromLatin1(QUrl::toPercentEncoding(name));
}

QString profileGroup(const QString& name) {
    return QStringLiteral("workspace/profiles/%1").arg(encodedProfileName(name));
}

QString profileKey(const QString& name, const QString& suffix) {
    return profileGroup(name) + QLatin1Char('/') + suffix;
}

bool isValidProfileName(const QString& name) {
    if (name.isEmpty()) return false;
    for (const QChar ch : name) {
        if (ch.isLetterOrNumber() || ch == QLatin1Char(' ') || ch == QLatin1Char('_') ||
            ch == QLatin1Char('-')) {
            continue;
        }
        return false;
    }
    return true;
}

QStringList loadCustomProfileNames() {
    QSettings settings;
    const QStringList raw = settings.value(QStringLiteral("workspace/customProfiles")).toStringList();
    QStringList names;
    for (QString name : raw) {
        name = name.trimmed();
        if (name.isEmpty()) continue;
        if (!canonicalBuiltinName(name).isEmpty()) continue;
        if (names.contains(name)) continue;
        names.append(name);
    }
    names.sort(Qt::CaseInsensitive);
    return names;
}

bool hasDockKey(const QString& key, std::initializer_list<const char*> keys) {
    for (const char* candidate : keys) {
        if (QString::compare(key, QString::fromLatin1(candidate), Qt::CaseInsensitive) == 0) return true;
    }
    return false;
}

} // namespace

struct WorkspaceManager::Impl {
    struct DockEntry {
        QDockWidget* dock = nullptr;
        QString key;
        QString title;
    };

    WorkspaceManager* q = nullptr;
    QMainWindow* window = nullptr;
    QWidget* viewport = nullptr;
    QList<DockEntry> entries;
    std::function<void()> defaultLayoutCallback;
    bool layoutLocked = false;
    QString activeProfile;

    QMenu* menu = nullptr;
    QAction* sepAfterBuiltin = nullptr;
    QAction* sepBeforeCrud = nullptr;
    QAction* sepBeforeLock = nullptr;
    QList<QAction*> builtinActions;
    QList<QAction*> customActions;
    QStringList customActionNames;
    QAction* saveAction = nullptr;
    QAction* renameAction = nullptr;
    QAction* deleteAction = nullptr;
    QAction* lockAction = nullptr;

    QStatusBar* statusBar() const {
        return window ? window->statusBar() : nullptr;
    }

    bool statusBarVisible() const {
        QStatusBar* bar = statusBar();
        return bar ? !bar->isHidden() : true;
    }

    QVariantMap collectDockVisibility() const {
        QVariantMap map;
        for (const DockEntry& entry : entries) {
            if (!entry.dock) continue;
            QString key = entry.dock->objectName();
            if (key.isEmpty()) key = entry.key;
            map.insert(key, !entry.dock->isHidden());
        }
        return map;
    }

    QVariantMap collectToolBarVisibility() const {
        QVariantMap map;
        if (!window) return map;
        const QList<QToolBar*> toolBars = window->findChildren<QToolBar*>();
        for (QToolBar* toolBar : toolBars) {
            if (!toolBar) continue;
            map.insert(toolBar->objectName(), !toolBar->isHidden());
        }
        return map;
    }

    void applyToolBarVisibility(const QVariantMap& map) const {
        if (!window || map.isEmpty()) return;
        const QList<QToolBar*> toolBars = window->findChildren<QToolBar*>();
        for (QToolBar* toolBar : toolBars) {
            if (!toolBar) continue;
            const auto it = map.constFind(toolBar->objectName());
            if (it != map.constEnd()) toolBar->setVisible(it->toBool());
        }
    }

    bool dockVisibleInMap(const QVariantMap& map, const DockEntry& entry, bool* found) const {
        *found = false;
        if (!entry.dock) return true;
        const QString objectName = entry.dock->objectName();
        if (!objectName.isEmpty()) {
            const auto it = map.constFind(objectName);
            if (it != map.constEnd()) {
                *found = true;
                return it->toBool();
            }
        }
        if (!entry.key.isEmpty()) {
            const auto it = map.constFind(entry.key);
            if (it != map.constEnd()) {
                *found = true;
                return it->toBool();
            }
        }
        return true;
    }

    void applyDockFeatures(QDockWidget* dock) const {
        if (!dock) return;
        QDockWidget::DockWidgetFeatures features = QDockWidget::DockWidgetClosable;
        if (!layoutLocked) {
            features = QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetFloatable |
                       QDockWidget::DockWidgetClosable;
        }
        if (dock->features() != features) dock->setFeatures(features);
    }

    void hideAllDocks() const {
        for (const DockEntry& entry : entries) {
            if (entry.dock) entry.dock->setVisible(false);
        }
    }

    void showAllDocks() const {
        for (const DockEntry& entry : entries) {
            if (entry.dock) entry.dock->setVisible(true);
        }
    }

    void showDocks(std::initializer_list<const char*> keys) const {
        for (const DockEntry& entry : entries) {
            if (!entry.dock) continue;
            if (hasDockKey(entry.key, keys)) entry.dock->setVisible(true);
        }
    }

    void resetMenuPointers() {
        menu = nullptr;
        sepAfterBuiltin = nullptr;
        sepBeforeCrud = nullptr;
        sepBeforeLock = nullptr;
        builtinActions.clear();
        customActions.clear();
        customActionNames.clear();
        saveAction = nullptr;
        renameAction = nullptr;
        deleteAction = nullptr;
        lockAction = nullptr;
    }

    void cleanupMenu() {
        if (menu) {
            auto detach = [this](QAction* action) {
                if (!action) return;
                menu->removeAction(action);
                QObject::disconnect(action, nullptr, nullptr, nullptr);
                action->setParent(nullptr);
                action->deleteLater();
            };
            for (QAction* action : builtinActions) detach(action);
            for (QAction* action : customActions) detach(action);
            detach(sepAfterBuiltin);
            detach(sepBeforeCrud);
            detach(saveAction);
            detach(renameAction);
            detach(deleteAction);
            detach(sepBeforeLock);
            detach(lockAction);
            QObject::disconnect(menu, nullptr, q, nullptr);
        }
        resetMenuPointers();
    }

    void rebuildCustomActions() {
        if (!menu) return;
        for (QAction* action : customActions) {
            if (!action) continue;
            menu->removeAction(action);
            QObject::disconnect(action, nullptr, nullptr, nullptr);
            action->setParent(nullptr);
            action->deleteLater();
        }
        customActions.clear();
        customActionNames = loadCustomProfileNames();
        for (const QString& name : customActionNames) {
            auto* action = new QAction(name, menu);
            action->setObjectName(QStringLiteral("rmeWorkspaceProfileCustom_") + name);
            action->setCheckable(true);
            action->setChecked(activeProfile == name);
            QObject::connect(action, &QAction::triggered, q, [this, name]() { applyProfileImpl(name); });
            if (sepBeforeCrud) {
                menu->insertAction(sepBeforeCrud, action);
            } else {
                menu->addAction(action);
            }
            customActions.append(action);
        }
    }

    void refreshProfilesMenuImpl() {
        if (!menu) return;
        const QStringList customs = loadCustomProfileNames();
        if (customs != customActionNames) {
            rebuildCustomActions();
        } else {
            for (int i = 0; i < customActions.size() && i < customActionNames.size(); ++i) {
                QAction* action = customActions.at(i);
                if (!action) continue;
                QSignalBlocker blocker(action);
                action->setChecked(activeProfile == customActionNames.at(i));
            }
        }
        const QStringList& builtins = builtinNames();
        for (int i = 0; i < builtinActions.size() && i < builtins.size(); ++i) {
            QAction* action = builtinActions.at(i);
            if (!action) continue;
            QSignalBlocker blocker(action);
            action->setChecked(activeProfile == builtins.at(i));
        }
        const bool hasCustom = !customs.isEmpty();
        if (renameAction) renameAction->setEnabled(hasCustom);
        if (deleteAction) deleteAction->setEnabled(hasCustom);
        if (lockAction) {
            QSignalBlocker blocker(lockAction);
            lockAction->setChecked(layoutLocked);
        }
    }

    void buildMenu(QMenu* target) {
        menu = target;
        QObject::connect(menu, &QMenu::aboutToShow, q, [this]() { refreshProfilesMenuImpl(); });
        QObject::connect(menu, &QObject::destroyed, q, [this]() { resetMenuPointers(); });

        for (const QString& name : builtinNames()) {
            QAction* action = menu->addAction(name);
            action->setObjectName(QStringLiteral("rmeWorkspaceProfile") + name);
            action->setCheckable(true);
            action->setChecked(activeProfile == name);
            QObject::connect(action, &QAction::triggered, q, [this, name]() { applyProfileImpl(name); });
            builtinActions.append(action);
        }
        sepAfterBuiltin = menu->addSeparator();
        sepBeforeCrud = menu->addSeparator();

        saveAction = menu->addAction(QStringLiteral("Сохранить профиль..."));
        saveAction->setObjectName(QStringLiteral("rmeWorkspaceProfileSave"));
        QObject::connect(saveAction, &QAction::triggered, q, [this]() { promptSaveProfile(); });

        renameAction = menu->addAction(QStringLiteral("Переименовать профиль..."));
        renameAction->setObjectName(QStringLiteral("rmeWorkspaceProfileRename"));
        QObject::connect(renameAction, &QAction::triggered, q, [this]() { promptRenameProfile(); });

        deleteAction = menu->addAction(QStringLiteral("Удалить профиль..."));
        deleteAction->setObjectName(QStringLiteral("rmeWorkspaceProfileDelete"));
        QObject::connect(deleteAction, &QAction::triggered, q, [this]() { promptDeleteProfile(); });

        sepBeforeLock = menu->addSeparator();
        lockAction = menu->addAction(QStringLiteral("Закрепить панели"));
        lockAction->setObjectName(QStringLiteral("rmeWorkspaceLockLayout"));
        lockAction->setCheckable(true);
        lockAction->setChecked(layoutLocked);
        QObject::connect(lockAction, &QAction::toggled, q, [this](bool checked) { setLayoutLockedImpl(checked); });

        rebuildCustomActions();
        refreshProfilesMenuImpl();
    }

    void populateProfilesMenuImpl(QMenu* target) {
        if (!target) return;
        if (menu == target) {
            refreshProfilesMenuImpl();
            return;
        }
        cleanupMenu();
        buildMenu(target);
    }

    void applyProfileImpl(const QString& rawName) {
        const QString name = rawName.trimmed();
        if (name.isEmpty()) return;

        const QString builtin = canonicalBuiltinName(name);
        if (!builtin.isEmpty()) {
            if (builtin == QStringLiteral("Default")) {
                if (defaultLayoutCallback) defaultLayoutCallback();
                showAllDocks();
            } else if (builtin == QStringLiteral("Modeling") || builtin == QStringLiteral("Minimal")) {
                hideAllDocks();
            } else {
                hideAllDocks();
                if (builtin == QStringLiteral("Animation")) {
                    showDocks({"animations", "timeline", "sceneTree", "inspector"});
                } else if (builtin == QStringLiteral("Scripting")) {
                    showDocks({"scripts", "visualEditor", "logs", "inspector"});
                } else if (builtin == QStringLiteral("Texturing")) {
                    showDocks({"textures", "inspector", "sceneTree"});
                }
            }
            activeProfile = builtin;
            QSettings settings;
            settings.setValue(QStringLiteral("workspace/lastProfile"), activeProfile);
            settings.sync();
            refreshProfilesMenuImpl();
            if (viewport) viewport->update();
            return;
        }

        const QStringList customs = loadCustomProfileNames();
        if (!customs.contains(name)) return;

        QSettings settings;
        const QByteArray state = settings.value(profileKey(name, QStringLiteral("state"))).toByteArray();
        if (window) {
            if (!state.isEmpty()) window->restoreState(state);

            const QVariantMap toolbarMap =
                settings.value(profileKey(name, QStringLiteral("toolbarVisibility"))).toMap();
            applyToolBarVisibility(toolbarMap);

            const QString statusKey = profileKey(name, QStringLiteral("statusBarVisible"));
            if (settings.contains(statusKey)) {
                if (QStatusBar* bar = statusBar()) bar->setVisible(settings.value(statusKey).toBool());
            }

            const QVariantMap dockMap =
                settings.value(profileKey(name, QStringLiteral("dockVisibility"))).toMap();
            for (const DockEntry& entry : entries) {
                if (!entry.dock) continue;
                bool found = false;
                const bool visible = dockVisibleInMap(dockMap, entry, &found);
                if (found) entry.dock->setVisible(visible);
            }
        }
        activeProfile = name;
        settings.setValue(QStringLiteral("workspace/lastProfile"), activeProfile);
        settings.sync();
        refreshProfilesMenuImpl();
        if (viewport) viewport->update();
    }

    bool saveCustomProfileImpl(const QString& rawName) {
        const QString name = rawName.trimmed();
        if (!isValidProfileName(name)) return false;
        if (!canonicalBuiltinName(name).isEmpty()) return false;

        QStringList names = loadCustomProfileNames();
        const bool alreadyExists = names.contains(name);
        // Names are compared case-insensitively across platforms/settings backends.
        for (const QString& existing : names) {
            if (existing == name) continue;
            if (QString::compare(existing, name, Qt::CaseInsensitive) == 0) return false;
        }

        QSettings settings;
        const QString group = profileGroup(name);
        settings.setValue(group + QStringLiteral("/state"), window ? window->saveState() : QByteArray());
        settings.setValue(group + QStringLiteral("/dockVisibility"), collectDockVisibility());
        settings.setValue(group + QStringLiteral("/toolbarVisibility"), collectToolBarVisibility());
        settings.setValue(group + QStringLiteral("/statusBarVisible"), statusBarVisible());
        if (!alreadyExists) names.append(name);
        names.sort(Qt::CaseInsensitive);
        settings.setValue(QStringLiteral("workspace/customProfiles"), names);
        settings.sync();
        refreshProfilesMenuImpl();
        return true;
    }

    bool renameCustomProfileImpl(const QString& rawOldName, const QString& rawNewName) {
        const QString oldName = rawOldName.trimmed();
        const QString newName = rawNewName.trimmed();
        if (oldName.isEmpty() || newName.isEmpty()) return false;
        if (!canonicalBuiltinName(oldName).isEmpty() || !canonicalBuiltinName(newName).isEmpty()) return false;
        if (!isValidProfileName(newName)) return false;

        QStringList names = loadCustomProfileNames();
        if (!names.contains(oldName)) return false;
        if (oldName == newName) return true;
        if (names.contains(newName)) return false;
        for (const QString& existing : names) {
            if (existing == oldName) continue;
            if (QString::compare(existing, newName, Qt::CaseInsensitive) == 0) return false;
        }

        QSettings settings;
        const QString oldGroup = profileGroup(oldName);
        const QString oldPrefix = oldGroup + QLatin1Char('/');
        const QString newGroup = profileGroup(newName);
        const QStringList keys = settings.allKeys();
        for (const QString& key : keys) {
            if (!key.startsWith(oldPrefix)) continue;
            const QString suffix = key.mid(oldPrefix.size());
            settings.setValue(newGroup + QLatin1Char('/') + suffix, settings.value(key));
        }
        settings.remove(oldGroup);

        names.removeAll(oldName);
        names.append(newName);
        names.sort(Qt::CaseInsensitive);
        settings.setValue(QStringLiteral("workspace/customProfiles"), names);
        if (activeProfile == oldName) {
            activeProfile = newName;
            settings.setValue(QStringLiteral("workspace/lastProfile"), activeProfile);
        }
        settings.sync();
        refreshProfilesMenuImpl();
        return true;
    }

    bool deleteCustomProfileImpl(const QString& rawName) {
        const QString name = rawName.trimmed();
        if (name.isEmpty()) return false;
        if (!canonicalBuiltinName(name).isEmpty()) return false;

        QStringList names = loadCustomProfileNames();
        if (!names.contains(name)) return false;

        QSettings settings;
        settings.remove(profileGroup(name));
        names.removeAll(name);
        settings.setValue(QStringLiteral("workspace/customProfiles"), names);
        if (activeProfile == name) {
            activeProfile.clear();
            settings.remove(QStringLiteral("workspace/lastProfile"));
        }
        settings.sync();
        refreshProfilesMenuImpl();
        return true;
    }

    void setLayoutLockedImpl(bool locked) {
        layoutLocked = locked;
        for (const DockEntry& entry : entries) {
            if (entry.dock) applyDockFeatures(entry.dock);
        }
        QSettings settings;
        settings.setValue(QStringLiteral("workspace/layoutLocked"), locked);
        settings.sync();
        if (lockAction) {
            QSignalBlocker blocker(lockAction);
            lockAction->setChecked(locked);
        }
    }

    void promptSaveProfile() {
        if (!window) return;
        bool ok = false;
        const QString name = QInputDialog::getText(window, QStringLiteral("Сохранить профиль"),
                                                   QStringLiteral("Имя профиля:"), QLineEdit::Normal,
                                                   QString(), &ok);
        if (!ok) return;
        saveCustomProfileImpl(name);
    }

    void promptRenameProfile() {
        if (!window) return;
        const QStringList names = loadCustomProfileNames();
        if (names.isEmpty()) return;
        bool ok = false;
        const QString oldName = QInputDialog::getItem(window, QStringLiteral("Переименовать профиль"),
                                                      QStringLiteral("Профиль:"), names, 0, false, &ok);
        if (!ok || oldName.isEmpty()) return;
        const QString newName = QInputDialog::getText(window, QStringLiteral("Переименовать профиль"),
                                                      QStringLiteral("Новое имя:"), QLineEdit::Normal,
                                                      oldName, &ok);
        if (!ok) return;
        renameCustomProfileImpl(oldName, newName);
    }

    void promptDeleteProfile() {
        if (!window) return;
        const QStringList names = loadCustomProfileNames();
        if (names.isEmpty()) return;
        bool ok = false;
        const QString name = QInputDialog::getItem(window, QStringLiteral("Удалить профиль"),
                                                   QStringLiteral("Профиль:"), names, 0, false, &ok);
        if (!ok || name.isEmpty()) return;
        deleteCustomProfileImpl(name);
    }
};

WorkspaceManager::WorkspaceManager(QMainWindow* window, QWidget* viewport, QObject* parent)
    : QObject(parent), impl_(std::make_unique<Impl>()) {
    setObjectName(QStringLiteral("rmeWorkspaceManager"));
    impl_->q = this;
    impl_->window = window;
    impl_->viewport = viewport;

    QSettings settings;
    impl_->layoutLocked = settings.value(QStringLiteral("workspace/layoutLocked"), false).toBool();
    impl_->activeProfile = settings.value(QStringLiteral("workspace/lastProfile")).toString();
    if (impl_->activeProfile.isEmpty() && !settings.contains(QStringLiteral("workspace/lastProfile"))) {
        impl_->activeProfile = QStringLiteral("Default");
    }
    if (!impl_->activeProfile.isEmpty()) {
        const QString builtin = canonicalBuiltinName(impl_->activeProfile);
        if (!builtin.isEmpty()) {
            impl_->activeProfile = builtin;
        } else if (!loadCustomProfileNames().contains(impl_->activeProfile)) {
            impl_->activeProfile.clear();
        }
    }
}

WorkspaceManager::~WorkspaceManager() {
    if (impl_ && impl_->menu) {
        QObject::disconnect(impl_->menu, nullptr, this, nullptr);
    }
}

void WorkspaceManager::registerDock(QDockWidget* dock, const QString& key, const QString& title) {
    if (!impl_ || !dock) return;
    for (Impl::DockEntry& entry : impl_->entries) {
        if (entry.dock == dock) {
            entry.key = key;
            entry.title = title.isEmpty() ? dock->windowTitle() : title;
            if (impl_->layoutLocked) impl_->applyDockFeatures(dock);
            return;
        }
    }
    Impl::DockEntry entry;
    entry.dock = dock;
    entry.key = key;
    entry.title = title.isEmpty() ? dock->windowTitle() : title;
    impl_->entries.append(entry);
    if (impl_->layoutLocked) impl_->applyDockFeatures(dock);
}

QList<QDockWidget*> WorkspaceManager::docks() const {
    QList<QDockWidget*> result;
    if (!impl_) return result;
    for (const Impl::DockEntry& entry : impl_->entries) {
        if (entry.dock) result.append(entry.dock);
    }
    return result;
}

void WorkspaceManager::setDefaultLayoutCallback(std::function<void()> callback) {
    if (impl_) impl_->defaultLayoutCallback = std::move(callback);
}

void WorkspaceManager::populateProfilesMenu(QMenu* menu) {
    if (impl_) impl_->populateProfilesMenuImpl(menu);
}

void WorkspaceManager::refreshProfilesMenu() {
    if (impl_) impl_->refreshProfilesMenuImpl();
}

void WorkspaceManager::applyProfile(const QString& name) {
    if (impl_) impl_->applyProfileImpl(name);
}

bool WorkspaceManager::saveCustomProfile(const QString& name) {
    return impl_ && impl_->saveCustomProfileImpl(name);
}

bool WorkspaceManager::renameCustomProfile(const QString& oldName, const QString& newName) {
    return impl_ && impl_->renameCustomProfileImpl(oldName, newName);
}

bool WorkspaceManager::deleteCustomProfile(const QString& name) {
    return impl_ && impl_->deleteCustomProfileImpl(name);
}

QStringList WorkspaceManager::builtinProfileNames() const {
    return builtinNames();
}

QStringList WorkspaceManager::customProfileNames() const {
    return loadCustomProfileNames();
}

QStringList WorkspaceManager::allProfileNames() const {
    QStringList names = builtinNames();
    names.append(loadCustomProfileNames());
    return names;
}

bool WorkspaceManager::isCustomProfile(const QString& name) const {
    if (!canonicalBuiltinName(name).isEmpty()) return false;
    return loadCustomProfileNames().contains(name);
}

void WorkspaceManager::setLayoutLocked(bool locked) {
    if (impl_) impl_->setLayoutLockedImpl(locked);
}

bool WorkspaceManager::isLayoutLocked() const {
    return impl_ && impl_->layoutLocked;
}

void WorkspaceManager::saveWorkspaceSettings() {
    if (!impl_) return;
    QSettings settings;
    if (impl_->window) {
        settings.setValue(QStringLiteral("workspace/currentState"), impl_->window->saveState());
        if (QStatusBar* bar = impl_->statusBar()) {
            settings.setValue(QStringLiteral("workspace/statusBarVisible"), !bar->isHidden());
        }
        settings.setValue(QStringLiteral("workspace/toolbarVisibility"), impl_->collectToolBarVisibility());
    }
    settings.setValue(QStringLiteral("workspace/layoutLocked"), impl_->layoutLocked);
    if (impl_->activeProfile.isEmpty()) {
        settings.remove(QStringLiteral("workspace/lastProfile"));
    } else {
        settings.setValue(QStringLiteral("workspace/lastProfile"), impl_->activeProfile);
    }
    settings.sync();
}

void WorkspaceManager::restoreWorkspaceSettings() {
    if (!impl_) return;
    QSettings settings;
    if (impl_->window) {
        const QByteArray state = settings.value(QStringLiteral("workspace/currentState")).toByteArray();
        if (!state.isEmpty()) impl_->window->restoreState(state);

        const QString statusKey = QStringLiteral("workspace/statusBarVisible");
        if (settings.contains(statusKey)) {
            if (QStatusBar* bar = impl_->statusBar()) bar->setVisible(settings.value(statusKey).toBool());
        }
        const QVariantMap toolbarMap = settings.value(QStringLiteral("workspace/toolbarVisibility")).toMap();
        impl_->applyToolBarVisibility(toolbarMap);
    }
    const bool locked = settings.value(QStringLiteral("workspace/layoutLocked"), false).toBool();
    impl_->setLayoutLockedImpl(locked);

    const QString lastProfileKey = QStringLiteral("workspace/lastProfile");
    if (settings.contains(lastProfileKey)) {
        const QString last = settings.value(lastProfileKey).toString();
        if (last.isEmpty()) {
            impl_->activeProfile.clear();
        } else {
            const QString builtin = canonicalBuiltinName(last);
            impl_->activeProfile = builtin.isEmpty() ? last : builtin;
        }
    }
    impl_->refreshProfilesMenuImpl();
}

QAction* WorkspaceManager::profileAction(const QString& name) const {
    if (!impl_ || !impl_->menu) return nullptr;
    const QString builtin = canonicalBuiltinName(name);
    if (!builtin.isEmpty()) {
        const int index = builtinNames().indexOf(builtin);
        if (index >= 0 && index < impl_->builtinActions.size()) return impl_->builtinActions.at(index);
        return nullptr;
    }
    for (int i = 0; i < impl_->customActions.size() && i < impl_->customActionNames.size(); ++i) {
        if (impl_->customActionNames.at(i) == name) return impl_->customActions.at(i);
    }
    return nullptr;
}

} // namespace rme::ui
