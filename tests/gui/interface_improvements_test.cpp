#include "gui_tests.h"

#include "gui_test_support.h"

#include "animation/Animation.h"
#include "app/EditorContext.h"
#include "app/ExportDialog.h"
#include "app/LuaCodeEditor.h"
#include "app/ScriptsPanel.h"
#include "app/TexturePanel.h"
#include "app/TextureSlotEditor.h"
#include "app/UnitVisualForm.h"
#include "app/VisualEditorWindow.h"
#include "app/WorkspaceManager.h"
#include "core/Model.h"
#include "materials/Texture.h"
#include "scripting/ScriptTypes.h"

#include <QAction>
#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDockWidget>
#include <QDoubleSpinBox>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMenuBar>
#include <QPointer>
#include <QPushButton>
#include <QSettings>
#include <QStatusBar>
#include <QTabWidget>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTest>
#include <QToolBar>
#include <QTreeWidget>
#include <QWidget>

#include <string>
#include <vector>

using namespace gui_test;

namespace {

void processEvents() {
    QCoreApplication::processEvents(QEventLoop::AllEvents);
    QCoreApplication::processEvents(QEventLoop::AllEvents);
}

void clearInterfaceSettings() {
    QSettings settings;
    const QStringList keys = settings.allKeys();
    for (const QString& key : keys) {
        if (key.startsWith(QStringLiteral("workspace/")) || key == QStringLiteral("workspace") ||
            key.startsWith(QStringLiteral("visualEditor/")) || key == QStringLiteral("visualEditor") ||
            key.startsWith(QStringLiteral("toolbox/")) || key == QStringLiteral("toolbox") ||
            key.startsWith(QStringLiteral("window/")) || key == QStringLiteral("window")) {
            settings.remove(key);
        }
    }
    settings.sync();
}

QString strippedActionText(const QAction* action) {
    QString text = action != nullptr ? action->text() : QString();
    text.remove(QLatin1Char('&'));
    return text;
}

rme::Model makeScriptUiModel() {
    rme::Model model = makeMainModel();
    model.name = "unit";
    model.exportSettings.unitName = "unit";
    model.exportSettings.side = "ARM";
    model.exportSettings.objectName = "unit.s3o";
    model.exportSettings.scriptName = "unit";
    model.scripting.initialized = true;
    model.scripting.unit.internalName = "unit";
    model.scripting.unit.displayName = "Tank";
    model.scripting.unit.modelName = "unit.s3o";
    model.scripting.unit.scriptName = "unit.lua";
    model.scripting.unit.health = 100.0f;
    model.scripting.unit.metalCost = 120.0f;
    model.scripting.unit.energyCost = 900.0f;
    model.scripting.unit.buildTime = 150.0f;
    model.scripting.unit.speed = 12.0f;
    model.scripting.unit.canMove = true;
    model.scripting.unit.movementClass = "TANK";
    model.scripting.unit.canAttack = true;
    return model;
}

rme::ui::ScriptsPanel* scriptsPanelOf(rme::ui::MainWindow* window) {
    return window != nullptr
               ? window->findChild<rme::ui::ScriptsPanel*>(QStringLiteral("rmeScriptsPanel"))
               : nullptr;
}

rme::ui::LuaCodeEditor* currentScriptEditor(rme::ui::ScriptsPanel* panel) {
    if (panel == nullptr) return nullptr;
    QTabWidget* tabs = panel->findChild<QTabWidget*>(QStringLiteral("rmeScriptFileTabs"));
    if (tabs == nullptr || tabs->currentWidget() == nullptr) return nullptr;
    return qobject_cast<rme::ui::LuaCodeEditor*>(tabs->currentWidget());
}

QStringList contractDockNames() {
    return {
        QStringLiteral("rmeDockScene"),        QStringLiteral("rmeDockInspector"),
        QStringLiteral("rmeDockCollision"),    QStringLiteral("rmeDockTexture"),
        QStringLiteral("rmeDockScripts"),      QStringLiteral("rmeDockVisualEditor"),
        QStringLiteral("rmeDockAnimation"),    QStringLiteral("rmeDockTimeline"),
        QStringLiteral("rmeDockLog"),          QStringLiteral("rmeDockStatistics"),
    };
}

QList<QDockWidget*> findContractDocks(QWidget* window) {
    QList<QDockWidget*> docks;
    for (const QString& name : contractDockNames()) {
        QDockWidget* dock = window != nullptr ? window->findChild<QDockWidget*>(name) : nullptr;
        if (dock == nullptr) return {};
        docks.append(dock);
    }
    return docks;
}

QString panelActionNameForDock(const QString& dockObjectName) {
    if (dockObjectName == QStringLiteral("rmeDockScene")) return QStringLiteral("rmeToolboxPanel_sceneTree");
    if (dockObjectName == QStringLiteral("rmeDockInspector")) return QStringLiteral("rmeToolboxPanel_inspector");
    if (dockObjectName == QStringLiteral("rmeDockCollision")) return QStringLiteral("rmeToolboxPanel_collisions");
    if (dockObjectName == QStringLiteral("rmeDockTexture")) return QStringLiteral("rmeToolboxPanel_textures");
    if (dockObjectName == QStringLiteral("rmeDockScripts")) return QStringLiteral("rmeToolboxPanel_scripts");
    if (dockObjectName == QStringLiteral("rmeDockVisualEditor")) return QStringLiteral("rmeToolboxPanel_visualEditor");
    if (dockObjectName == QStringLiteral("rmeDockAnimation")) return QStringLiteral("rmeToolboxPanel_animations");
    if (dockObjectName == QStringLiteral("rmeDockTimeline")) return QStringLiteral("rmeToolboxPanel_timeline");
    if (dockObjectName == QStringLiteral("rmeDockLog")) return QStringLiteral("rmeToolboxPanel_logs");
    if (dockObjectName == QStringLiteral("rmeDockStatistics")) return QStringLiteral("rmeToolboxPanel_statistics");
    return {};
}

} // namespace

void InterfaceImprovementsTest::initTestCase() {
    clearInterfaceSettings();
}

void InterfaceImprovementsTest::init() {
    clearInterfaceSettings();
}

void InterfaceImprovementsTest::cleanup() {
    clearInterfaceSettings();
}

