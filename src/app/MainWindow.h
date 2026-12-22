#pragma once

#include "core/Model.h"
#include "core/Primitives.h"
#include "editor/ToolManager.h"
#include "exporters/PackageExporter.h"
#include "importers/Importers.h"
#include "renderer/Camera.h"
#include "renderer/MoveSnap.h"

#include <QByteArray>
#include <QKeySequence>
#include <QList>
#include <QMainWindow>
#include <QString>

#include <functional>
#include <memory>
#include <utility>
#include <vector>

class QAction;
class QActionGroup;
class QCloseEvent;
class QComboBox;
class QDockWidget;
class QLabel;
class QMenu;
class QShowEvent;
class QTimer;
class QToolBar;

namespace rme {
class EditorContext;

namespace renderer {
class ViewportWidget;
}

namespace project {
class RecentProjects;
class RecoveryStore;
}
} // namespace rme

namespace rme::ui {

class AnimationPanel;
class CollisionPanel;
class InspectorPanel;
class LogPanel;
class SceneTreePanel;
class ScriptsPanel;
class TexturePanel;
class ToolboxMenu;
class VisualEditorPanel;
class VisualEditorWindow;
class WorkspaceManager;

/// Application shell: owns the EditorContext, viewport, docks, menus, toolbar,
/// project workflow (open/save/import/export, autosave/recovery) and runs all
/// long-running operations in background threads.
class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(QWidget* parent = nullptr);
    ~MainWindow() override;

    /// Opens a .rmodel project or imports a model file (default ImportOptions)
    /// as a new dirty document. Used for command-line arguments and drops.
    /// Returns true when the open/import operation was started.
    bool openPath(const QString& path);

protected:
    void closeEvent(QCloseEvent* event) override;
    void showEvent(QShowEvent* event) override;

private slots:
    // File
    void newProject();
    void openProjectDialog();
    void importModel();
    void saveProject();
    void saveProjectAs();
    void exportS3O();
    void exportPackage();
    void rebuildRecentMenu();

    // Edit
    void undoAction();
    void redoAction();
    void duplicateSelection();
    void deleteSelection();
    void selectAllPieces();
    void deselectAll();
    void escapePressed();

    // Model
    void generateCollisions();
    void autoFitS3O();
    void centerModelToOrigin();
    void placeModelOnGround();
    void recalculateModelBoundingBox();
    void validateModelAction();
    void optimizeModelAction();
    void createSimplifiedLod();

    // Add / Settings
    void addPrimitiveAction(int primitiveType);
    void openSettingsDialog();

    // View
    void applyRenderMode(int modeIndex);
    void applyViewPreset(int presetIndex);
    void applyFixedView(int fixedViewIndex);
    void applyGridStep(double step);
    void syncViewActionsFromViewport();
    void resetLayout();
    void setDarkTheme(bool dark);
    void onToolChanged(rme::EditorTool current, rme::EditorTool previous);
    void onMoveSnapChanged(rme::renderer::MoveSnapMode mode, float step);

    // Context / application
    void onModelChanged();
    void onSelectionChanged();
    void onStatusMessage(const QString& message, int timeoutMs);
    void onFocusChanged(QWidget* oldWidget, QWidget* nowWidget);
    void autosaveTick();
    void checkRecoveryOnStartup();

private:
    void createDocks();
    void createActions();
    void createMenus();
    void createToolBar();
    void createStatusBar();
    void createToolbox();
    void wireSignals();
    void applyDefaultLayout();
    void applyDockSizes();
    void syncTabifiedDockTitleBars();
    void restoreWindowSettings();
    void saveWindowSettings();
    void setScriptWorkspaceExpanded(bool expanded);
    bool isScriptEditorOrFindFocus() const;
    void detachVisualEditor();
    void reattachVisualEditor();
    void restoreDetachedVisualEditorIfNeeded();
    void prepareDetachedWindowForClose();
    void registerWorkspaceDocks();
    void syncDetachedVisualEditorUi();

