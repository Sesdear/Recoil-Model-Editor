#pragma once

#include <QObject>

class ToolSyncTest : public QObject {
    Q_OBJECT
private slots:
    void initialState();
    void transitionMatrixFromEditPivot();
    void programmaticToolChanges();
    void editPivotToggleAndHotkey();
    void escapeOutsideDragReturnsToSelect();
    void repeatedToolSwitchCycles();
    void switchToolCancelsPivotDrag();
    void editPivotActionDuringDragExitsToPrevious();
    void escapeDuringDragCancelsAndStaysInTool();
};

class ViewportInteractionTest : public QObject {
    Q_OBJECT
private slots:
    void pivotDragKeepsGeometryAndChild();
    void pivotDragUndoRedo();
    void pivotDragFailsWithLockedChild();
    void independentPivotsForTwoPieces();
    void multiSelectionMoveDrag();
    void multiSelectionEditPivotDrag();
};

class SelectionPivotTest : public QObject {
    Q_OBJECT
private slots:
    void boxSelectVisibleOnlyVersusXRay();
    void boxSelectShiftAddAndCtrlExclude();
    void boxSelectEscapeCancels();
    void selectToolDragFromEmptyStartsBoxSelection();
    void pivotMarkerClickSelectsPieceAndSyncsTree();
    void pivotPresetActions();
    void pivotResetCopyPasteAndSelectedVertex();
};

class InputHandlerAuditTest : public QObject {
    Q_OBJECT
private slots:
    void windowEscapeShortcutFromNonViewportFocus();
    void escapeCancelsCameraDrags();
    void ctrlClickVertexBeatsEditPivotGizmo();
    void missedReleaseCancelsBoxSelect();
    void pressModifiersPreservedForClicks();
    void collisionTargetPersistsOnlyForMoveAndScale();
    void doubleClickForwardingAndF7ShortcutGuard();
};

class FeatureIntegrationTest : public QObject {
    Q_OBJECT
private slots:
    void addMenuCreatesAllPrimitives();
    void roundedPrimitiveInspectorSettings();
    void appearanceInspectorControls();
    void fixedViewsAndHotkeys();
    void unifiedSelectClickDragAndModifiers();
    void moveSnapCtrlShiftPlanesMultiAndStatus();
    void editPivotAndCollisionSnap();
    void toolSwitchingNeverStuckInEditPivot();
    void editorSettingsDialogAndPersistence();
    void windowKeypadShortcutsAndActions();
    void renderingAppearanceAndFixedViewsSmoke();
};

class RotationSnapTest : public QObject {
    Q_OBJECT
private slots:
    void rotationSnapModesFreeCtrlShiftAndShiftPriority();
    void rotationHudAndSnapApi();
    void rotationAllModesMultiSelection();
    void rotationIndividualPivotPoints();
    void rotationLocalAndGlobalAxes();
    void rotationPerspectiveAndOrthographic();
    void rotationSettingsPersistenceAndOptions();
    void rotationRmbFpsModifiersDoNotSnap();
};

class FpsNavigationTest : public QObject {
    Q_OBJECT
private slots:
    void rmbCaptureLifecycle();
    void rmbFromFixedViewPreservesProjection();
    void keyboardMovementAndNoStick();
    void verticalKeysQEOnViewport();
    void wheelDuringFpsDoesNotZoom();
    void escapeCancelsFpsAndPreservesTool();
    void focusLossAndWindowDeactivateCancelFps();
    void leftClickAndDoubleClickIgnoredDuringFps();
    void shortcutOverrideBlocksToolAndSelectionChanges();
    void toolSwitchFrameAllAndFixedViewCancelFps();
    void fpsInputHandlerWASDQEMappingAndCursor();
    void invalidStoredCameraSettingsFallback();
};

class ModelImportUiTest : public QObject {
    Q_OBJECT
private slots:
    void centerToOriginActionUndoRedoAndReframesCamera();
    void placeOnGroundActionUndoRedo();
    void recalcBoundsActionUndoRedo();
    void importDialogCenteringDefaultsAndOptions();
    void frameAllCentersOriginAndFitsRadius();
    void firstGeometryFramesHierarchyInNaturalView();
    void frameAllFocusSelectionAndResetCamera();
    void firstGeometryAppearingAfterEmptyModelFramesNaturally();
};

class TextureEditorTest : public QObject {
    Q_OBJECT
private slots:
    void slotClearUndo();
    void sectionsCollapseIndependently();
    void undoRefreshesDecodedCache();
    void createTextureDialogDefaultsAndRequest();
    void texture2GenerationAndUndo();
    void teamColorMaskEditingAndUndo();
    void previewModesAndZoomControls();
};

class ScriptingUiTest : public QObject {
    Q_OBJECT
private slots:
    void mainWindowDockPanelControlsAndRoleTable();
    void unitExportDialogExistsAndReturnsOptions();
    void luaCodeEditorLineNumbersFoldingFindSyntaxCompletionAndZoom();
    void generateUnitDefOpensTabAndSavePersistsMarksDirty();
    void staleNoticeAppearsAfterModelChange();
    void visualModeSyncsFieldsPreservesCustomCodeAndWarnsOnUnsafeSource();
    void generateAllValidationAndProjectRoundtrip();
    void unitModeSelectionVisibilityAndConfirmation();
    void unitModeRoundtripPreservesCustomLua();
    void unitModeDefGenerationFiltersFields();
    void fullWorkspaceExpandHidesAndRestoresDocks();
};

class TextureLayoutTest : public QObject {
    Q_OBJECT
private slots:
    void initTestCase();
    void cleanup();
    void cleanupTestCase();
    void collapsibleSectionsHideContentAndPersist();
    void panelFitsWidthsAndAdaptiveColumns();
    void previewExpandsAndShowsAtlas();
};

class InterfaceImprovementsTest : public QObject {
    Q_OBJECT
private slots:
    void initTestCase();
    void init();
    void cleanup();
    void toolboxMenuPanelsAndViewportOverlays();
    void workspaceProfilesApplyAndPersist();
    void workspaceStatePersistsAcrossRestart();
    void detachedVisualEditorReattachAndPreserveEdits();
    void visualEditorPanelSharesModel();
    void textureExportUiSettingsAndManualConversion();
};