void InterfaceImprovementsTest::toolboxMenuPanelsAndViewportOverlays() {
    GuiFixture f(makeMainModel());
    f.showAndActivate();

    rme::ui::MainWindow* window = f.window();
    QMenuBar* menuBar = window->menuBar();
    QVERIFY(menuBar != nullptr);

    QMenu* toolboxMenu = window->findChild<QMenu*>(QStringLiteral("rmeToolboxMenu"));
    QVERIFY(toolboxMenu != nullptr);
    QVERIFY(menuBar->actions().contains(toolboxMenu->menuAction()));
    QCOMPARE(strippedActionText(toolboxMenu->menuAction()), QStringLiteral("Toolbox"));

    QMenu* overlaysMenu =
        window->findChild<QMenu*>(QStringLiteral("rmeToolboxViewportOverlaysMenu"));
    QVERIFY(overlaysMenu != nullptr);
    QCOMPARE(strippedActionText(overlaysMenu->menuAction()), QStringLiteral("Viewport Overlays"));
    QVERIFY(toolboxMenu->actions().contains(overlaysMenu->menuAction()));

    struct PanelExpectation {
        const char* objectName;
        const char* text;
    };
    const PanelExpectation panelActions[] = {
        {"rmeToolboxPanel_sceneTree", "Scene Tree"},
        {"rmeToolboxPanel_inspector", "Inspector"},
        {"rmeToolboxPanel_collisions", "Collisions"},
        {"rmeToolboxPanel_textures", "Textures"},
        {"rmeToolboxPanel_scripts", "Scripts"},
        {"rmeToolboxPanel_visualEditor", "Visual Editor"},
        {"rmeToolboxPanel_animations", "Animations"},
        {"rmeToolboxPanel_timeline", "Timeline"},
        {"rmeToolboxPanel_logs", "Logs"},
        {"rmeToolboxPanel_statistics", "Statistics"},
        {"rmeToolboxPanel_toolbar", "Toolbar"},
        {"rmeToolboxPanel_statusBar", "Status Bar"},
    };
    for (const PanelExpectation& expected : panelActions) {
        QAction* action = findAction(window, expected.objectName);
        QVERIFY2(action != nullptr, expected.objectName);
        QVERIFY2(action->isCheckable(), expected.objectName);
        QCOMPARE(strippedActionText(action), QString::fromLatin1(expected.text));
        QVERIFY2(toolboxMenu->actions().contains(action), expected.objectName);
    }

    struct OverlayExpectation {
        const char* objectName;
        const char* text;
        bool rme::renderer::ViewportOptions::* field;
    };
    const OverlayExpectation overlayActions[] = {
        {"rmeToolboxViewport_coordinateGrid", "Coordinate Grid",
         &rme::renderer::ViewportOptions::showGrid},
        {"rmeToolboxViewport_xyzAxis", "XYZ Axis", &rme::renderer::ViewportOptions::showAxes},
        {"rmeToolboxViewport_navigationGizmo", "Navigation Gizmo",
         &rme::renderer::ViewportOptions::showOrientationGizmo},
        {"rmeToolboxViewport_transformGizmo", "Transform Gizmo",
         &rme::renderer::ViewportOptions::showTransformGizmo},
        {"rmeToolboxViewport_boundingBox", "Bounding Box",
         &rme::renderer::ViewportOptions::showBoundingBox},
        {"rmeToolboxViewport_boundingSphere", "Bounding Sphere",
         &rme::renderer::ViewportOptions::showBoundingSphere},
        {"rmeToolboxViewport_collisionVolumes", "Collision Volumes",
         &rme::renderer::ViewportOptions::showCollisions},
        {"rmeToolboxViewport_selectionVolumes", "Selection Volumes",
         &rme::renderer::ViewportOptions::showSelectionVolume},
        {"rmeToolboxViewport_pivotPoints", "Pivot Points", &rme::renderer::ViewportOptions::showPivots},
        {"rmeToolboxViewport_objectNames", "Object Names",
         &rme::renderer::ViewportOptions::showObjectNames},
        {"rmeToolboxViewport_wireframeOverlay", "Wireframe Overlay",
         &rme::renderer::ViewportOptions::showWireframeOverlay},
        {"rmeToolboxViewport_normals", "Normals", &rme::renderer::ViewportOptions::showNormals},
        {"rmeToolboxViewport_fpsCounter", "FPS Counter",
         &rme::renderer::ViewportOptions::showFpsCounter},
    };
    for (const OverlayExpectation& expected : overlayActions) {
        QAction* action = findAction(window, expected.objectName);
        QVERIFY2(action != nullptr, expected.objectName);
        QVERIFY2(action->isCheckable(), expected.objectName);
        QCOMPARE(strippedActionText(action), QString::fromLatin1(expected.text));
        QVERIFY2(overlaysMenu->actions().contains(action), expected.objectName);
    }

    // Every panel toggle must hide and restore its own dock without destroying
    // panel widgets/data or shrinking the central viewport when hidden.
    const QList<QDockWidget*> contractDocks = findContractDocks(window);
    QCOMPARE(contractDocks.size(), contractDockNames().size());
    for (const char* objectName : {"rmeDockScene", "rmeDockInspector", "rmeDockCollision",
                                   "rmeDockTexture", "rmeDockScripts", "rmeDockVisualEditor",
                                   "rmeDockAnimation", "rmeDockTimeline", "rmeDockLog",
                                   "rmeDockStatistics"}) {
        QDockWidget* dock = window->findChild<QDockWidget*>(QString::fromLatin1(objectName));
        QVERIFY2(dock != nullptr, objectName);
        QWidget* content = dock->widget();
        QVERIFY2(content != nullptr, objectName);
        QAction* toggle = findAction(window, panelActionNameForDock(dock->objectName()).toLatin1().constData());
        QVERIFY2(toggle != nullptr, objectName);
        if (dock->isHidden()) toggle->trigger();
        processEvents();
        QVERIFY2(!dock->isHidden(), objectName);
        const int widthVisible = f.viewport()->width();
        toggle->trigger();
        processEvents();
        QVERIFY2(dock->isHidden(), objectName);
        QVERIFY2(!toggle->isChecked(), objectName);
        QCOMPARE(dock->widget(), content);
        QVERIFY2(f.viewport()->width() >= widthVisible, objectName);
        toggle->trigger();
        processEvents();
        QVERIFY2(!dock->isHidden(), objectName);
        QVERIFY2(toggle->isChecked(), objectName);
        QCOMPARE(dock->widget(), content);
    }

    // Representative panel toggle: hiding Textures must hide the dock and must
    // not shrink the central viewport; showing it restores the dock.
    QDockWidget* textureDock =
        window->findChild<QDockWidget*>(QStringLiteral("rmeDockTexture"));
    QVERIFY(textureDock != nullptr);
    textureDock->show();
    textureDock->raise();
    processEvents();
    QVERIFY(!textureDock->isHidden());

    QAction* texturesAction = findAction(window, "rmeToolboxPanel_textures");
    QVERIFY(texturesAction != nullptr);
    QVERIFY(texturesAction->isCheckable());
    if (!texturesAction->isChecked()) texturesAction->setChecked(true);
    processEvents();
    const int viewportWidthBefore = f.viewport()->width();
    texturesAction->trigger();
    processEvents();
    QVERIFY(textureDock->isHidden());
    QVERIFY(!texturesAction->isChecked());
    QVERIFY(f.viewport()->width() >= viewportWidthBefore);
    texturesAction->trigger();
    processEvents();
    QVERIFY(!textureDock->isHidden());
    QVERIFY(texturesAction->isChecked());

    // Toolbar toggle hides/shows both main and options toolbars.
    QToolBar* mainToolBar = window->findChild<QToolBar*>(QStringLiteral("rmeMainToolBar"));
    QToolBar* optionsToolBar =
        window->findChild<QToolBar*>(QStringLiteral("rmeOptionsToolBar"));
    QVERIFY(mainToolBar != nullptr);
    QVERIFY(optionsToolBar != nullptr);
    QAction* toolbarAction = findAction(window, "rmeToolboxPanel_toolbar");
    QVERIFY(toolbarAction != nullptr);
    QVERIFY(toolbarAction->isCheckable());
    mainToolBar->show();
    optionsToolBar->show();
    processEvents();
    if (!toolbarAction->isChecked()) toolbarAction->setChecked(true);
    processEvents();
    QVERIFY(!mainToolBar->isHidden());
    QVERIFY(!optionsToolBar->isHidden());
    toolbarAction->trigger();
    processEvents();
    QVERIFY(mainToolBar->isHidden());
    QVERIFY(optionsToolBar->isHidden());
    toolbarAction->trigger();
    processEvents();
    QVERIFY(!mainToolBar->isHidden());
    QVERIFY(!optionsToolBar->isHidden());

    // Status bar toggle.
    QStatusBar* statusBar = window->statusBar();
    QVERIFY(statusBar != nullptr);
    QAction* statusAction = findAction(window, "rmeToolboxPanel_statusBar");
    QVERIFY(statusAction != nullptr);
    QVERIFY(statusAction->isCheckable());
    statusBar->show();
    processEvents();
    if (!statusAction->isChecked()) statusAction->setChecked(true);
    processEvents();
    QVERIFY(!statusBar->isHidden());
    statusAction->trigger();
    processEvents();
    QVERIFY(statusBar->isHidden());
    statusAction->trigger();
    processEvents();
    QVERIFY(!statusBar->isHidden());

    // All viewport overlay toggles must flip their corresponding option field
    // immediately; trigger again to restore the defaults.
    const rme::renderer::ViewportOptions initialOptions = f.viewport()->viewportOptions();
    for (const OverlayExpectation& expected : overlayActions) {
        QAction* action = findAction(window, expected.objectName);
        QVERIFY2(action != nullptr, expected.objectName);
        const bool before = initialOptions.*(expected.field);
        if (action->isChecked() != before) action->setChecked(before);
        action->trigger();
        processEvents();
        QVERIFY2(f.viewport()->viewportOptions().*(expected.field) == !before,
                 expected.objectName);
    }
    for (const OverlayExpectation& expected : overlayActions) {
        QAction* action = findAction(window, expected.objectName);
        QVERIFY2(action != nullptr, expected.objectName);
        action->trigger();
        processEvents();
        QVERIFY2(f.viewport()->viewportOptions().*(expected.field) ==
                     initialOptions.*(expected.field),
                 expected.objectName);
    }
}