    void updateTitle();
    void updateActions();
    void updateStatusLabels();
    void updateThemeUi();
    void refreshUi();
    void syncToolActions();
    void syncRotationModeUi();
    void syncSelectionModeUi();
    void syncPivotDisplayUi();

    QString currentProjectDisplayName() const;
    // --- project workflow helpers ---
    void commitPendingEdits();
    void ensureSavedThen(std::function<void()> action);
    bool promptSavePath(QString* outPath);
    void startSaveProject(const QString& path, std::function<void()> onSaved);
    void performNewProject();
    void openProjectPath(const QString& path);
    void doOpenProject(const QString& path);
    void startImport(const QString& path, const ImportOptions& options);
    void startPackageExport(const std::shared_ptr<const Model>& model, const PackageExportOptions& options,
                            bool overwriteConfirmed, const std::vector<std::string>& existingLua, bool exportScripts);
    void clearRecoveryStorage();

    void beginBusy(const QString& text);
    void endBusy();

    void applyShortcutGuard();

    // --- widgets ---
    EditorContext* context_ = nullptr;
    renderer::ViewportWidget* viewport_ = nullptr;
    SceneTreePanel* sceneTreePanel_ = nullptr;
    InspectorPanel* inspectorPanel_ = nullptr;
    CollisionPanel* collisionPanel_ = nullptr;
    TexturePanel* texturePanel_ = nullptr;
    AnimationPanel* animationPanel_ = nullptr;
    ScriptsPanel* scriptsPanel_ = nullptr;
    VisualEditorPanel* visualEditorPanel_ = nullptr;
    LogPanel* logPanel_ = nullptr;
    VisualEditorWindow* visualEditorWindow_ = nullptr;
    ToolboxMenu* toolboxMenu_ = nullptr;
    WorkspaceManager* workspaceManager_ = nullptr;

    QDockWidget* sceneDock_ = nullptr;
    QDockWidget* inspectorDock_ = nullptr;
    QDockWidget* collisionDock_ = nullptr;
    QDockWidget* textureDock_ = nullptr;
    QDockWidget* logDock_ = nullptr;
    QDockWidget* statisticsDock_ = nullptr;
    QDockWidget* animationDock_ = nullptr;
    QDockWidget* timelineDock_ = nullptr;
    QDockWidget* scriptsDock_ = nullptr;
    QDockWidget* visualEditorDock_ = nullptr;

    QWidget* animationDetachedWidget_ = nullptr;
    bool animationDockVisibleBeforeDetach_ = true;
    bool visualEditorDetached_ = false;
    bool pendingRestoreDetachedVisualEditor_ = false;

    QToolBar* toolBar_ = nullptr;
    QMenu* recentMenu_ = nullptr;
    QMenu* viewMenu_ = nullptr;
    QMenu* addMenu_ = nullptr;
    QComboBox* renderModeCombo_ = nullptr;
    QComboBox* viewPresetCombo_ = nullptr;
    QComboBox* rotationModeCombo_ = nullptr;
    QComboBox* selectionModeCombo_ = nullptr;
    QLabel* selectionLabel_ = nullptr;
    QLabel* gizmoLabel_ = nullptr;
    QLabel* renderLabel_ = nullptr;
    QLabel* moveSnapLabel_ = nullptr;

    // --- actions ---
    QAction* newProjectAction_ = nullptr;
    QAction* openProjectAction_ = nullptr;
    QAction* importModelAction_ = nullptr;
    QAction* saveProjectAction_ = nullptr;
    QAction* saveProjectAsAction_ = nullptr;
    QAction* exportS3OAction_ = nullptr;
    QAction* exportPackageAction_ = nullptr;
    QAction* exitAction_ = nullptr;

    QAction* undoAction_ = nullptr;
    QAction* redoAction_ = nullptr;
    QAction* duplicateAction_ = nullptr;
    QAction* deleteAction_ = nullptr;
    QAction* selectAllAction_ = nullptr;
    QAction* deselectAction_ = nullptr;
    QAction* escapeAction_ = nullptr;
    QAction* settingsAction_ = nullptr;