void InterfaceImprovementsTest::workspaceProfilesApplyAndPersist() {
    MainModelIds ids;
    rme::Model model = makeMainModel(&ids);
    model.name = "workspace_model";
    model.scripting.initialized = true;
    model.scripting.unit.internalName = "workspace_unit";
    QVERIFY(ids.turret != rme::kInvalidPiece);

    rme::Animation idle;
    idle.name = "Idle";
    idle.duration = 2.0;
    rme::setKeyframe(idle, ids.turret, rme::AnimationChannel::Rotation, 0.0,
                     rme::Vec3(0.0f, 0.0f, 0.0f));
    rme::setKeyframe(idle, ids.turret, rme::AnimationChannel::Rotation, 1.0,
                     rme::Vec3(0.0f, 45.0f, 0.0f));
    model.animations.push_back(idle);

    GuiFixture f(std::move(model));
    f.showAndActivate();
    rme::ui::MainWindow* window = f.window();

    auto* manager =
        window->findChild<rme::ui::WorkspaceManager*>(QStringLiteral("rmeWorkspaceManager"));
    QVERIFY(manager != nullptr);
    QCOMPARE(manager->objectName(), QStringLiteral("rmeWorkspaceManager"));

    const char* workspaceActionNames[] = {
        "rmeWorkspaceProfileDefault",   "rmeWorkspaceProfileModeling",
        "rmeWorkspaceProfileAnimation", "rmeWorkspaceProfileScripting",
        "rmeWorkspaceProfileTexturing", "rmeWorkspaceProfileMinimal",
        "rmeWorkspaceProfileSave",      "rmeWorkspaceProfileRename",
        "rmeWorkspaceProfileDelete",    "rmeWorkspaceLockLayout",
    };
    for (const char* name : workspaceActionNames) {
        QAction* action = findAction(window, name);
        QVERIFY2(action != nullptr, name);
    }

    const QStringList builtinNames = {
        QStringLiteral("Default"),   QStringLiteral("Modeling"),
        QStringLiteral("Animation"), QStringLiteral("Scripting"),
        QStringLiteral("Texturing"), QStringLiteral("Minimal"),
    };
    const QStringList allNames = manager->allProfileNames();
    for (const QString& name : builtinNames) {
        QVERIFY2(allNames.contains(name), qPrintable(name));
    }
    QVERIFY(manager->customProfileNames().isEmpty());
    QVERIFY(!manager->isCustomProfile(QStringLiteral("Modeling")));

    const QList<QDockWidget*> docks = findContractDocks(window);
    QCOMPARE(docks.size(), contractDockNames().size());

    QAction* defaultAction = findAction(window, "rmeWorkspaceProfileDefault");
    QAction* modelingAction = findAction(window, "rmeWorkspaceProfileModeling");
    QAction* minimalAction = findAction(window, "rmeWorkspaceProfileMinimal");
    QVERIFY(defaultAction != nullptr);
    QVERIFY(modelingAction != nullptr);
    QVERIFY(minimalAction != nullptr);

    // Default shows all contract docks.
    defaultAction->trigger();
    processEvents();
    for (QDockWidget* dock : docks) {
        QVERIFY2(!dock->isHidden(), qPrintable(dock->objectName()));
    }

    // Modeling hides all docks and leaves a large visible viewport.
    const int defaultViewportWidth = f.viewport()->width();
    modelingAction->trigger();
    processEvents();
    for (QDockWidget* dock : docks) {
        QVERIFY2(dock->isHidden(), qPrintable(dock->objectName()));
    }
    QVERIFY(!f.viewport()->isHidden());
    QVERIFY(f.viewport()->width() >= defaultViewportWidth);
    QVERIFY(f.viewport()->width() >= 800);

    const rme::Model& modelingModel = f.context()->document().model();
    QCOMPARE(QString::fromStdString(modelingModel.name), QStringLiteral("workspace_model"));
    QVERIFY(modelingModel.animations.size() == 1);
    QCOMPARE(QString::fromStdString(modelingModel.animations.front().name), QStringLiteral("Idle"));
    QVERIFY(!modelingModel.animations.front().tracks.empty());
    QVERIFY(modelingModel.animations.front().tracks.front().keyframes.size() == 2);

    // Custom profile save/apply/rename/delete via WorkspaceManager methods.
    const QString customName = QStringLiteral("Workspace Custom");
    const QString renamedName = QStringLiteral("Workspace Renamed");
    QVERIFY(manager->saveCustomProfile(customName));
    processEvents();
    QVERIFY2(manager->customProfileNames().contains(customName),
             qPrintable(manager->customProfileNames().join(QStringLiteral(", "))));
    QVERIFY(manager->isCustomProfile(customName));
    QVERIFY(manager->allProfileNames().contains(customName));

    defaultAction->trigger();
    processEvents();
    for (QDockWidget* dock : docks) {
        QVERIFY2(!dock->isHidden(), qPrintable(dock->objectName()));
    }

    manager->applyProfile(customName);
    processEvents();
    for (QDockWidget* dock : docks) {
        QVERIFY2(dock->isHidden(), qPrintable(dock->objectName()));
    }

    QVERIFY(manager->renameCustomProfile(customName, renamedName));
    processEvents();
    QVERIFY(!manager->customProfileNames().contains(customName));
    QVERIFY2(manager->customProfileNames().contains(renamedName),
             qPrintable(manager->customProfileNames().join(QStringLiteral(", "))));
    QVERIFY(manager->isCustomProfile(renamedName));
    QVERIFY(!manager->isCustomProfile(customName));
    QVERIFY(!manager->allProfileNames().contains(customName));
    QVERIFY(manager->allProfileNames().contains(renamedName));

    // Persistence: a second MainWindow reads the same QSettings storage.
    {
        QSettings syncSettings;
        syncSettings.sync();
    }
    {
        rme::ui::MainWindow secondWindow;
        auto* secondManager = secondWindow.findChild<rme::ui::WorkspaceManager*>(
            QStringLiteral("rmeWorkspaceManager"));
        QVERIFY(secondManager != nullptr);
        QVERIFY2(secondManager->customProfileNames().contains(renamedName),
                 qPrintable(secondManager->customProfileNames().join(QStringLiteral(", "))));
        QVERIFY(secondManager->isCustomProfile(renamedName));
        QVERIFY(!secondManager->isCustomProfile(customName));
        QVERIFY(secondManager->allProfileNames().contains(QStringLiteral("Modeling")));
    }

    QVERIFY(manager->deleteCustomProfile(renamedName));
    processEvents();
    QVERIFY(!manager->customProfileNames().contains(renamedName));
    QVERIFY(!manager->isCustomProfile(renamedName));
    QVERIFY(!manager->allProfileNames().contains(renamedName));
    {
        QSettings settings;
        QVERIFY(!settings.value(QStringLiteral("workspace/customProfiles"))
                     .toStringList()
                     .contains(renamedName));
    }

    // Minimal hides all docks; Default restores them.
    defaultAction->trigger();
    processEvents();
    for (QDockWidget* dock : docks) {
        QVERIFY2(!dock->isHidden(), qPrintable(dock->objectName()));
    }
    minimalAction->trigger();
    processEvents();
    for (QDockWidget* dock : docks) {
        QVERIFY2(dock->isHidden(), qPrintable(dock->objectName()));
    }
    QVERIFY(!f.viewport()->isHidden());

    // Lock layout toggles Movable/Floatable dock features.
    defaultAction->trigger();
    processEvents();
    QAction* lockAction = findAction(window, "rmeWorkspaceLockLayout");
    QVERIFY(lockAction != nullptr);
    QVERIFY(lockAction->isCheckable());
    if (lockAction->isChecked()) {
        lockAction->trigger();
        processEvents();
    }
    QVERIFY(!lockAction->isChecked());
    for (QDockWidget* dock : docks) {
        QVERIFY(dock->features().testFlag(QDockWidget::DockWidgetMovable));
        QVERIFY(dock->features().testFlag(QDockWidget::DockWidgetFloatable));
    }
    lockAction->trigger();
    processEvents();
    QVERIFY(lockAction->isChecked());
    for (QDockWidget* dock : docks) {
        QVERIFY(!dock->features().testFlag(QDockWidget::DockWidgetMovable));
        QVERIFY(!dock->features().testFlag(QDockWidget::DockWidgetFloatable));
    }
    lockAction->trigger();
    processEvents();
    QVERIFY(!lockAction->isChecked());
    for (QDockWidget* dock : docks) {
        QVERIFY(dock->features().testFlag(QDockWidget::DockWidgetMovable));
        QVERIFY(dock->features().testFlag(QDockWidget::DockWidgetFloatable));
    }
}

void InterfaceImprovementsTest::workspaceStatePersistsAcrossRestart() {
    {
        GuiFixture f(makeScriptUiModel());
        f.showAndActivate();
        rme::ui::MainWindow* window = f.window();

        QDockWidget* textureDock =
            window->findChild<QDockWidget*>(QStringLiteral("rmeDockTexture"));
        QDockWidget* statisticsDock =
            window->findChild<QDockWidget*>(QStringLiteral("rmeDockStatistics"));
        QVERIFY(textureDock != nullptr);
        QVERIFY(statisticsDock != nullptr);
        textureDock->show();
        statisticsDock->show();
        processEvents();

        QAction* texturesAction = findAction(window, "rmeToolboxPanel_textures");
        QAction* statisticsAction = findAction(window, "rmeToolboxPanel_statistics");
        QVERIFY(texturesAction != nullptr);
        QVERIFY(statisticsAction != nullptr);
        if (!texturesAction->isChecked()) texturesAction->trigger();
        if (!statisticsAction->isChecked()) statisticsAction->trigger();
        processEvents();
        texturesAction->trigger();
        statisticsAction->trigger();
        processEvents();
        QVERIFY(textureDock->isHidden());
        QVERIFY(statisticsDock->isHidden());

        rme::ui::ScriptsPanel* panel = scriptsPanelOf(window);
        QVERIFY(panel != nullptr);
        QPushButton* detachButton =
            panel->findChild<QPushButton*>(QStringLiteral("rmeScriptDetachButton"));
        QVERIFY(detachButton != nullptr);
        detachButton->click();
        processEvents();
        auto* visualWindow =
            window->findChild<rme::ui::VisualEditorWindow*>(QStringLiteral("rmeVisualEditorWindow"));
        QVERIFY(visualWindow != nullptr);
        QVERIFY(visualWindow->isVisible());
        QVERIFY(visualWindow->isAncestorOf(panel));

        // Closing the main window saves the workspace state (hidden panels and
        // the detached visual editor) before shutting down.
        QVERIFY(window->close());
        processEvents();
    }

    {
        GuiFixture f2(makeScriptUiModel());
        f2.showAndActivate();
        processEvents();
        processEvents();
        rme::ui::MainWindow* window2 = f2.window();
        QDockWidget* textureDock2 =
            window2->findChild<QDockWidget*>(QStringLiteral("rmeDockTexture"));
        QDockWidget* statisticsDock2 =
            window2->findChild<QDockWidget*>(QStringLiteral("rmeDockStatistics"));
        QVERIFY(textureDock2 != nullptr);
        QVERIFY(statisticsDock2 != nullptr);
        QVERIFY(textureDock2->isHidden());
        QVERIFY(statisticsDock2->isHidden());
        QAction* texturesAction2 = findAction(window2, "rmeToolboxPanel_textures");
        QAction* statisticsAction2 = findAction(window2, "rmeToolboxPanel_statistics");
        QVERIFY(texturesAction2 != nullptr);
        QVERIFY(statisticsAction2 != nullptr);
        QVERIFY(!texturesAction2->isChecked());
        QVERIFY(!statisticsAction2->isChecked());

        auto* visualWindow2 =
            window2->findChild<rme::ui::VisualEditorWindow*>(QStringLiteral("rmeVisualEditorWindow"));
        QVERIFY(visualWindow2 != nullptr);
        QVERIFY(visualWindow2->isVisible());
        rme::ui::ScriptsPanel* panel2 = scriptsPanelOf(window2);
        QVERIFY(panel2 != nullptr);
        QVERIFY(visualWindow2->isAncestorOf(panel2));
        QVERIFY(window2->findChild<QDockWidget*>(QStringLiteral("rmeDockScripts"))->isHidden());
        QAction* reattachAction = findAction(visualWindow2, "rmeVisualEditorReattachAction");
        QVERIFY(reattachAction != nullptr);
        reattachAction->trigger();
        processEvents();
        QVERIFY(!visualWindow2->isVisible());
        QVERIFY(!window2->findChild<QDockWidget*>(QStringLiteral("rmeDockScripts"))->isHidden());
    }
}