    QAction* addHelperOptionAction_ = nullptr;
    std::vector<QAction*> addPrimitiveActions_;

    QAction* generateCollisionsAction_ = nullptr;
    QAction* autoFitAction_ = nullptr;
    QAction* centerToOriginAction_ = nullptr;
    QAction* placeOnGroundAction_ = nullptr;
    QAction* recalculateBoundsAction_ = nullptr;
    QAction* validateAction_ = nullptr;
    QAction* optimizeAction_ = nullptr;
    QAction* createLodAction_ = nullptr;

    QActionGroup* renderModeGroup_ = nullptr;
    std::vector<QAction*> renderModeActions_;
    std::vector<QAction*> toolActions_;
    QAction* gizmoLocalAction_ = nullptr;
    QAction* gridSnapAction_ = nullptr;
    QAction* vertexSnapAction_ = nullptr;
    QActionGroup* gridStepGroup_ = nullptr;
    std::vector<QAction*> gridStepActions_;
    std::vector<double> gridSteps_;
    QAction* projectionAction_ = nullptr;
    std::vector<QAction*> viewPresetActions_;
    std::vector<QAction*> fixedViewActions_;
    QAction* frameAllAction_ = nullptr;
    QAction* focusSelectionAction_ = nullptr;
    QAction* resetCameraAction_ = nullptr;
    QAction* resetFovAction_ = nullptr;
    std::vector<QAction*> showOptionActions_;
    std::vector<std::function<bool()>> showOptionGetters_;
    QActionGroup* selectionModeGroup_ = nullptr;
    QAction* visibleOnlyAction_ = nullptr;
    QAction* xraySelectionAction_ = nullptr;
    QActionGroup* rotationModeGroup_ = nullptr;
    std::vector<QAction*> rotationModeActions_;
    QActionGroup* pivotDisplayGroup_ = nullptr;
    std::vector<QAction*> pivotDisplayActions_;
    QAction* pivotGeometryCenterAction_ = nullptr;
    QAction* pivotBoundsCenterAction_ = nullptr;
    QAction* pivotWorldOriginAction_ = nullptr;
    QAction* pivotSelectedVertexAction_ = nullptr;
    QAction* pivotParentOriginAction_ = nullptr;
    QAction* resetPivotAction_ = nullptr;
    QAction* copyPivotAction_ = nullptr;
    QAction* pastePivotAction_ = nullptr;
    QActionGroup* diagnosticGroup_ = nullptr;
    std::vector<QAction*> diagnosticActions_;
    QActionGroup* themeGroup_ = nullptr;
    QAction* darkThemeAction_ = nullptr;
    QAction* lightThemeAction_ = nullptr;
    QAction* themeToggleAction_ = nullptr;
    QAction* resetLayoutAction_ = nullptr;

    // --- project services / runtime state ---
    std::unique_ptr<project::RecentProjects> recentProjects_;
    std::unique_ptr<project::RecoveryStore> recoveryStore_;
    QTimer* autosaveTimer_ = nullptr;
    QTimer* dockTitleTimer_ = nullptr;
    std::function<void()> afterSave_;
    int busyCount_ = 0;
    QString busyText_;
    bool darkTheme_ = true;
    bool firstShow_ = true;
    bool stateRestored_ = false;
    bool autosaveInFlight_ = false;
    bool autosaveNotified_ = false;

    // --- scripts full-workspace mode ---
    bool scriptWorkspaceExpanded_ = false;
    QByteArray scriptWorkspaceSavedState_;
    QWidget* scriptWorkspaceSavedCentralWidget_ = nullptr;
    std::vector<std::pair<QDockWidget*, bool>> scriptWorkspaceSavedDockVisibility_;
    std::vector<std::pair<QToolBar*, bool>> scriptWorkspaceSavedToolBarVisibility_;

    // --- shortcut guard for text input ---
    std::vector<std::pair<QAction*, QList<QKeySequence>>> guardedShortcuts_;
    bool textInputFocused_ = false;
    bool numericSpinboxFocused_ = false;
    bool shortcutsCleared_ = false;
};

} // namespace rme::ui