void InterfaceImprovementsTest::detachedVisualEditorReattachAndPreserveEdits() {
    GuiFixture f(makeScriptUiModel());
    f.showAndActivate();
    rme::ui::MainWindow* window = f.window();

    QDockWidget* scriptsDock =
        window->findChild<QDockWidget*>(QStringLiteral("rmeDockScripts"));
    QVERIFY(scriptsDock != nullptr);
    scriptsDock->show();
    scriptsDock->raise();
    processEvents();

    rme::ui::ScriptsPanel* panel = scriptsPanelOf(window);
    QVERIFY(panel != nullptr);
    QCOMPARE(panel->objectName(), QStringLiteral("rmeScriptsPanel"));
    QPointer<rme::ui::ScriptsPanel> panelGuard(panel);

    rme::EditorContext* context = window->findChild<rme::EditorContext*>();
    QVERIFY(context != nullptr);
    QCOMPARE(context, f.context());
    QCOMPARE(window->findChildren<rme::EditorContext*>().size(), 1);

    QPushButton* detachButton =
        panel->findChild<QPushButton*>(QStringLiteral("rmeScriptDetachButton"));
    QPushButton* reattachButton =
        panel->findChild<QPushButton*>(QStringLiteral("rmeScriptReattachButton"));
    QPushButton* expandButton =
        panel->findChild<QPushButton*>(QStringLiteral("rmeScriptExpandButton"));
    QVERIFY(detachButton != nullptr);
    QVERIFY(reattachButton != nullptr);
    QVERIFY(expandButton != nullptr);
    QCOMPARE(detachButton->text(), QStringLiteral("В отдельном окне"));
    QCOMPARE(reattachButton->text(), QStringLiteral("В основное окно"));
    QVERIFY(!expandButton->text().isEmpty());

    // Create a Lua editor tab with unsaved content before detaching.
    QPushButton* generate =
        panel->findChild<QPushButton*>(QStringLiteral("rmeScriptGenerateButton"));
    QVERIFY(generate != nullptr);
    generate->click();
    processEvents();
    QTabWidget* tabs = panel->findChild<QTabWidget*>(QStringLiteral("rmeScriptFileTabs"));
    QVERIFY(tabs != nullptr);
    QVERIFY(tabs->count() >= 1);
    rme::ui::LuaCodeEditor* editorBefore = currentScriptEditor(panel);
    QVERIFY(editorBefore != nullptr);
    QPointer<rme::ui::LuaCodeEditor> editorGuard(editorBefore);

    editorBefore->selectAll();
    editorBefore->insertPlainText(QStringLiteral("-- unsaved detached editor content\n"
                                                 "local unitDef = {\n"
                                                 "    name = \"unit\",\n"
                                                 "    health = 123,\n"
                                                 "}\n"
                                                 "return { unit = unitDef }\n"));
    processEvents();
    const QString unsavedText = editorBefore->luaText();
    QVERIFY(unsavedText.contains(QStringLiteral("-- unsaved detached editor content")));

    detachButton->click();
    processEvents();

    auto* visualWindow = window->findChild<rme::ui::VisualEditorWindow*>(
        QStringLiteral("rmeVisualEditorWindow"));
    QVERIFY(visualWindow != nullptr);
    QCOMPARE(visualWindow->objectName(), QStringLiteral("rmeVisualEditorWindow"));
    QVERIFY2(visualWindow->isWindow(), "detached editor must be a top-level window");
    QVERIFY(visualWindow->isVisible());
    QVERIFY(scriptsDock->isHidden());
    QCOMPARE(visualWindow->findChild<rme::ui::ScriptsPanel*>(
                 QStringLiteral("rmeScriptsPanel")),
             panel);
    QVERIFY(visualWindow->isAncestorOf(panel));
    QVERIFY(!scriptsDock->isAncestorOf(panel));
    QCOMPARE(window->findChildren<rme::ui::ScriptsPanel*>().size(), 1);
    QCOMPARE(window->findChildren<rme::EditorContext*>().size(), 1);
    QCOMPARE(window->findChild<rme::EditorContext*>(), context);
    QCOMPARE(window->findChild<rme::EditorContext*>(), f.context());

    QAction* reattachAction = findAction(visualWindow, "rmeVisualEditorReattachAction");
    if (reattachAction == nullptr) reattachAction = findAction(window, "rmeVisualEditorReattachAction");
    QAction* fullscreenAction = findAction(visualWindow, "rmeVisualEditorFullscreenAction");
    if (fullscreenAction == nullptr) {
        fullscreenAction = findAction(window, "rmeVisualEditorFullscreenAction");
    }
    QVERIFY(reattachAction != nullptr);
    QVERIFY(fullscreenAction != nullptr);
    QVERIFY(fullscreenAction->isCheckable());
    visualWindow->setFullScreenMode(false);
    processEvents();
    QVERIFY(!visualWindow->isFullScreen());
    QVERIFY(!fullscreenAction->isChecked());

    // Real-time sync while detached: commit a model/piece-role change and
    // verify the moved panel and its context see it.
    rme::PieceId turretId = rme::kInvalidPiece;
    for (const rme::Piece& piece : context->document().model().pieces) {
        if (piece.name == "turret") {
            turretId = piece.id;
            break;
        }
    }
    QVERIFY(turretId != rme::kInvalidPiece);
    const bool committed = context->commit(
        QStringLiteral("Detached visual sync"), [turretId](rme::Model& changed) {
            changed.scripting.initialized = true;
            changed.scripting.unit.health = 321.0f;
            changed.scripting.unit.displayName = "Detached Tank";
            changed.scripting.pieceRoles[turretId] = rme::PieceRole::Turret;
            return true;
        });
    QVERIFY(committed);
    processEvents();

    const rme::Model& changedModel = context->document().model();
    QCOMPARE(changedModel.scripting.unit.health, 321.0f);
    QVERIFY(changedModel.scripting.pieceRoles.find(turretId) !=
            changedModel.scripting.pieceRoles.end());
    QTableWidget* roles =
        panel->findChild<QTableWidget*>(QStringLiteral("rmePieceRolesTable"));
    QVERIFY(roles != nullptr);
    int turretRow = -1;
    for (int row = 0; row < roles->rowCount(); ++row) {
        QTableWidgetItem* item = roles->item(row, 0);
        if (item != nullptr && item->text().startsWith(QStringLiteral("turret "))) {
            turretRow = row;
            break;
        }
    }
    QVERIFY2(turretRow >= 0, "turret row missing in piece roles table");
    QComboBox* roleCombo = qobject_cast<QComboBox*>(roles->cellWidget(turretRow, 2));
    QVERIFY(roleCombo != nullptr);
    QCOMPARE(roleCombo->currentData().toString(), QStringLiteral("turret"));

    QVERIFY(editorGuard != nullptr);
    QCOMPARE(editorGuard->luaText(), unsavedText);
    QCOMPARE(currentScriptEditor(panel), editorBefore);

    // Closing the detached window reattaches the panel; unsaved edits and model
    // content survive and the panel instance is not deleted or copied.
    visualWindow->close();
    processEvents();
    QVERIFY(!panelGuard.isNull());
    QVERIFY(!scriptsDock->isHidden());
    QCOMPARE(scriptsDock->widget(), panelGuard.data());
    QCOMPARE(scriptsPanelOf(window), panelGuard.data());
    QCOMPARE(scriptsDock->findChild<rme::ui::ScriptsPanel*>(
                 QStringLiteral("rmeScriptsPanel")),
             panelGuard.data());
    QVERIFY(!editorGuard.isNull());
    QCOMPARE(editorGuard->luaText(), unsavedText);
    QCOMPARE(currentScriptEditor(panelGuard.data()), editorGuard.data());
    QCOMPARE(context->document().model().scripting.unit.health, 321.0f);
    QVERIFY(rme::findScriptFile(context->document().model().scripting,
                                "units/unit.lua") != nullptr);
    QVERIFY(!visualWindow->isVisible());

    // Detach again and use the reattach button.
    detachButton->click();
    processEvents();
    QVERIFY(!panelGuard.isNull());
    QVERIFY(visualWindow->isVisible());
    QVERIFY(scriptsDock->isHidden());
    QCOMPARE(visualWindow->findChild<rme::ui::ScriptsPanel*>(
                 QStringLiteral("rmeScriptsPanel")),
             panelGuard.data());
    QVERIFY(visualWindow->isAncestorOf(panelGuard.data()));
    QPushButton* reattachNow =
        panelGuard->findChild<QPushButton*>(QStringLiteral("rmeScriptReattachButton"));
    QVERIFY(reattachNow != nullptr);
    QCOMPARE(reattachNow->text(), QStringLiteral("В основное окно"));
    reattachNow->click();
    processEvents();
    QVERIFY(!panelGuard.isNull());
    QVERIFY(!scriptsDock->isHidden());
    QCOMPARE(scriptsDock->widget(), panelGuard.data());
    QVERIFY(!editorGuard.isNull());
    QCOMPARE(editorGuard->luaText(), unsavedText);
    QVERIFY(!visualWindow->isVisible());
    QCOMPARE(window->findChildren<rme::ui::ScriptsPanel*>().size(), 1);
}

void InterfaceImprovementsTest::visualEditorPanelSharesModel() {
    GuiFixture f(makeScriptUiModel());
    f.showAndActivate();
    rme::ui::MainWindow* window = f.window();

    QDockWidget* visualDock =
        window->findChild<QDockWidget*>(QStringLiteral("rmeDockVisualEditor"));
    QVERIFY(visualDock != nullptr);
    visualDock->show();
    visualDock->raise();
    processEvents();

    QWidget* visualPanel =
        window->findChild<QWidget*>(QStringLiteral("rmeVisualEditorPanel"));
    QVERIFY(visualPanel != nullptr);
    QCOMPARE(visualPanel->objectName(), QStringLiteral("rmeVisualEditorPanel"));
    QVERIFY(visualDock->isAncestorOf(visualPanel));
    QVERIFY(!visualPanel->isHidden());

    rme::ui::UnitVisualForm* form = visualPanel->findChild<rme::ui::UnitVisualForm*>();
    QVERIFY(form != nullptr);

    rme::ui::ScriptsPanel* scriptsPanel = scriptsPanelOf(window);
    QVERIFY(scriptsPanel != nullptr);
    QVERIFY(scriptsPanel != visualPanel);
    QVERIFY(!scriptsPanel->isAncestorOf(visualPanel));
    QVERIFY(!visualPanel->isAncestorOf(scriptsPanel));
    rme::ui::UnitVisualForm* scriptsForm =
        scriptsPanel->findChild<rme::ui::UnitVisualForm*>();
    QVERIFY(scriptsForm != nullptr);
    QVERIFY(scriptsForm != form);

    const bool committed = f.context()->commit(
        QStringLiteral("Visual panel model change"), [](rme::Model& model) {
            model.scripting.initialized = true;
            model.scripting.unit.internalName = "panel_unit";
            model.scripting.unit.displayName = "Panel Tank";
            model.scripting.unit.health = 777.0f;
            model.scripting.unit.metalCost = 321.0f;
            return true;
        });
    QVERIFY(committed);
    processEvents();

    QDoubleSpinBox* healthSpin =
        form->findChild<QDoubleSpinBox*>(QStringLiteral("rmeUnitHealthSpin"));
    QLineEdit* displayEdit =
        form->findChild<QLineEdit*>(QStringLiteral("rmeUnitDisplayNameEdit"));
    QLineEdit* internalEdit =
        form->findChild<QLineEdit*>(QStringLiteral("rmeUnitInternalNameEdit"));
    QVERIFY(healthSpin != nullptr);
    QVERIFY(displayEdit != nullptr);
    QVERIFY(internalEdit != nullptr);
    QCOMPARE(healthSpin->value(), 777.0);
    QCOMPARE(displayEdit->text(), QStringLiteral("Panel Tank"));
    QCOMPARE(internalEdit->text(), QStringLiteral("panel_unit"));

    // Editing the standalone VisualEditorPanel commits into the shared model
    // and the ScriptsPanel's embedded form picks up the same value.
    healthSpin->setValue(555.0);
    processEvents();
    QCOMPARE(f.context()->document().model().scripting.unit.health, 555.0f);
    QDoubleSpinBox* scriptsHealthSpin =
        scriptsForm->findChild<QDoubleSpinBox*>(QStringLiteral("rmeUnitHealthSpin"));
    QVERIFY(scriptsHealthSpin != nullptr);
    QCOMPARE(scriptsHealthSpin->value(), 555.0);

    // And editing from ScriptsPanel updates the standalone VisualEditorPanel.
    scriptsHealthSpin->setValue(600.0);
    processEvents();
    QCOMPARE(f.context()->document().model().scripting.unit.health, 600.0f);
}

void InterfaceImprovementsTest::textureExportUiSettingsAndManualConversion() {
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    const QString sourcePath = tempDir.filePath(QStringLiteral("source_texture.png"));
    const QString targetPath = tempDir.filePath(QStringLiteral("converted_texture.tga"));

    rme::TextureImage image;
    image.width = 4;
    image.height = 4;
    image.rgba.resize(4 * 4 * 4);
    for (int y = 0; y < 4; ++y) {
        for (int x = 0; x < 4; ++x) {
            const size_t index = static_cast<size_t>((y * 4 + x) * 4);
            image.rgba[index + 0] = static_cast<uint8_t>(20 + x * 50);
            image.rgba[index + 1] = static_cast<uint8_t>(30 + y * 50);
            image.rgba[index + 2] = static_cast<uint8_t>(40 + (x + y) * 20);
            image.rgba[index + 3] = ((x == 0 && y == 0) || (x == 3 && y == 3)) ? 255 : 128;
        }
    }

    const std::string assetNameStd = "unittextures/unit_tex1.png";
    const QString assetName = QString::fromStdString(assetNameStd);
    auto assetResult = rme::makeTextureAsset(assetNameStd, image, sourcePath.toStdString());
    QVERIFY(assetResult.ok());
    rme::TextureAsset asset = *assetResult;
    const std::vector<uint8_t> sourceAssetData = asset.data;
    {
        QFile sourceFile(sourcePath);
        QVERIFY(sourceFile.open(QIODevice::WriteOnly));
        const qint64 expectedSize = static_cast<qint64>(asset.data.size());
        QCOMPARE(sourceFile.write(reinterpret_cast<const char*>(asset.data.data()), expectedSize), expectedSize);
        QVERIFY(sourceFile.flush());
    }

    rme::Model model = makeMainModel();
    model.textures.push_back(asset);
    if (!model.materials.empty()) model.materials[0].colorTexture = asset.name;
    model.texture1 = asset.name;
    model.exportSettings.textureFormat = rme::TextureExportFormat::Tga;
    model.exportSettings.textureColorDepth = rme::TgaColorDepth::Auto;
    model.exportSettings.texturePreserveAlpha = true;
    model.exportSettings.textureRleCompression = false;
    model.exportSettings.textureConvertOnExport = true;

    GuiFixture f(std::move(model));
    f.showAndActivate();
    rme::ui::MainWindow* window = f.window();

    QDockWidget* textureDock = window->findChild<QDockWidget*>(QStringLiteral("rmeDockTexture"));
    QVERIFY(textureDock != nullptr);
    textureDock->show();
    textureDock->raise();
    processEvents();

    rme::ui::TexturePanel* panel = window->findChild<rme::ui::TexturePanel*>();
    QVERIFY(panel != nullptr);
    QVERIFY(textureDock->isAncestorOf(panel));

    // The tab is organised into independent collapsible sections.
    for (const char* sectionName : {"rmeSectionTextureSlots", "rmeSectionTextures", "rmeSectionTexture2",
                                    "rmeSectionPreview", "rmeSectionMaterials"}) {
        QVERIFY2(panel->findChild<QWidget*>(QString::fromLatin1(sectionName)) != nullptr, sectionName);
    }
    // The old export group was moved out of the panel into the export dialog.
    QVERIFY(panel->findChild<QWidget*>(QStringLiteral("rmeTextureExportGroup")) == nullptr);
    QVERIFY(panel->findChild<QComboBox*>(QStringLiteral("rmeTextureExportFormatCombo")) == nullptr);

    // S3O slot fields are ordinary editable line edits: any manual value is allowed.
    auto* texture1Editor = panel->findChild<rme::ui::TextureSlotEditor*>(QStringLiteral("rmeTexture1Editor"));
    auto* texture2Editor = panel->findChild<rme::ui::TextureSlotEditor*>(QStringLiteral("rmeTexture2Editor"));
    QVERIFY(texture1Editor != nullptr);
    QVERIFY(texture2Editor != nullptr);
    QLineEdit* texture1Edit = texture1Editor->lineEdit();
    QLineEdit* texture2Edit = texture2Editor->lineEdit();
    QVERIFY(texture1Edit != nullptr);
    QVERIFY(texture2Edit != nullptr);
    QVERIFY(!texture1Edit->isReadOnly());
    QVERIFY(!texture2Edit->isReadOnly());
    QVERIFY(texture1Edit->isEnabled());
    QVERIFY(texture2Edit->isEnabled());
    QCOMPARE(texture1Edit->text(), assetName);

    texture1Edit->setFocus();
    QTest::keyClick(texture1Edit, Qt::Key_A, Qt::ControlModifier);
    QTest::keyClicks(texture1Edit, QStringLiteral("vehicles/tanks/custom_name.tga"));
    QTest::keyClick(texture1Edit, Qt::Key_Return);
    processEvents();
    QCOMPARE(QString::fromStdString(f.context()->document().model().texture1),
             QStringLiteral("vehicles/tanks/custom_name.tga"));
    QVERIFY(texture1Editor->warningLabel() != nullptr);
    QVERIFY(!texture1Editor->warningLabel()->text().isEmpty());
    // A missing file only warns; the value is kept and the change is undoable.
    QVERIFY(f.context()->undo());
    processEvents();
    QCOMPARE(QString::fromStdString(f.context()->document().model().texture1), assetNameStd);
    QVERIFY(f.context()->redo());
    processEvents();
    QCOMPARE(QString::fromStdString(f.context()->document().model().texture1),
             QStringLiteral("vehicles/tanks/custom_name.tga"));
    QVERIFY(f.context()->undo());
    processEvents();

    // Choosing a project texture from the combo assigns it to the slot.
    QComboBox* texture2Combo = texture2Editor->textureCombo();
    QVERIFY(texture2Combo != nullptr);
    const int assetComboIndex = texture2Combo->findData(assetName);
    QVERIFY(assetComboIndex >= 0);
    texture2Combo->setCurrentIndex(assetComboIndex);
    processEvents();
    QCOMPARE(QString::fromStdString(f.context()->document().model().texture2), assetNameStd);

    // Manual edit of the second slot, then swap both slots.
    texture2Edit->setFocus();
    QTest::keyClick(texture2Edit, Qt::Key_A, Qt::ControlModifier);
    QTest::keyClicks(texture2Edit, QStringLiteral("second_tex.tga"));
    QTest::keyClick(texture2Edit, Qt::Key_Return);
    processEvents();
    QCOMPARE(QString::fromStdString(f.context()->document().model().texture2),
             QStringLiteral("second_tex.tga"));
    QPushButton* swapButton = panel->findChild<QPushButton*>(QStringLiteral("rmeSwapTextureSlots"));
    QVERIFY(swapButton != nullptr);
    swapButton->click();
    processEvents();
    QCOMPARE(QString::fromStdString(f.context()->document().model().texture1),
             QStringLiteral("second_tex.tga"));
    QCOMPARE(QString::fromStdString(f.context()->document().model().texture2), assetNameStd);
    QVERIFY(f.context()->undo());
    processEvents();
    QCOMPARE(QString::fromStdString(f.context()->document().model().texture1), assetNameStd);

    // Texture list exposes thumbnail, resolution, format, size, alpha and assignment.
    QTreeWidget* textureTree = panel->findChild<QTreeWidget*>(QStringLiteral("rmeTextureTree"));
    QVERIFY(textureTree != nullptr);
    QCOMPARE(textureTree->topLevelItemCount(), 1);
    QTreeWidgetItem* textureItem = textureTree->topLevelItem(0);
    QVERIFY(textureItem != nullptr);
    QVERIFY(textureItem->text(0).contains(assetName));
    QVERIFY(textureItem->text(1).contains(QStringLiteral("4")));
    QVERIFY(!textureItem->text(2).isEmpty());
    QVERIFY(!textureItem->text(3).isEmpty());
    QVERIFY(!textureItem->text(4).isEmpty());
    QVERIFY(textureItem->text(5).contains(QStringLiteral("Texture1")));
    QVERIFY(!textureItem->icon(0).isNull());

    // Export format settings now live in the export dialog and are persisted
    // through its ExportSettings result.
    rme::ui::ExportDialog dialog(f.context()->document().model());
    QVERIFY(dialog.findChild<QWidget*>(QStringLiteral("rmeTextureExportOptions")) != nullptr);
    QComboBox* formatCombo = dialog.findChild<QComboBox*>(QStringLiteral("rmeTextureExportFormatCombo"));
    QComboBox* depthCombo = dialog.findChild<QComboBox*>(QStringLiteral("rmeTextureColorDepthCombo"));
    QCheckBox* preserveAlpha = dialog.findChild<QCheckBox*>(QStringLiteral("rmeTexturePreserveAlphaCheck"));
    QCheckBox* rle = dialog.findChild<QCheckBox*>(QStringLiteral("rmeTextureRleCheck"));
    QCheckBox* convertOnExport = dialog.findChild<QCheckBox*>(QStringLiteral("rmeTextureConvertOnExportCheck"));
    QVERIFY(formatCombo != nullptr);
    QVERIFY(depthCombo != nullptr);
    QVERIFY(preserveAlpha != nullptr);
    QVERIFY(rle != nullptr);
    QVERIFY(convertOnExport != nullptr);

    QCOMPARE(formatCombo->count(), 3);
    QCOMPARE(formatCombo->itemText(0), QStringLiteral("TGA"));
    QCOMPARE(formatCombo->itemText(1), QStringLiteral("PNG"));
    QCOMPARE(formatCombo->itemText(2), QStringLiteral("Original Format"));
    QCOMPARE(formatCombo->itemData(0).toInt(), static_cast<int>(rme::TextureExportFormat::Tga));
    QCOMPARE(formatCombo->itemData(1).toInt(), static_cast<int>(rme::TextureExportFormat::Png));
    QCOMPARE(formatCombo->itemData(2).toInt(), static_cast<int>(rme::TextureExportFormat::Original));
    QCOMPARE(formatCombo->currentText(), QStringLiteral("TGA"));
    QVERIFY(depthCombo->findData(0) >= 0);
    QVERIFY(depthCombo->findData(24) >= 0);
    QVERIFY(depthCombo->findData(32) >= 0);
    QVERIFY(preserveAlpha->isChecked());
    QVERIFY(!rle->isChecked());
    QVERIFY(convertOnExport->isChecked());

    formatCombo->setCurrentIndex(formatCombo->findData(static_cast<int>(rme::TextureExportFormat::Png)));
    QCOMPARE(dialog.settings().textureFormat, rme::TextureExportFormat::Png);
    formatCombo->setCurrentIndex(formatCombo->findData(static_cast<int>(rme::TextureExportFormat::Tga)));
    QCOMPARE(dialog.settings().textureFormat, rme::TextureExportFormat::Tga);
    depthCombo->setCurrentIndex(depthCombo->findData(24));
    QCOMPARE(dialog.settings().textureColorDepth, rme::TgaColorDepth::Rgb24);
    depthCombo->setCurrentIndex(depthCombo->findData(0));
    QCOMPARE(dialog.settings().textureColorDepth, rme::TgaColorDepth::Auto);
    preserveAlpha->setChecked(false);
    QVERIFY(!dialog.settings().texturePreserveAlpha);
    preserveAlpha->setChecked(true);
    rle->setChecked(true);
    QVERIFY(dialog.settings().textureRleCompression);
    rle->setChecked(false);
    convertOnExport->setChecked(false);
    QVERIFY(!dialog.settings().textureConvertOnExport);
    convertOnExport->setChecked(true);

    // Manual conversion writes a real TGA; pixels match the original losslessly.
    QString conversionError;
    const bool converted = panel->convertSelectedTextureToFile(targetPath, &conversionError);
    QVERIFY2(converted, qPrintable(conversionError));
    processEvents();
    QVERIFY(QFileInfo::exists(targetPath));
    QFile convertedFile(targetPath);
    QVERIFY(convertedFile.open(QIODevice::ReadOnly));
    const QByteArray convertedBytes = convertedFile.readAll();
    convertedFile.close();
    QVERIFY(!convertedBytes.isEmpty());
    const std::vector<uint8_t> convertedData(convertedBytes.begin(), convertedBytes.end());
    auto decodedResult = rme::decodeTexture(convertedData, targetPath.toStdString());
    QVERIFY2(decodedResult.ok(), "converted TGA did not decode");
    const rme::TextureImage& decoded = *decodedResult;
    QCOMPARE(decoded.width, image.width);
    QCOMPARE(decoded.height, image.height);
    const QByteArray expectedPixels(reinterpret_cast<const char*>(image.rgba.data()),
                                    static_cast<qsizetype>(image.rgba.size()));
    const QByteArray actualPixels(reinterpret_cast<const char*>(decoded.rgba.data()),
                                  static_cast<qsizetype>(decoded.rgba.size()));
    QCOMPARE(actualPixels, expectedPixels);

    // Source PNG asset remains embedded unchanged in the model.
    const rme::Model& modelAfter = f.context()->document().model();
    QCOMPARE(static_cast<int>(modelAfter.textures.size()), 1);
    const rme::TextureAsset* assetAfter = rme::findTexture(modelAfter, assetNameStd);
    QVERIFY(assetAfter != nullptr);
    QCOMPARE(QString::fromStdString(assetAfter->format), QStringLiteral("png"));
    QCOMPARE(static_cast<int>(assetAfter->width), image.width);
    QCOMPARE(static_cast<int>(assetAfter->height), image.height);
    QVERIFY(assetAfter->data == sourceAssetData);

    // Original source file on disk was not touched.
    QFile sourceAfter(sourcePath);
    QVERIFY(sourceAfter.open(QIODevice::ReadOnly));
    const QByteArray sourceAfterBytes = sourceAfter.readAll();
    const QByteArray expectedSourceBytes(reinterpret_cast<const char*>(sourceAssetData.data()),
                                         static_cast<qsizetype>(sourceAssetData.size()));
    QCOMPARE(sourceAfterBytes, expectedSourceBytes);
}
