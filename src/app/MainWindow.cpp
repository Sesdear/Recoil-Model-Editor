#include "app/MainWindow.h"

#include "app/AnimationPanel.h"
#include "app/CollisionPanel.h"
#include "app/EditorContext.h"
#include "app/EditorSettings.h"
#include "app/ExportDialog.h"
#include "app/ImportDialog.h"
#include "app/InspectorPanel.h"
#include "app/LogPanel.h"
#include "app/LuaCodeEditor.h"
#include "app/OptimizeDialog.h"
#include "app/SceneTreePanel.h"
#include "app/ScriptsPanel.h"
#include "app/SettingsDialog.h"
#include "app/TexturePanel.h"
#include "app/Theme.h"
#include "app/TextureExportOptionsWidget.h"
#include "app/ToolboxMenu.h"
#include "app/VisualEditorPanel.h"
#include "app/VisualEditorWindow.h"
#include "app/WorkspaceManager.h"
#include "collision/CollisionVolumes.h"
#include "core/Geometry.h"
#include "core/Validation.h"
#include "editor/Document.h"
#include "formats/s3o/S3OFormat.h"
#include "importers/Importers.h"
#include "optimization/Optimizer.h"
#include "project/ProjectIO.h"
#include "renderer/FpsCameraController.h"
#include "renderer/ViewportWidget.h"
#include "scene/SceneOps.h"
#include "scene/TransformOps.h"

#include <QAbstractButton>
#include <QAbstractSpinBox>
#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QDebug>
#include <QDialogButtonBox>
#include <QDir>
#include <QDockWidget>
#include <QFileDialog>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QGuiApplication>
#include <QIcon>
#include <QInputDialog>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QSettings>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QSize>
#include <QSizePolicy>
#include <QStandardPaths>
#include <QStatusBar>
#include <QStringList>
#include <QTabWidget>
#include <QTextEdit>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <cmath>
#include <exception>
#include <optional>
#include <string>
#include <utility>

namespace rme::ui {

namespace {

constexpr int kRenderModeCount = 7;
constexpr int kViewPresetCount = 6;
constexpr int kAutosaveIntervalMs = 60000;

const char* const kToolNames[] = {"Select", "Box Select", "Move", "Rotate", "Scale", "Edit Pivot"};
constexpr int kToolCount = 6;
const char* const kToolObjectNames[kToolCount] = {
    "rmeToolSelect", "rmeToolBoxSelect", "rmeToolMove",
    "rmeToolRotate", "rmeToolScale", "rmeToolEditPivot",
};
const char* const kRotationModeNames[] = {
    "Individual Origins", "Median Point", "Active Object", "World Origin",
};
const char* const kSelectionModeNames[] = {"Visible Only", "X-Ray"};
const char* const kPivotDisplayNames[] = {"Show Selected Pivot", "Show All Pivots", "Hide Pivots"};

EditorTool toolFromIndex(int index) {
    static constexpr EditorTool kTools[kToolCount] = {
        EditorTool::Select, EditorTool::BoxSelect, EditorTool::Move,
        EditorTool::Rotate, EditorTool::Scale, EditorTool::EditPivot,
    };
    if (index < 0 || index >= kToolCount) return EditorTool::Select;
    return kTools[index];
}

int indexFromTool(EditorTool tool) {
    return static_cast<int>(tool);
}
const char* const kRenderModeNames[] = {"Solid",          "Wireframe", "Textured", "Textured+Wireframe",
                                        "Collision",      "Normals",   "Team Color"};
const char* const kViewPresetNames[] = {"Сверху", "Снизу", "Спереди", "Сзади", "Слева", "Справа"};
constexpr int kFixedViewCount = 6;
const renderer::FixedView kFixedViews[kFixedViewCount] = {
    renderer::FixedView::PosX, renderer::FixedView::NegX, renderer::FixedView::PosY,
    renderer::FixedView::NegY, renderer::FixedView::PosZ, renderer::FixedView::NegZ,
};
const char* const kFixedViewObjectNames[kFixedViewCount] = {
    "rmeFixedViewPosX", "rmeFixedViewNegX", "rmeFixedViewPosY",
    "rmeFixedViewNegY", "rmeFixedViewPosZ", "rmeFixedViewNegZ",
};
const char* const kFixedViewDescriptions[kFixedViewCount] = {
    "+X (справа)", "-X (слева)", "+Y (сверху)", "-Y (снизу)", "+Z (спереди)", "-Z (сзади)",
};

QString fixedViewComboLabel(renderer::FixedView view) {
    return QStringLiteral("%1 %2")
        .arg(QString::fromLatin1(renderer::fixedViewName(view)))
        .arg(QString::fromUtf8(kFixedViewDescriptions[static_cast<int>(view)]).section(QLatin1Char(' '), 1));
}

QKeySequence keypadShortcut(Qt::KeyboardModifiers modifiers, Qt::Key key) {
    return QKeySequence(QKeyCombination(modifiers | Qt::KeypadModifier, key));
}

QString moveSnapStatusText(renderer::MoveSnapMode mode, float step) {
    if (mode == renderer::MoveSnapMode::Free) return QStringLiteral("Шаг: свободно");
    return QStringLiteral("Шаг: %1").arg(static_cast<double>(step), 0, 'f', 2);
}

struct OptimizeOutcome {
    Result<OptimizationReport> result;
    Model model;
};

struct LodOutcome {
    bool ok = false;
    QString error;
    std::vector<Diagnostic> diagnostics;
    QString path;
    size_t trianglesBefore = 0;
    size_t trianglesAfter = 0;
    size_t pieces = 0;
    int ratioPercent = 0;
};

QString qs(const std::string& value) {
    return QString::fromUtf8(value.data(), static_cast<qsizetype>(value.size()));
}

std::string ss(const QString& value) {
    const QByteArray utf8 = value.toUtf8();
    return std::string(utf8.constData(), static_cast<size_t>(utf8.size()));
}

QString escapeMnemonic(QString text) {
    return text.replace(QLatin1Char('&'), QStringLiteral("&&"));
}

QString diagnosticPrefix(Severity severity) {
    switch (severity) {
        case Severity::Info:
            return QStringLiteral("INFO");
        case Severity::Warning:
            return QStringLiteral("WARN");
        case Severity::Error:
            return QStringLiteral("ERROR");
    }
    return QStringLiteral("INFO");
}

QString firstErrorText(const std::vector<Diagnostic>& diagnostics) {
    for (const Diagnostic& d : diagnostics) {
        if (d.severity == Severity::Error && !d.message.empty()) return qs(d.message);
    }
    for (const Diagnostic& d : diagnostics) {
        if (!d.message.empty()) return qs(d.message);
    }
    return {};
}

QString diagnosticsPlainText(const std::vector<Diagnostic>& diagnostics) {
    QStringList lines;
    lines.reserve(static_cast<qsizetype>(diagnostics.size()));
    for (const Diagnostic& d : diagnostics) {
        lines << QStringLiteral("%1: %2").arg(diagnosticPrefix(d.severity), qs(d.message));
    }
    return lines.join(QLatin1Char('\n'));
}

void logDiagnostics(LogPanel* log, const std::vector<Diagnostic>& diagnostics) {
    if (!log) return;
    for (const Diagnostic& d : diagnostics) {
        switch (d.severity) {
            case Severity::Info:
                log->addInfo(qs(d.message));
                break;
            case Severity::Warning:
                log->addWarning(qs(d.message));
                break;
            case Severity::Error:
                log->addError(qs(d.message));
                break;
        }
    }
}

void showDiagnosticsBox(QWidget* parent, QMessageBox::Icon icon, const QString& title, const QString& text,
                        const QString& info, const std::vector<Diagnostic>& diagnostics,
                        const QString& extraDetails = QString()) {
    QMessageBox box(parent);
    box.setIcon(icon);
    box.setWindowTitle(title);
    box.setText(text);
    if (!info.isEmpty()) box.setInformativeText(info);
    QString details = diagnosticsPlainText(diagnostics);
    if (!extraDetails.isEmpty()) {
        details = details.isEmpty() ? extraDetails : extraDetails + QStringLiteral("\n\n") + details;
    }
    if (!details.isEmpty()) box.setDetailedText(details);
    box.setStandardButtons(QMessageBox::Ok);
    if (QAbstractButton* ok = box.button(QMessageBox::Ok)) {
        ok->setText(QStringLiteral("ОК"));
        if (auto* okButton = qobject_cast<QPushButton*>(ok)) okButton->setIcon(QIcon());
    }
    box.exec();
}

bool looksLikeScriptOverwriteConflict(const std::vector<Diagnostic>& diagnostics) {
    for (const Diagnostic& d : diagnostics) {
        if (d.severity == Severity::Info) continue;
        const QString msg = qs(d.message).toLower();
        const bool mentionsScript = msg.contains(QStringLiteral("lua")) || msg.contains(QStringLiteral("script")) ||
                                    msg.contains(QStringLiteral("скрипт"));
        const bool mentionsConflict = msg.contains(QStringLiteral("existing")) ||
                                      msg.contains(QStringLiteral("already exist")) ||
                                      msg.contains(QStringLiteral("refus")) ||
                                      msg.contains(QStringLiteral("overwrit")) ||
                                      msg.contains(QStringLiteral("not overwrite")) ||
                                      msg.contains(QStringLiteral("уже существ")) ||
                                      msg.contains(QStringLiteral("перезапис"));
        if (mentionsScript && mentionsConflict) return true;
    }
    return false;
}

bool isEditableTextWidget(QWidget* widget) {
    if (!widget) return false;
    if (auto* line = qobject_cast<QLineEdit*>(widget)) return !line->isReadOnly();
    if (auto* textEdit = qobject_cast<QTextEdit*>(widget)) return !textEdit->isReadOnly();
    if (auto* plainEdit = qobject_cast<QPlainTextEdit*>(widget)) return !plainEdit->isReadOnly();
    if (auto* spinBox = qobject_cast<QAbstractSpinBox*>(widget)) return !spinBox->isReadOnly();
    if (auto* combo = qobject_cast<QComboBox*>(widget)) return combo->isEditable();
    return false;
}

bool isNumericSpinBoxWidget(QWidget* widget) {
    if (!widget) return false;
    if (qobject_cast<QAbstractSpinBox*>(widget)) return true;
    if (auto* line = qobject_cast<QLineEdit*>(widget)) {
        return qobject_cast<QAbstractSpinBox*>(line->parentWidget()) != nullptr;
    }
    return false;
}

QString defaultStartDirectory() {
    const QString docs = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    if (!docs.isEmpty() && QDir(docs).exists()) return docs;
    return QDir::homePath();
}

QString lastDirectory(const QSettings& settings, const QString& key, const QString& fallback) {
    const QString stored = settings.value(key).toString();
    if (!stored.isEmpty() && QDir(stored).exists()) return stored;
    return fallback;
}

QString baseModelName(const Model& model) {
    const QString name = qs(model.name);
    return name.isEmpty() ? QStringLiteral("unit") : name;
}

int pieceDepth(const Model& model, PieceId id) {
    int depth = 0;
    const Piece* piece = model.findPiece(id);
    const int limit = static_cast<int>(model.pieces.size()) + 1;
    while (piece && piece->parent != kInvalidPiece && depth < limit) {
        piece = model.findPiece(piece->parent);
        ++depth;
    }
    return depth;
}

QString gridStepLabel(double step) {
    return QString::number(step, 'g', 6);
}

QString formatReal(float value) {
    return QString::number(static_cast<double>(value), 'f', 3);
}

void applyEditorSettingsToViewport(renderer::ViewportWidget* viewport,
                                   const EditorSettingsData& settings) {
    if (!viewport) return;
    renderer::ViewportOptions options = viewport->viewportOptions();
    options.standardMoveStep = static_cast<float>(settings.standardMoveStep);
    options.fineMoveStep = static_cast<float>(settings.fineMoveStep);
    options.rotationSnapStep = static_cast<float>(settings.rotationSnapStep);
    options.fineRotationSnapStep = static_cast<float>(settings.fineRotationSnapStep);
    viewport->setViewportOptions(options);

    renderer::FpsCameraSettings camera;
    camera.movementSpeed = static_cast<float>(settings.cameraMovementSpeed);
    camera.mouseSensitivity = static_cast<float>(settings.cameraMouseSensitivity);
    camera.sprintMultiplier = static_cast<float>(settings.cameraSprintMultiplier);
    camera.precisionMultiplier = static_cast<float>(settings.cameraPrecisionMultiplier);
    camera.invertY = settings.cameraInvertY;
    viewport->setFpsCameraSettings(camera);
    viewport->setFovYDegrees(static_cast<float>(settings.cameraFovDegrees));
}

QIcon stateIcon(const QString& baseName) {
    QIcon icon;
    icon.addFile(QStringLiteral(":/icons/%1.png").arg(baseName), QSize(), QIcon::Normal, QIcon::Off);
    icon.addFile(QStringLiteral(":/icons/%1_on.png").arg(baseName), QSize(), QIcon::Normal, QIcon::On);
    icon.addFile(QStringLiteral(":/icons/%1_on.png").arg(baseName), QSize(), QIcon::Active, QIcon::On);
    icon.addFile(QStringLiteral(":/icons/%1.png").arg(baseName), QSize(), QIcon::Active, QIcon::Off);
    return icon;
}

/// Scroll container for dock panels whose natural minimum size would otherwise
/// force the whole dock area to grow. Keeps the dock compact and makes every
/// control reachable through scrollbars on small windows.
class PanelScrollArea : public QScrollArea {
public:
    explicit PanelScrollArea(QWidget* content, QWidget* parent = nullptr) : QScrollArea(parent) {
        setObjectName(QStringLiteral("rmePanelScroll"));
        setFrameShape(QFrame::NoFrame);
        setWidgetResizable(true);
        setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
        setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
        if (viewport()) viewport()->setAutoFillBackground(false);
        setWidget(content);
    }

    QSize sizeHint() const override { return QSize(320, 260); }
    QSize minimumSizeHint() const override { return QSize(100, 80); }
};

} // namespace

// ===========================================================================
// Construction / destruction
// ===========================================================================

MainWindow::MainWindow(QWidget* parent) : QMainWindow(parent) {
    setObjectName(QStringLiteral("rmeMainWindow"));
    setWindowTitle(QStringLiteral("Recoil Model Editor"));
    setMinimumSize(1024, 640);
    setDockNestingEnabled(true);
    setDockOptions(QMainWindow::AnimatedDocks | QMainWindow::AllowTabbedDocks | QMainWindow::AllowNestedDocks);
    setTabPosition(Qt::AllDockWidgetAreas, QTabWidget::North);
    // Let the bottom dock span the full window width so the log/statistics
    // panel stays readable while left/right panels occupy the upper area.
    setCorner(Qt::BottomLeftCorner, Qt::BottomDockWidgetArea);
    setCorner(Qt::BottomRightCorner, Qt::BottomDockWidgetArea);

    // --- Project services (recent list + crash-recovery autosave) ---
    const QString appData = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    recentProjects_ = std::make_unique<project::RecentProjects>(ss(QDir(appData).filePath(QStringLiteral("recent.json"))));
    recentProjects_->reload();
    recoveryStore_ = std::make_unique<project::RecoveryStore>(ss(QDir(appData).filePath(QStringLiteral("autosave"))));

    // --- Editor context + OpenGL viewport ---
    context_ = new EditorContext(this);
    viewport_ = new renderer::ViewportWidget(this);
    viewport_->setObjectName(QStringLiteral("rmeViewport"));
    viewport_->setFocusPolicy(Qt::StrongFocus);
    setCentralWidget(viewport_);
    context_->setViewport(viewport_);

    // The application theme was applied by main() from the same setting.
    darkTheme_ = QSettings().value(QStringLiteral("theme/dark"), true).toBool();
    viewport_->setDarkTheme(darkTheme_);
    applyEditorSettingsToViewport(viewport_, loadEditorSettings());

    createDocks();
    visualEditorWindow_ = new VisualEditorWindow(this);
    visualEditorWindow_->setCloseAllowed(false);
    createActions();
    createMenus();
    createToolBar();
    createStatusBar();
    createToolbox();
    wireSignals();

    syncViewActionsFromViewport();
    updateThemeUi();
    refreshUi();

    logPanel_->addInfo(QStringLiteral("Recoil Model Editor %1 запущен.").arg(QStringLiteral(RME_VERSION)));
    logPanel_->addInfo(QStringLiteral(
        "Горячие клавиши: Q — Select (клик и рамка), W/E/R — Move/Rotate/Scale, T — Edit Pivot, "
        "A — выделить все, Alt+A — снять выделение, Esc — отмена/Select, F — фокус, Home — показать всё, "
        "NumPad 1/3/7 (+Ctrl) — фиксированные виды, NumPad 5 — перспектива/орто, "
        "ПКМ + мышь/WASD/QE (Shift — быстрее, Ctrl — точнее, колесо — скорость) — FPS-навигация, "
        "Ctrl/Shift при перемещении — шаг 1.00/0.10, Ctrl+Z / Ctrl+Shift+Z — отмена и повтор."));
    statusBar()->showMessage(QStringLiteral("Готово"), 4000);

    autosaveTimer_ = new QTimer(this);
    autosaveTimer_->setInterval(kAutosaveIntervalMs);
    connect(autosaveTimer_, &QTimer::timeout, this, &MainWindow::autosaveTick);
    autosaveTimer_->start();

    // Keep tabified dock groups free of a redundant second title bar.
    dockTitleTimer_ = new QTimer(this);
    dockTitleTimer_->setInterval(250);
    connect(dockTitleTimer_, &QTimer::timeout, this, &MainWindow::syncTabifiedDockTitleBars);
    dockTitleTimer_->start();

    restoreWindowSettings();

    // Ask about a crash-recovery autosave once the window is on screen.
    QTimer::singleShot(0, this, &MainWindow::checkRecoveryOnStartup);
}

MainWindow::~MainWindow() {
    // Avoid focus notifications from application-wide signals while the child
    // widgets are being destroyed and this derived object is already tearing down.
    disconnect(qApp, &QApplication::focusChanged, this, &MainWindow::onFocusChanged);
    // Restore the central viewport if the window is destroyed while the
    // Scripts workspace is expanded, so QMainWindow owns/deletes it normally.
    if (scriptWorkspaceSavedCentralWidget_ != nullptr) {
        setCentralWidget(scriptWorkspaceSavedCentralWidget_);
        scriptWorkspaceSavedCentralWidget_ = nullptr;
    }
    if (visualEditorDetached_) reattachVisualEditor();
    if (visualEditorWindow_ != nullptr) {
        visualEditorWindow_->setCloseAllowed(true);
        visualEditorWindow_->hide();
        delete visualEditorWindow_;
        visualEditorWindow_ = nullptr;
    }
    // Destroy docks (and the panels they host) while EditorContext is still
    // alive: panels disconnect their context listeners in their destructors.
    const QList<QDockWidget*> docks = {sceneDock_,     inspectorDock_, collisionDock_,
                                       textureDock_,   logDock_,       statisticsDock_,
                                       animationDock_, timelineDock_,  scriptsDock_,
                                       visualEditorDock_};
    for (QDockWidget* dock : docks) {
        delete dock;
    }
    sceneDock_ = inspectorDock_ = collisionDock_ = textureDock_ = logDock_ = statisticsDock_ =
        animationDock_ = timelineDock_ = scriptsDock_ = visualEditorDock_ = nullptr;
    scriptsPanel_ = nullptr;
    visualEditorPanel_ = nullptr;
    animationPanel_ = nullptr;
    logPanel_ = nullptr;
    delete context_;
    context_ = nullptr;
}

// ===========================================================================
// UI construction
// ===========================================================================

void MainWindow::createDocks() {
    sceneTreePanel_ = new SceneTreePanel(context_, this);
    inspectorPanel_ = new InspectorPanel(context_, this);
    collisionPanel_ = new CollisionPanel(context_, this);
    texturePanel_ = new TexturePanel(context_, this);
    animationPanel_ = new AnimationPanel(context_, this);
    scriptsPanel_ = new ScriptsPanel(context_, this);
    visualEditorPanel_ = new VisualEditorPanel(context_, this);
    logPanel_ = new LogPanel(this);

    auto makeDock = [this](const QString& title, const QString& objectName, QWidget* widget) {
        auto* dock = new QDockWidget(title, this);
        dock->setObjectName(objectName);
        dock->setFeatures(QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetFloatable |
                          QDockWidget::DockWidgetClosable);
        dock->setAllowedAreas(Qt::AllDockWidgetAreas);
        dock->setWidget(widget);
        return dock;
    };

    // Panels with large natural minimum sizes live inside scroll containers so
    // they never force dock groups (and the central viewport) to a huge size.
    sceneDock_ = makeDock(QStringLiteral("Сцена"), QStringLiteral("rmeDockScene"), sceneTreePanel_);
    inspectorDock_ = makeDock(QStringLiteral("Инспектор"), QStringLiteral("rmeDockInspector"),
                              new PanelScrollArea(inspectorPanel_));
    collisionDock_ = makeDock(QStringLiteral("Коллизии"), QStringLiteral("rmeDockCollision"),
                              new PanelScrollArea(collisionPanel_));
    textureDock_ = makeDock(QStringLiteral("Текстуры"), QStringLiteral("rmeDockTexture"),
                            new PanelScrollArea(texturePanel_));
    logDock_ = makeDock(QStringLiteral("Журнал"), QStringLiteral("rmeDockLog"), logPanel_);
    QWidget* statsWidget = logPanel_->takeStatisticsWidget();
    statisticsDock_ = makeDock(QStringLiteral("Статистика"), QStringLiteral("rmeDockStatistics"),
                               statsWidget ? new PanelScrollArea(statsWidget)
                                           : static_cast<QWidget*>(new QLabel(QStringLiteral("Статистика"), this)));
    QWidget* timelineWidget = animationPanel_->takeTimelineWidget();
    timelineDock_ = makeDock(QStringLiteral("Timeline"), QStringLiteral("rmeDockTimeline"),
                             timelineWidget ? timelineWidget
                                            : static_cast<QWidget*>(new QLabel(QStringLiteral("Timeline"), this)));
    animationDock_ = makeDock(QStringLiteral("Анимации"), QStringLiteral("rmeDockAnimation"),
                              new PanelScrollArea(animationPanel_));
    // The Scripts panel hosts a code editor that needs real height, so it is
    // placed directly into its dock without the generic scroll container.
    scriptsDock_ = makeDock(QStringLiteral("Скрипты"), QStringLiteral("rmeDockScripts"), scriptsPanel_);
    visualEditorDock_ = makeDock(QStringLiteral("Visual Editor"), QStringLiteral("rmeDockVisualEditor"),
                                 new PanelScrollArea(visualEditorPanel_));

    applyDefaultLayout();
}

void MainWindow::applyDefaultLayout() {
    QDockWidget* docks[] = {sceneDock_,        inspectorDock_,  collisionDock_,
                            textureDock_,      logDock_,        statisticsDock_,
                            animationDock_,    timelineDock_,   scriptsDock_,
                            visualEditorDock_};
    for (QDockWidget* dock : docks) {
        if (!dock) continue;
        if (dock->isFloating()) dock->setFloating(false);
        removeDockWidget(dock);
    }
    addDockWidget(Qt::LeftDockWidgetArea, sceneDock_);
    addDockWidget(Qt::RightDockWidgetArea, inspectorDock_);
    addDockWidget(Qt::RightDockWidgetArea, collisionDock_);
    tabifyDockWidget(inspectorDock_, collisionDock_);
    addDockWidget(Qt::RightDockWidgetArea, textureDock_);
    tabifyDockWidget(inspectorDock_, textureDock_);
    addDockWidget(Qt::RightDockWidgetArea, scriptsDock_);
    tabifyDockWidget(inspectorDock_, scriptsDock_);
    addDockWidget(Qt::RightDockWidgetArea, visualEditorDock_);
    tabifyDockWidget(inspectorDock_, visualEditorDock_);
    addDockWidget(Qt::BottomDockWidgetArea, logDock_);
    addDockWidget(Qt::BottomDockWidgetArea, statisticsDock_);
    tabifyDockWidget(logDock_, statisticsDock_);
    addDockWidget(Qt::BottomDockWidgetArea, animationDock_);
    tabifyDockWidget(logDock_, animationDock_);
    addDockWidget(Qt::BottomDockWidgetArea, timelineDock_);
    tabifyDockWidget(logDock_, timelineDock_);
    inspectorDock_->raise();
    logDock_->raise();
    for (QDockWidget* dock : docks) {
        if (!dock) continue;
        if (visualEditorDetached_ && (dock == scriptsDock_ || dock == animationDock_)) {
            dock->hide();
            continue;
        }
        dock->show();
    }
    applyDockSizes();
    syncTabifiedDockTitleBars();
}

void MainWindow::applyDockSizes() {
    const int w = qMax(width(), 900);
    const int h = qMax(height(), 600);
    // Side panels get generous defaults on wide windows and scale down
    // proportionally (with lower clamps) on smaller screens.
    const double sideScale = w >= 1440 ? 1.0 : static_cast<double>(w) / 1440.0;
    const int left = qMax(240, qRound(300.0 * sideScale));
    const int right = qMax(460, qRound(570.0 * sideScale));
    const int bottom = qBound(265, qRound(h * 0.28), 290);
    if (sceneDock_ && inspectorDock_) {
        resizeDocks({sceneDock_, inspectorDock_}, {left, right}, Qt::Horizontal);
    }
    if (logDock_) resizeDocks({logDock_}, {bottom}, Qt::Vertical);
}

void MainWindow::syncTabifiedDockTitleBars() {
    const QList<QDockWidget*> docks = {sceneDock_,     inspectorDock_, collisionDock_,
                                       textureDock_,   logDock_,       statisticsDock_,
                                       animationDock_, timelineDock_,  scriptsDock_,
                                       visualEditorDock_};
    for (QDockWidget* dock : docks) {
        if (!dock) continue;
        const bool tabbed = !tabifiedDockWidgets(dock).isEmpty();
        const bool hidden = dock->property("rmeTabbedTitleHidden").toBool();
        if (tabbed && !hidden) {
            // The grouped tab bar already shows the title; hide the redundant
            // per-dock title bar while the dock is tabified.
            auto* spacer = new QWidget(dock);
            spacer->setObjectName(QStringLiteral("rmeTabbedTitleSpacer"));
            spacer->setFixedHeight(0);
            spacer->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
            dock->setTitleBarWidget(spacer);
            dock->setProperty("rmeTabbedTitleHidden", true);
        } else if (!tabbed && hidden) {
            // Un-tabified / floating docks get the standard movable title bar back.
            dock->setTitleBarWidget(nullptr);
            dock->setProperty("rmeTabbedTitleHidden", false);
        }
    }
}

void MainWindow::createActions() {
    auto makeAction = [this](const QString& text, const QString& iconText = QString(),
                             const QKeySequence& shortcut = QKeySequence()) {
        auto* action = new QAction(text, this);
        if (!iconText.isEmpty()) action->setIconText(iconText);
        if (!shortcut.isEmpty()) action->setShortcut(shortcut);
        return action;
    };
    auto iconFor = [](const QString& name) { return QIcon(QStringLiteral(":/icons/%1.png").arg(name)); };
    auto addGuarded = [this](QAction* action) {
        if (action && !action->shortcuts().isEmpty()) {
            guardedShortcuts_.emplace_back(action, action->shortcuts());
        }
    };

    // --- File ---------------------------------------------------------------
    newProjectAction_ = makeAction(QStringLiteral("Создать проект"), QStringLiteral("New"),
                                   QKeySequence(QStringLiteral("Ctrl+N")));
    newProjectAction_->setIcon(iconFor(QStringLiteral("new")));
    newProjectAction_->setToolTip(QStringLiteral("Создать новый пустой проект (Ctrl+N)"));
    newProjectAction_->setStatusTip(QStringLiteral("Создать новый проект"));

    openProjectAction_ = makeAction(QStringLiteral("Открыть проект..."), QStringLiteral("Open"),
                                    QKeySequence(QStringLiteral("Ctrl+O")));
    openProjectAction_->setIcon(iconFor(QStringLiteral("open")));
    openProjectAction_->setToolTip(QStringLiteral("Открыть проект .rmodel (Ctrl+O)"));
    openProjectAction_->setStatusTip(QStringLiteral("Открыть сохранённый проект .rmodel"));

    importModelAction_ = makeAction(QStringLiteral("Импорт модели..."), QStringLiteral("Import"),
                                    QKeySequence(QStringLiteral("Ctrl+I")));
    importModelAction_->setIcon(iconFor(QStringLiteral("import")));
    importModelAction_->setToolTip(QStringLiteral("Импортировать модель (OBJ, FBX, STL, S3O, glTF, GLB, DAE) (Ctrl+I)"));
    importModelAction_->setStatusTip(QStringLiteral("Импортировать модель из внешнего формата"));

    saveProjectAction_ = makeAction(QStringLiteral("Сохранить проект"), QStringLiteral("Save"),
                                    QKeySequence(QStringLiteral("Ctrl+S")));
    saveProjectAction_->setIcon(iconFor(QStringLiteral("save")));
    saveProjectAction_->setToolTip(QStringLiteral("Сохранить проект (Ctrl+S)"));
    saveProjectAction_->setStatusTip(QStringLiteral("Сохранить проект в файл .rmodel"));

    saveProjectAsAction_ = makeAction(QStringLiteral("Сохранить проект как..."), QString(),
                                      QKeySequence(QStringLiteral("Ctrl+Shift+S")));
    saveProjectAsAction_->setToolTip(QStringLiteral("Сохранить проект под новым именем (Ctrl+Shift+S)"));
    saveProjectAsAction_->setStatusTip(QStringLiteral("Сохранить проект в новый файл .rmodel"));

    exportS3OAction_ = makeAction(QStringLiteral("Экспорт S3O..."), QStringLiteral("S3O"));
    exportS3OAction_->setIcon(iconFor(QStringLiteral("export_s3o")));
    exportS3OAction_->setToolTip(QStringLiteral("Экспортировать модель в бинарный файл S3O"));
    exportS3OAction_->setStatusTip(QStringLiteral("Экспортировать модель в S3O"));

    exportPackageAction_ = makeAction(QStringLiteral("Экспорт полного пакета Recoil..."), QStringLiteral("Package"));
    exportPackageAction_->setIcon(iconFor(QStringLiteral("export_package")));
    exportPackageAction_->setToolTip(QStringLiteral("Экспортировать полный пакет Recoil (S3O, текстуры, UnitDef и Lua-скрипты)"));
    exportPackageAction_->setStatusTip(QStringLiteral("Экспортировать полный пакет Recoil"));

    exitAction_ = makeAction(QStringLiteral("Выход"), QString(), QKeySequence(QStringLiteral("Ctrl+Q")));
    exitAction_->setMenuRole(QAction::QuitRole);
    exitAction_->setToolTip(QStringLiteral("Выйти из приложения (Ctrl+Q)"));
    exitAction_->setStatusTip(QStringLiteral("Закрыть Recoil Model Editor"));

    // --- Edit ---------------------------------------------------------------
    undoAction_ = makeAction(QStringLiteral("Отменить"), QStringLiteral("Undo"), QKeySequence(QStringLiteral("Ctrl+Z")));
    undoAction_->setIcon(iconFor(QStringLiteral("undo")));
    undoAction_->setToolTip(QStringLiteral("Отменить последнее действие (Ctrl+Z)"));
    undoAction_->setStatusTip(QStringLiteral("Отменить последнее изменение модели"));
    addGuarded(undoAction_);

    redoAction_ = makeAction(QStringLiteral("Повторить"), QStringLiteral("Redo"));
    redoAction_->setShortcuts({QKeySequence(QStringLiteral("Ctrl+Shift+Z")), QKeySequence(QStringLiteral("Ctrl+Y"))});
    redoAction_->setIcon(iconFor(QStringLiteral("redo")));
    redoAction_->setToolTip(QStringLiteral("Повторить отменённое действие (Ctrl+Shift+Z / Ctrl+Y)"));
    redoAction_->setStatusTip(QStringLiteral("Повторить отменённое изменение модели"));
    addGuarded(redoAction_);

    duplicateAction_ = makeAction(QStringLiteral("Дублировать деталь"), QString(),
                                  QKeySequence(QStringLiteral("Ctrl+D")));
    duplicateAction_->setToolTip(QStringLiteral("Дублировать выделенные детали вместе с дочерними (Ctrl+D)"));
    duplicateAction_->setStatusTip(QStringLiteral("Создать копии выделенных деталей"));
    addGuarded(duplicateAction_);

    deleteAction_ = makeAction(QStringLiteral("Удалить деталь"), QString(), QKeySequence(QKeySequence::Delete));
    deleteAction_->setToolTip(QStringLiteral("Удалить выделенные детали (Del)"));
    deleteAction_->setStatusTip(QStringLiteral("Удалить выделенные детали из модели"));
    addGuarded(deleteAction_);

    selectAllAction_ = makeAction(QStringLiteral("Выделить все детали"), QString(),
                                  QKeySequence(QStringLiteral("A")));
    selectAllAction_->setShortcuts({QKeySequence(QStringLiteral("A")),
                                    QKeySequence(QStringLiteral("Ctrl+A"))});
    selectAllAction_->setToolTip(QStringLiteral("Выделить все детали модели (A / Ctrl+A)"));
    selectAllAction_->setStatusTip(QStringLiteral("Выделить все детали"));
    addGuarded(selectAllAction_);

    deselectAction_ = makeAction(QStringLiteral("Снять выделение"), QString(),
                                 QKeySequence(QStringLiteral("Alt+A")));
    deselectAction_->setShortcuts({QKeySequence(QStringLiteral("Alt+A")),
                                   QKeySequence(QStringLiteral("Ctrl+Shift+A"))});
    deselectAction_->setToolTip(QStringLiteral("Снять выделение со всех деталей (Alt+A / Ctrl+Shift+A)"));
    deselectAction_->setStatusTip(QStringLiteral("Снять выделение"));
    addGuarded(deselectAction_);

    escapeAction_ = makeAction(QStringLiteral("Отмена операции / Select"), QString(), QKeySequence(Qt::Key_Escape));
    escapeAction_->setObjectName(QStringLiteral("rmeActionEscape"));
    escapeAction_->setToolTip(QStringLiteral("Отменить перетаскивание или вернуться к инструменту Select (Esc)"));
    addAction(escapeAction_); // registers the window-level Esc shortcut

    settingsAction_ = makeAction(QStringLiteral("Настройки редактора..."));
    settingsAction_->setObjectName(QStringLiteral("rmeActionSettings"));
    settingsAction_->setToolTip(QStringLiteral("Настройки шагов перемещения и другие параметры редактора"));
    settingsAction_->setStatusTip(QStringLiteral("Открыть настройки редактора"));

    // --- Model --------------------------------------------------------------
    validateAction_ = makeAction(QStringLiteral("Проверить модель"), QString(), QKeySequence(Qt::Key_F7));
    validateAction_->setToolTip(QStringLiteral("Проверить структуру, геометрию и материалы модели (F7)"));
    validateAction_->setStatusTip(QStringLiteral("Проверить модель и показать найденные проблемы"));
    addGuarded(validateAction_);

    generateCollisionsAction_ = makeAction(QStringLiteral("Сгенерировать коллизии (Box)"));
    generateCollisionsAction_->setToolTip(QStringLiteral("Автоматически построить Box-коллизии для всех деталей, unit collision и selection volume"));
    generateCollisionsAction_->setStatusTip(QStringLiteral("Сгенерировать коллизии Box для всей модели"));

    autoFitAction_ = makeAction(QStringLiteral("Автоподгон S3O границ"));
    autoFitAction_->setToolTip(QStringLiteral("Пересчитать S3O radius, height и mid по геометрии модели"));
    autoFitAction_->setStatusTip(QStringLiteral("Автоматически подогнать S3O bounds"));

    centerToOriginAction_ = makeAction(QStringLiteral("Center to Origin"));
    centerToOriginAction_->setObjectName(QStringLiteral("rmeModelCenterToOrigin"));
    centerToOriginAction_->setToolTip(QStringLiteral("Переместить геометрический центр модели в начало координат (0, 0, 0)"));
    centerToOriginAction_->setStatusTip(QStringLiteral("Центрировать модель в начале координат"));

    placeOnGroundAction_ = makeAction(QStringLiteral("Place on Ground"));
    placeOnGroundAction_->setObjectName(QStringLiteral("rmeModelPlaceOnGround"));
    placeOnGroundAction_->setToolTip(QStringLiteral("Центрировать модель по X/Z и опустить нижнюю границу на Y = 0"));
    placeOnGroundAction_->setStatusTip(QStringLiteral("Поставить модель на землю (Y = 0)"));

    recalculateBoundsAction_ = makeAction(QStringLiteral("Recalculate Bounding Box"));
    recalculateBoundsAction_->setObjectName(QStringLiteral("rmeModelRecalculateBounds"));
    recalculateBoundsAction_->setToolTip(QStringLiteral("Пересчитать Bounding Box модели (S3O bounds и ручной bounding box)"));
    recalculateBoundsAction_->setStatusTip(QStringLiteral("Пересчитать Bounding Box модели"));

    optimizeAction_ = makeAction(QStringLiteral("Оптимизировать модель..."));
    optimizeAction_->setToolTip(QStringLiteral("Сварка вершин, очистка вырожденных треугольников, оптимизация текстур и др."));
    optimizeAction_->setStatusTip(QStringLiteral("Открыть диалог оптимизации модели"));

    createLodAction_ = makeAction(QStringLiteral("Создать упрощённый LOD..."));
    createLodAction_->setToolTip(QStringLiteral("Построить упрощённую копию модели и сохранить её отдельным файлом (.s3o или .rmodel)"));
    createLodAction_->setStatusTip(QStringLiteral("Создать упрощённый LOD в отдельном файле"));

    // --- View: render modes ------------------------------------------------
    renderModeGroup_ = new QActionGroup(this);
    renderModeGroup_->setExclusive(true);
    const QString renderLabels[kRenderModeCount] = {
        QStringLiteral("Сплошной (Solid)"),
        QStringLiteral("Каркас (Wireframe)"),
        QStringLiteral("Текстуры (Textured)"),
        QStringLiteral("Текстуры + каркас (Textured + Wireframe)"),
        QStringLiteral("Коллизии (Collision)"),
        QStringLiteral("Нормали (Normals)"),
        QStringLiteral("Командный цвет (Team Color)"),
    };

    // --- Add: geometric primitives -----------------------------------------
    struct PrimitiveActionDef {
        PrimitiveType type;
        const char* label;
        const char* objectName;
        const char* tooltip;
    };
    const PrimitiveActionDef primitiveDefs[] = {
        {PrimitiveType::Cube, "Cube", "rmeAddCube", "Добавить куб как отдельную часть"},
        {PrimitiveType::Sphere, "Sphere", "rmeAddSphere", "Добавить сферу как отдельную часть"},
        {PrimitiveType::Cylinder, "Cylinder", "rmeAddCylinder", "Добавить цилиндр как отдельную часть"},
        {PrimitiveType::Cone, "Cone", "rmeAddCone", "Добавить конус как отдельную часть"},
        {PrimitiveType::Plane, "Plane", "rmeAddPlane", "Добавить плоскость как отдельную часть"},
        {PrimitiveType::Capsule, "Capsule", "rmeAddCapsule", "Добавить капсулу как отдельную часть"},
        {PrimitiveType::Torus, "Torus", "rmeAddTorus", "Добавить тор как отдельную часть"},
        {PrimitiveType::Empty, "Empty", "rmeAddEmpty", "Добавить пустой объект-маркер без геометрии"},
    };
    for (const PrimitiveActionDef& def : primitiveDefs) {
        QAction* action = makeAction(QString::fromLatin1(def.label));
        action->setObjectName(QString::fromLatin1(def.objectName));
        action->setToolTip(QString::fromUtf8(def.tooltip));
        action->setStatusTip(QString::fromUtf8(def.tooltip));
        connect(action, &QAction::triggered, this,
                [this, type = def.type]() { addPrimitiveAction(static_cast<int>(type)); });
        addPrimitiveActions_.push_back(action);
    }
    addHelperOptionAction_ = makeAction(QStringLiteral("Создать как вспомогательную (не экспортировать)"));
    addHelperOptionAction_->setObjectName(QStringLiteral("rmeAddAsHelper"));
    addHelperOptionAction_->setCheckable(true);
    addHelperOptionAction_->setToolTip(
        QStringLiteral("Новые примитивы создаются как вспомогательная геометрия и исключаются из экспорта S3O"));
    addHelperOptionAction_->setStatusTip(QStringLiteral("Создавать примитивы как вспомогательную геометрию"));
    for (int i = 0; i < kRenderModeCount; ++i) {
        QAction* action = makeAction(renderLabels[i]);
        action->setCheckable(true);
        action->setData(i);
        action->setToolTip(QStringLiteral("Режим отображения: %1").arg(QString::fromUtf8(kRenderModeNames[i])));
        renderModeGroup_->addAction(action);
        renderModeActions_.push_back(action);
    }
    connect(renderModeGroup_, &QActionGroup::triggered, this, [this](QAction* action) {
        if (action) applyRenderMode(action->data().toInt());
    });

    // --- Tools: UI reflects ToolManager (single source of truth) -----------
    struct ToolDef {
        const char* label;
        const char* iconBase;
        const char* tooltip;
        Qt::Key key;
    };
    const ToolDef toolDefs[kToolCount] = {
        {"Select", "gizmo_select", "Инструмент выделения: клик по объекту/пустому месту или перетаскивание рамкой (Q). Shift — добавить, Ctrl — исключить", Qt::Key_Q},
        {"Box Select", "gizmo_select", "Устаревший режим: выделение рамкой встроено в инструмент Select", Qt::Key_B},
        {"Move", "gizmo_move", "Перемещение выделенных деталей (W). Ctrl — шаг 1.00, Shift — шаг 0.10", Qt::Key_W},
        {"Rotate", "gizmo_rotate", "Вращение выделенных деталей (E)", Qt::Key_E},
        {"Scale", "gizmo_scale", "Масштабирование выделенных деталей (R)", Qt::Key_R},
        {"Edit Pivot", "gizmo_pivot", "Edit Pivot: редактирование Pivot Point без перемещения геометрии (T). Повторное нажатие выходит из режима", Qt::Key_T},
    };
    for (int i = 0; i < kToolCount; ++i) {
        const ToolDef& def = toolDefs[i];
        const bool legacyBoxSelect = static_cast<EditorTool>(i) == EditorTool::BoxSelect;
        QAction* action = makeAction(QString::fromLatin1(def.label), QString::fromLatin1(def.label),
                                     legacyBoxSelect ? QKeySequence() : QKeySequence(def.key));
        action->setObjectName(QString::fromLatin1(kToolObjectNames[i]));
        action->setIcon(stateIcon(QString::fromLatin1(def.iconBase)));
        action->setCheckable(true);
        action->setData(i);
        action->setToolTip(QString::fromUtf8(def.tooltip));
        action->setStatusTip(QString::fromUtf8(def.tooltip));
        if (legacyBoxSelect) action->setVisible(false);
        toolActions_.push_back(action);
        if (!legacyBoxSelect) addGuarded(action);
        connect(action, &QAction::triggered, this, [this, i]() {
            if (!context_) return;
            context_->triggerTool(toolFromIndex(i));
            syncToolActions();
            if (context_->viewport()) context_->viewport()->setFocus(Qt::OtherFocusReason);
        });
    }

    gizmoLocalAction_ = makeAction(QStringLiteral("Локальные оси (Local)"), QStringLiteral("Local"));
    gizmoLocalAction_->setObjectName(QStringLiteral("rmeGizmoLocalAction"));
    gizmoLocalAction_->setCheckable(true);
    gizmoLocalAction_->setToolTip(QStringLiteral("Gizmo в локальных осях детали (вкл.) или в глобальных осях мира (выкл.)"));
    gizmoLocalAction_->setStatusTip(QStringLiteral("Переключить локальные / глобальные оси Gizmo"));

    gridSnapAction_ = makeAction(QStringLiteral("Привязка к сетке"), QStringLiteral("Snap"));
    gridSnapAction_->setObjectName(QStringLiteral("rmeGridSnapAction"));
    gridSnapAction_->setCheckable(true);
    gridSnapAction_->setToolTip(QStringLiteral("Привязка перемещения к шагу сетки"));
    gridSnapAction_->setStatusTip(QStringLiteral("Включить / выключить привязку к сетке"));

    vertexSnapAction_ = makeAction(QStringLiteral("Vertex Snap"), QStringLiteral("VSnap"));
    vertexSnapAction_->setObjectName(QStringLiteral("rmeVertexSnapAction"));
    vertexSnapAction_->setCheckable(true);
    vertexSnapAction_->setToolTip(QStringLiteral("Привязка Pivot к ближайшим вершинам при перетаскивании в Edit Pivot"));
    vertexSnapAction_->setStatusTip(QStringLiteral("Включить / выключить привязку к вершинам"));

    gridStepGroup_ = new QActionGroup(this);
    gridStepGroup_->setExclusive(true);
    gridSteps_ = {0.05, 0.1, 0.25, 0.5, 1.0, 2.0, 5.0, 10.0};
    for (double step : gridSteps_) {
        QAction* action = makeAction(gridStepLabel(step));
        action->setCheckable(true);
        action->setData(step);
        action->setToolTip(QStringLiteral("Шаг привязки к сетке: %1").arg(gridStepLabel(step)));
        gridStepGroup_->addAction(action);
        gridStepActions_.push_back(action);
    }
    connect(gridStepGroup_, &QActionGroup::triggered, this, [this](QAction* action) {
        if (action) applyGridStep(action->data().toDouble());
    });

    projectionAction_ = makeAction(QStringLiteral("Ортогональная проекция"), QStringLiteral("Persp"));
    projectionAction_->setObjectName(QStringLiteral("rmeProjectionAction"));
    projectionAction_->setCheckable(true);
    projectionAction_->setShortcut(keypadShortcut(Qt::NoModifier, Qt::Key_5));
    projectionAction_->setToolTip(QStringLiteral("Проекция: перспективная. Переключить на ортогональную (NumPad 5)."));
    addGuarded(projectionAction_);

    // --- View: camera presets, framing ------------------------------------
    static constexpr renderer::FixedView kPresetToFixed[kViewPresetCount] = {
        renderer::FixedView::PosY, renderer::FixedView::NegY, renderer::FixedView::PosZ,
        renderer::FixedView::NegZ, renderer::FixedView::NegX, renderer::FixedView::PosX,
    };
    for (int i = 0; i < kViewPresetCount; ++i) {
        QAction* action = makeAction(QString::fromUtf8(kViewPresetNames[i]));
        action->setData(i);
        action->setToolTip(QStringLiteral("Фиксированный ортогональный ракурс: %1").arg(QString::fromUtf8(kViewPresetNames[i])));
        viewPresetActions_.push_back(action);
        connect(action, &QAction::triggered, this, [this, i]() { applyFixedView(static_cast<int>(kPresetToFixed[i])); });
    }

    // --- View: six fixed orthographic axis views (NumPad 1/3/7 + Ctrl) -----
    const QKeySequence fixedShortcuts[kFixedViewCount] = {
        keypadShortcut(Qt::NoModifier, Qt::Key_3),
        keypadShortcut(Qt::ControlModifier, Qt::Key_3),
        keypadShortcut(Qt::NoModifier, Qt::Key_7),
        keypadShortcut(Qt::ControlModifier, Qt::Key_7),
        keypadShortcut(Qt::NoModifier, Qt::Key_1),
        keypadShortcut(Qt::ControlModifier, Qt::Key_1),
    };
    for (int i = 0; i < kFixedViewCount; ++i) {
        const QString label = QStringLiteral("%1 — фиксированный ортогональный вид")
                                  .arg(QString::fromUtf8(kFixedViewDescriptions[i]));
        QAction* action = makeAction(label);
        action->setObjectName(QString::fromLatin1(kFixedViewObjectNames[i]));
        action->setCheckable(true);
        action->setShortcut(fixedShortcuts[i]);
        action->setToolTip(QStringLiteral("Фиксированный ортогональный вид %1. Повторный выбор возвращает свободную камеру.")
                               .arg(QString::fromUtf8(kFixedViewDescriptions[i])));
        fixedViewActions_.push_back(action);
        addGuarded(action);
        connect(action, &QAction::triggered, this, [this, i](bool) { applyFixedView(i); });
    }

    frameAllAction_ = makeAction(QStringLiteral("Показать всё"), QString(), QKeySequence(Qt::Key_Home));
    frameAllAction_->setToolTip(QStringLiteral("Вписать всю модель в окно вида (Home)"));
    frameAllAction_->setStatusTip(QStringLiteral("Показать модель целиком"));
    addGuarded(frameAllAction_);

    focusSelectionAction_ = makeAction(QStringLiteral("Фокус на выделении"), QString(), QKeySequence(Qt::Key_F));
    focusSelectionAction_->setToolTip(QStringLiteral("Приблизить камеру к выделенным деталям (F)"));
    focusSelectionAction_->setStatusTip(QStringLiteral("Сфокусировать камеру на выделении"));
    addGuarded(focusSelectionAction_);

    resetCameraAction_ = makeAction(QStringLiteral("Сбросить камеру"));
    resetCameraAction_->setObjectName(QStringLiteral("rmeResetCameraAction"));
    resetCameraAction_->setToolTip(QStringLiteral("Вернуть стандартный ракурс 3/4 и вписать модель в окно"));
    resetCameraAction_->setStatusTip(QStringLiteral("Сбросить положение камеры"));
    addGuarded(resetCameraAction_);

    resetFovAction_ = makeAction(QStringLiteral("Сбросить FOV (45°)"));
    resetFovAction_->setObjectName(QStringLiteral("rmeResetFovAction"));
    resetFovAction_->setToolTip(QStringLiteral("Восстановить стандартный вертикальный угол обзора 45°"));
    resetFovAction_->setStatusTip(QStringLiteral("Сбросить угол обзора камеры"));
    addGuarded(resetFovAction_);

    // --- View: display toggles (ViewportOptions) ---------------------------
    struct ShowDef {
        const char* label;
        const char* tooltip;
        bool renderer::ViewportOptions::* member;
    };
    const ShowDef showDefs[] = {
        {"Сетка", "Показывать сетку в окне вида", &renderer::ViewportOptions::showGrid},
        {"Нормали", "Показывать нормали вершин", &renderer::ViewportOptions::showNormals},
        {"Коллизии", "Показывать объёмы коллизий", &renderer::ViewportOptions::showCollisions},
        {"Объём выделения (Selection Volume)", "Показывать selection volume юнита",
         &renderer::ViewportOptions::showSelectionVolume},
        {"Bounding volumes", "Показывать S3O bounding sphere/box и ручные границы",
         &renderer::ViewportOptions::showBoundingVolumes},
        {"Пустые маркеры", "Показывать пустые маркеры (empty markers)",
         &renderer::ViewportOptions::showEmptyMarkers},
        {"Каркас поверх модели (Wireframe Overlay)", "Показывать каркас поверх затенённой модели",
         &renderer::ViewportOptions::showWireframeOverlay},
    };
    for (const ShowDef& def : showDefs) {
        QAction* action = makeAction(QString::fromUtf8(def.label));
        action->setCheckable(true);
        action->setToolTip(QString::fromUtf8(def.tooltip));
        auto member = def.member;
        showOptionActions_.push_back(action);
        showOptionGetters_.push_back([this, member]() { return viewport_->viewportOptions().*member; });
        connect(action, &QAction::toggled, this, [this, member](bool enabled) {
            renderer::ViewportOptions options = viewport_->viewportOptions();
            options.*member = enabled;
            viewport_->setViewportOptions(options);
            viewport_->setDarkTheme(darkTheme_);
            viewport_->update();
        });
    }

    // --- View: selection mode (Visible Only / X-Ray) -----------------------
    selectionModeGroup_ = new QActionGroup(this);
    selectionModeGroup_->setExclusive(false);
    for (int i = 0; i < 2; ++i) {
        QAction* action = makeAction(QString::fromLatin1(kSelectionModeNames[i]));
        action->setObjectName(i == 0 ? QStringLiteral("rmeSelectionVisibleOnly")
                                      : QStringLiteral("rmeSelectionXRay"));
        action->setCheckable(true);
        action->setData(i);
        action->setToolTip(i == 0
                               ? QStringLiteral("Visible Only: выделение только видимой геометрии (учитывает перекрытие)")
                               : QStringLiteral("X-Ray: выделение объектов сквозь другие объекты"));
        selectionModeGroup_->addAction(action);
        if (i == 0) visibleOnlyAction_ = action;
        else xraySelectionAction_ = action;
        connect(action, &QAction::triggered, this, [this, i](bool) {
            renderer::ViewportOptions options = viewport_->viewportOptions();
            options.xraySelection = (i == 1);
            viewport_->setViewportOptions(options);
            viewport_->setDarkTheme(darkTheme_);
            viewport_->update();
            syncSelectionModeUi();
            statusBar()->showMessage(QStringLiteral("Selection Mode: %1").arg(QString::fromLatin1(kSelectionModeNames[i])),
                                     2500);
        });
    }

    // --- View: rotation modes for multi-selection --------------------------
    rotationModeGroup_ = new QActionGroup(this);
    rotationModeGroup_->setExclusive(false);
    for (int i = 0; i < 4; ++i) {
        QAction* action = makeAction(QString::fromLatin1(kRotationModeNames[i]));
        action->setObjectName(QStringLiteral("rmeRotationMode%1").arg(i));
        action->setCheckable(true);
        action->setData(i);
        action->setToolTip(QStringLiteral("Режим вращения: %1").arg(QString::fromLatin1(kRotationModeNames[i])));
        rotationModeGroup_->addAction(action);
        rotationModeActions_.push_back(action);
        connect(action, &QAction::triggered, this, [this, i](bool) {
            viewport_->setRotationMode(static_cast<RotationMode>(i));
            viewport_->update();
            syncRotationModeUi();
            statusBar()->showMessage(QStringLiteral("Rotation Mode: %1").arg(QString::fromLatin1(kRotationModeNames[i])),
                                     2500);
        });
    }

    // --- View: pivot display modes -----------------------------------------
    pivotDisplayGroup_ = new QActionGroup(this);
    pivotDisplayGroup_->setExclusive(false);
    for (int i = 0; i < 3; ++i) {
        QAction* action = makeAction(QString::fromLatin1(kPivotDisplayNames[i]));
        static const char* const objectNames[3] = {"rmePivotDisplaySelected", "rmePivotDisplayAll",
                                                   "rmePivotDisplayHidden"};
        action->setObjectName(QString::fromLatin1(objectNames[i]));
        action->setCheckable(true);
        action->setData(i);
        action->setToolTip(QStringLiteral("Отображение Pivot Points: %1").arg(QString::fromLatin1(kPivotDisplayNames[i])));
        pivotDisplayGroup_->addAction(action);
        pivotDisplayActions_.push_back(action);
        connect(action, &QAction::triggered, this, [this, i](bool) {
            renderer::ViewportOptions options = viewport_->viewportOptions();
            options.pivotDisplayMode = static_cast<renderer::PivotDisplayMode>(i);
            viewport_->setViewportOptions(options);
            viewport_->setDarkTheme(darkTheme_);
            viewport_->update();
            syncPivotDisplayUi();
            statusBar()->showMessage(QStringLiteral("Pivot display: %1").arg(QString::fromLatin1(kPivotDisplayNames[i])),
                                     2500);
        });
    }

    // --- Pivot tools / operations ------------------------------------------
    auto makePivotAction = [this, &makeAction](const QString& text, const QString& objectName, const QString& tooltip,
                                               std::function<void()> handler) {
        QAction* action = makeAction(text);
        action->setObjectName(objectName);
        action->setToolTip(tooltip);
        action->setStatusTip(tooltip);
        connect(action, &QAction::triggered, this, [handler = std::move(handler)]() {
            if (handler) handler();
        });
        return action;
    };
    pivotGeometryCenterAction_ = makePivotAction(
        QStringLiteral("Set Pivot to Geometry Center"), QStringLiteral("rmePivotGeometryCenter"),
        QStringLiteral("Перенести Pivot выбранных частей в центр их геометрии (каждый объект — по своей геометрии)"),
        [this]() { context_->applyPivotPresetToSelection(PivotPreset::GeometryCenter); });
    pivotBoundsCenterAction_ = makePivotAction(
        QStringLiteral("Set Pivot to Bounding Box Center"), QStringLiteral("rmePivotBoundsCenter"),
        QStringLiteral("Перенести Pivot выбранных частей в центр их Bounding Box"),
        [this]() { context_->applyPivotPresetToSelection(PivotPreset::BoundsCenter); });
    pivotWorldOriginAction_ = makePivotAction(
        QStringLiteral("Set Pivot to World Origin"), QStringLiteral("rmePivotWorldOrigin"),
        QStringLiteral("Перенести Pivot выбранных частей в начало мировых координат"),
        [this]() { context_->applyPivotPresetToSelection(PivotPreset::WorldOrigin); });
    pivotSelectedVertexAction_ = makePivotAction(
        QStringLiteral("Set Pivot to Selected Vertex"), QStringLiteral("rmePivotSelectedVertex"),
        QStringLiteral("Перенести Pivot в выбранную вершину (Ctrl+Click по вершине в Edit Pivot)"),
        [this]() { context_->setPivotToSelectedVertex(); });
    pivotParentOriginAction_ = makePivotAction(
        QStringLiteral("Set Pivot to Parent Origin"), QStringLiteral("rmePivotParentOrigin"),
        QStringLiteral("Перенести Pivot выбранных частей в начало их родителя"),
        [this]() { context_->applyPivotPresetToSelection(PivotPreset::ParentOrigin); });
    resetPivotAction_ = makePivotAction(
        QStringLiteral("Reset Pivot"), QStringLiteral("rmeResetPivot"),
        QStringLiteral("Сбросить Pivot выбранных частей в исходную точку"),
        [this]() { context_->resetPivotSelection(); });
    copyPivotAction_ = makePivotAction(
        QStringLiteral("Copy Pivot"), QStringLiteral("rmeCopyPivot"),
        QStringLiteral("Скопировать мировой Pivot активной части"),
        [this]() { context_->copyPivotFromActive(); updateActions(); });
    pastePivotAction_ = makePivotAction(
        QStringLiteral("Paste Pivot"), QStringLiteral("rmePastePivot"),
        QStringLiteral("Вставить скопированный Pivot в выбранные части"),
        [this]() { context_->pastePivotToSelection(); });

    // --- View: renderer diagnostic stages --------------------------------
    struct DiagnosticDef {
        const char* label;
        renderer::RenderDiagnosticStage stage;
    };
    const DiagnosticDef diagnosticDefs[] = {
        {"Выкл", renderer::RenderDiagnosticStage::Off},
        {"1. Цветной фон", renderer::RenderDiagnosticStage::Background},
        {"2. Тестовый треугольник", renderer::RenderDiagnosticStage::TestTriangle},
        {"3. Тестовый куб", renderer::RenderDiagnosticStage::TestCube},
        {"4. Координатная сетка", renderer::RenderDiagnosticStage::Grid},
        {"5. Оси XYZ", renderer::RenderDiagnosticStage::Axes},
        {"6. Импортированная геометрия", renderer::RenderDiagnosticStage::Geometry},
        {"7. Текстуры", renderer::RenderDiagnosticStage::Textures},
        {"8. Коллизии и Gizmos", renderer::RenderDiagnosticStage::CollisionsAndGizmos},
    };
    diagnosticGroup_ = new QActionGroup(this);
    diagnosticGroup_->setExclusive(true);
    for (const DiagnosticDef& def : diagnosticDefs) {
        QAction* action = makeAction(QString::fromUtf8(def.label));
        action->setCheckable(true);
        action->setData(static_cast<int>(def.stage));
        action->setToolTip(QStringLiteral("Этап диагностики рендерера: %1").arg(QString::fromUtf8(def.label)));
        action->setStatusTip(QStringLiteral("Переключить этап диагностики OpenGL-рендерера"));
        action->setObjectName(QStringLiteral("rmeDiagStage%1").arg(static_cast<int>(def.stage)));
        diagnosticGroup_->addAction(action);
        diagnosticActions_.push_back(action);
    }
    connect(diagnosticGroup_, &QActionGroup::triggered, this, [this](QAction* action) {
        if (!action) return;
        renderer::ViewportOptions options = viewport_->viewportOptions();
        options.diagnosticStage = static_cast<renderer::RenderDiagnosticStage>(action->data().toInt());
        viewport_->setViewportOptions(options);
        viewport_->setDarkTheme(darkTheme_);
        viewport_->update();
        if (logPanel_) {
            logPanel_->addInfo(QStringLiteral("Диагностика рендерера: %1").arg(action->text()));
        }
        statusBar()->showMessage(QStringLiteral("Диагностика рендерера: %1").arg(action->text()), 3000);
    });

    // --- View: theme --------------------------------------------------------
    themeGroup_ = new QActionGroup(this);
    themeGroup_->setExclusive(true);
    darkThemeAction_ = makeAction(QStringLiteral("Тёмная тема"));
    darkThemeAction_->setCheckable(true);
    darkThemeAction_->setData(true);
    darkThemeAction_->setToolTip(QStringLiteral("Тёмное оформление интерфейса"));
    themeGroup_->addAction(darkThemeAction_);

    lightThemeAction_ = makeAction(QStringLiteral("Светлая тема"));
    lightThemeAction_->setCheckable(true);
    lightThemeAction_->setData(false);
    lightThemeAction_->setToolTip(QStringLiteral("Светлое оформление интерфейса"));
    themeGroup_->addAction(lightThemeAction_);
    connect(themeGroup_, &QActionGroup::triggered, this, [this](QAction* action) {
        if (action) setDarkTheme(action->data().toBool());
    });

    themeToggleAction_ = makeAction(QStringLiteral("Переключить тему"), QStringLiteral("Dark"));
    themeToggleAction_->setToolTip(QStringLiteral("Переключить тему оформления (тёмная / светлая)"));
    themeToggleAction_->setStatusTip(QStringLiteral("Переключить тёмную и светлую тему"));

    resetLayoutAction_ = makeAction(QStringLiteral("Сбросить расположение"));
    resetLayoutAction_->setToolTip(QStringLiteral("Вернуть панели к расположению по умолчанию"));
    resetLayoutAction_->setStatusTip(QStringLiteral("Сбросить расположение панелей"));
}

void MainWindow::createMenus() {
    // --- File ---------------------------------------------------------------
    QMenu* fileMenu = menuBar()->addMenu(QStringLiteral("Файл"));
    fileMenu->addAction(newProjectAction_);
    fileMenu->addAction(openProjectAction_);
    fileMenu->addAction(importModelAction_);
    fileMenu->addSeparator();
    fileMenu->addAction(saveProjectAction_);
    fileMenu->addAction(saveProjectAsAction_);
    fileMenu->addSeparator();
    fileMenu->addAction(exportS3OAction_);
    fileMenu->addAction(exportPackageAction_);
    fileMenu->addSeparator();
    recentMenu_ = fileMenu->addMenu(QStringLiteral("Недавние проекты"));
    recentMenu_->setObjectName(QStringLiteral("rmeRecentMenu"));
    connect(recentMenu_, &QMenu::aboutToShow, this, &MainWindow::rebuildRecentMenu);
    rebuildRecentMenu();
    fileMenu->addSeparator();
    fileMenu->addAction(exitAction_);

    // --- Edit ---------------------------------------------------------------
    QMenu* editMenu = menuBar()->addMenu(QStringLiteral("Правка"));
    editMenu->addAction(undoAction_);
    editMenu->addAction(redoAction_);
    editMenu->addSeparator();
    editMenu->addAction(duplicateAction_);
    editMenu->addAction(deleteAction_);
    editMenu->addSeparator();
    editMenu->addAction(selectAllAction_);
    editMenu->addAction(deselectAction_);
    editMenu->addSeparator();
    editMenu->addAction(settingsAction_);

    // --- Add -----------------------------------------------------------------
    addMenu_ = menuBar()->addMenu(QStringLiteral("Add"));
    addMenu_->setObjectName(QStringLiteral("rmeAddMenu"));
    for (QAction* action : addPrimitiveActions_) addMenu_->addAction(action);
    addMenu_->addSeparator();
    addMenu_->addAction(addHelperOptionAction_);

    // --- Pivot --------------------------------------------------------------
    QMenu* pivotMenu = menuBar()->addMenu(QStringLiteral("Pivot"));
    pivotMenu->setObjectName(QStringLiteral("rmePivotMenu"));
    pivotMenu->addAction(pivotGeometryCenterAction_);
    pivotMenu->addAction(pivotBoundsCenterAction_);
    pivotMenu->addAction(pivotWorldOriginAction_);
    pivotMenu->addAction(pivotParentOriginAction_);
    pivotMenu->addAction(pivotSelectedVertexAction_);
    pivotMenu->addSeparator();
    pivotMenu->addAction(resetPivotAction_);
    pivotMenu->addSeparator();
    pivotMenu->addAction(copyPivotAction_);
    pivotMenu->addAction(pastePivotAction_);
    pivotMenu->addSeparator();
    pivotMenu->addAction(toolActions_[static_cast<int>(EditorTool::EditPivot)]);

    // --- Model --------------------------------------------------------------
    QMenu* modelMenu = menuBar()->addMenu(QStringLiteral("Модель"));
    modelMenu->addAction(validateAction_);
    modelMenu->addSeparator();
    modelMenu->addAction(generateCollisionsAction_);
    modelMenu->addAction(autoFitAction_);
    modelMenu->addSeparator();
    modelMenu->addAction(centerToOriginAction_);
    modelMenu->addAction(placeOnGroundAction_);
    modelMenu->addAction(recalculateBoundsAction_);
    modelMenu->addSeparator();
    modelMenu->addAction(optimizeAction_);
    modelMenu->addAction(createLodAction_);

    // --- View ---------------------------------------------------------------
    viewMenu_ = menuBar()->addMenu(QStringLiteral("Вид"));
    viewMenu_->setObjectName(QStringLiteral("rmeViewMenu"));

    QMenu* renderMenu = viewMenu_->addMenu(QStringLiteral("Режим отображения"));
    for (QAction* action : renderModeActions_) renderMenu->addAction(action);

    QMenu* gizmoMenu = viewMenu_->addMenu(QStringLiteral("Инструменты"));
    for (int i = 0; i < static_cast<int>(toolActions_.size()); ++i) {
        if (static_cast<EditorTool>(i) == EditorTool::BoxSelect) continue; // merged into Select
        gizmoMenu->addAction(toolActions_[static_cast<size_t>(i)]);
    }
    gizmoMenu->addSeparator();
    gizmoMenu->addAction(gizmoLocalAction_);

    QMenu* selectionModeMenu = viewMenu_->addMenu(QStringLiteral("Selection Mode"));
    selectionModeMenu->setObjectName(QStringLiteral("rmeSelectionModeMenu"));
    selectionModeMenu->addAction(visibleOnlyAction_);
    selectionModeMenu->addAction(xraySelectionAction_);

    QMenu* rotationModeMenu = viewMenu_->addMenu(QStringLiteral("Rotation Mode"));
    rotationModeMenu->setObjectName(QStringLiteral("rmeRotationModeMenu"));
    for (QAction* action : rotationModeActions_) rotationModeMenu->addAction(action);

    QMenu* pivotDisplayMenu = viewMenu_->addMenu(QStringLiteral("Pivot Display"));
    pivotDisplayMenu->setObjectName(QStringLiteral("rmePivotDisplayMenu"));
    for (QAction* action : pivotDisplayActions_) pivotDisplayMenu->addAction(action);

    viewMenu_->addAction(gridSnapAction_);
    viewMenu_->addAction(vertexSnapAction_);
    QMenu* gridStepMenu = viewMenu_->addMenu(QStringLiteral("Шаг сетки"));
    for (QAction* action : gridStepActions_) gridStepMenu->addAction(action);

    viewMenu_->addAction(projectionAction_);
    viewMenu_->addSeparator();

    QMenu* fixedViewMenu = viewMenu_->addMenu(QStringLiteral("Ортогональные виды (NumPad)"));
    fixedViewMenu->setObjectName(QStringLiteral("rmeFixedViewMenu"));
    for (QAction* action : fixedViewActions_) fixedViewMenu->addAction(action);
    viewMenu_->addSeparator();

    QMenu* presetMenu = viewMenu_->addMenu(QStringLiteral("Ракурс"));
    for (QAction* action : viewPresetActions_) presetMenu->addAction(action);
    presetMenu->addSeparator();
    presetMenu->addAction(frameAllAction_);
    presetMenu->addAction(focusSelectionAction_);
    presetMenu->addSeparator();
    presetMenu->addAction(resetCameraAction_);
    presetMenu->addAction(resetFovAction_);

    QMenu* showMenu = viewMenu_->addMenu(QStringLiteral("Показывать"));
    for (QAction* action : showOptionActions_) showMenu->addAction(action);

    QMenu* diagnosticMenu = viewMenu_->addMenu(QStringLiteral("Диагностика рендерера"));
    diagnosticMenu->setObjectName(QStringLiteral("rmeDiagnosticMenu"));
    for (QAction* action : diagnosticActions_) diagnosticMenu->addAction(action);

    QMenu* themeMenu = viewMenu_->addMenu(QStringLiteral("Тема"));
    themeMenu->addAction(darkThemeAction_);
    themeMenu->addAction(lightThemeAction_);
    viewMenu_->addSeparator();

    QMenu* panelsMenu = viewMenu_->addMenu(QStringLiteral("Панели"));
    panelsMenu->setObjectName(QStringLiteral("rmePanelsMenu"));
    const QList<QDockWidget*> docks = {sceneDock_,     inspectorDock_, collisionDock_,
                                       textureDock_,   logDock_,       statisticsDock_,
                                       animationDock_, timelineDock_,  scriptsDock_,
                                       visualEditorDock_};
    for (QDockWidget* dock : docks) {
        if (!dock) continue;
        QAction* toggle = dock->toggleViewAction();
        toggle->setText(dock->windowTitle());
        panelsMenu->addAction(toggle);
    }
    panelsMenu->addSeparator();
    panelsMenu->addAction(resetLayoutAction_);
    viewMenu_->addAction(resetLayoutAction_);

    connect(viewMenu_, &QMenu::aboutToShow, this, &MainWindow::syncViewActionsFromViewport);
}

void MainWindow::createToolBar() {
    toolBar_ = addToolBar(QStringLiteral("Основная панель"));
    toolBar_->setObjectName(QStringLiteral("rmeMainToolBar"));
    toolBar_->setMovable(true);
    toolBar_->setFloatable(false);
    toolBar_->setAllowedAreas(Qt::TopToolBarArea | Qt::BottomToolBarArea);
    toolBar_->setIconSize(QSize(20, 20));
    toolBar_->setToolButtonStyle(Qt::ToolButtonIconOnly);

    toolBar_->addAction(newProjectAction_);
    toolBar_->addAction(openProjectAction_);
    toolBar_->addAction(saveProjectAction_);
    toolBar_->addSeparator();
    toolBar_->addAction(importModelAction_);
    toolBar_->addAction(exportS3OAction_);
    toolBar_->addAction(exportPackageAction_);
    toolBar_->addSeparator();
    toolBar_->addAction(undoAction_);
    toolBar_->addAction(redoAction_);
    toolBar_->addSeparator();
    if (addMenu_) {
        auto* addButton = new QToolButton(toolBar_);
        addButton->setObjectName(QStringLiteral("rmeAddToolButton"));
        addButton->setText(QStringLiteral("Add"));
        addButton->setToolTip(QStringLiteral("Добавить геометрический примитив (Add)"));
        addButton->setToolButtonStyle(Qt::ToolButtonTextOnly);
        addButton->setPopupMode(QToolButton::InstantPopup);
        addButton->setFocusPolicy(Qt::NoFocus);
        auto* addToolMenu = new QMenu(addButton);
        addToolMenu->setObjectName(QStringLiteral("rmeAddToolMenu"));
        for (QAction* action : addPrimitiveActions_) addToolMenu->addAction(action);
        addToolMenu->addSeparator();
        addToolMenu->addAction(addHelperOptionAction_);
        addButton->setMenu(addToolMenu);
        toolBar_->addWidget(addButton);
        toolBar_->addSeparator();
    }
    for (int i = 0; i < static_cast<int>(toolActions_.size()); ++i) {
        if (static_cast<EditorTool>(i) == EditorTool::BoxSelect) continue; // unified into Select
        toolBar_->addAction(toolActions_[static_cast<size_t>(i)]);
    }

    auto* pivotToolsButton = new QToolButton(toolBar_);
    pivotToolsButton->setObjectName(QStringLiteral("rmePivotToolsButton"));
    pivotToolsButton->setFocusPolicy(Qt::NoFocus);
    pivotToolsButton->setPopupMode(QToolButton::InstantPopup);
    pivotToolsButton->setText(QStringLiteral("Pivot Tools"));
    pivotToolsButton->setToolTip(QStringLiteral("Операции с Pivot Point выбранных объектов"));
    auto* pivotToolsMenu = new QMenu(pivotToolsButton);
    pivotToolsMenu->setObjectName(QStringLiteral("rmePivotToolsMenu"));
    pivotToolsMenu->addAction(pivotGeometryCenterAction_);
    pivotToolsMenu->addAction(pivotBoundsCenterAction_);
    pivotToolsMenu->addAction(pivotWorldOriginAction_);
    pivotToolsMenu->addAction(pivotParentOriginAction_);
    pivotToolsMenu->addAction(pivotSelectedVertexAction_);
    pivotToolsMenu->addSeparator();
    pivotToolsMenu->addAction(resetPivotAction_);
    pivotToolsMenu->addSeparator();
    pivotToolsMenu->addAction(copyPivotAction_);
    pivotToolsMenu->addAction(pastePivotAction_);
    pivotToolsButton->setMenu(pivotToolsMenu);
    toolBar_->addWidget(pivotToolsButton);

    addToolBarBreak(Qt::TopToolBarArea);
    auto* optionsBar = addToolBar(QStringLiteral("Параметры инструментов"));
    optionsBar->setObjectName(QStringLiteral("rmeOptionsToolBar"));
    optionsBar->setMovable(true);
    optionsBar->setFloatable(false);
    optionsBar->setAllowedAreas(Qt::TopToolBarArea | Qt::BottomToolBarArea);
    optionsBar->setIconSize(QSize(20, 20));
    optionsBar->setToolButtonStyle(Qt::ToolButtonTextOnly);

    optionsBar->addAction(gizmoLocalAction_);
    optionsBar->addAction(gridSnapAction_);
    optionsBar->addAction(vertexSnapAction_);
    optionsBar->addSeparator();

    rotationModeCombo_ = new QComboBox(optionsBar);
    rotationModeCombo_->setObjectName(QStringLiteral("rmeRotationModeCombo"));
    rotationModeCombo_->setFocusPolicy(Qt::NoFocus);
    rotationModeCombo_->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    rotationModeCombo_->setToolTip(QStringLiteral("Режим вращения нескольких объектов (Rotation Mode)"));
    for (int i = 0; i < 4; ++i) rotationModeCombo_->addItem(QString::fromLatin1(kRotationModeNames[i]), i);
    optionsBar->addWidget(rotationModeCombo_);

    selectionModeCombo_ = new QComboBox(optionsBar);
    selectionModeCombo_->setObjectName(QStringLiteral("rmeSelectionModeCombo"));
    selectionModeCombo_->setFocusPolicy(Qt::NoFocus);
    selectionModeCombo_->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    selectionModeCombo_->setToolTip(QStringLiteral("Режим выделения рамкой (Visible Only / X-Ray)"));
    for (int i = 0; i < 2; ++i) selectionModeCombo_->addItem(QString::fromLatin1(kSelectionModeNames[i]), i);
    optionsBar->addWidget(selectionModeCombo_);

    optionsBar->addSeparator();
    renderModeCombo_ = new QComboBox(optionsBar);
    renderModeCombo_->setObjectName(QStringLiteral("rmeRenderModeCombo"));
    renderModeCombo_->setFocusPolicy(Qt::NoFocus);
    renderModeCombo_->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    renderModeCombo_->setToolTip(QStringLiteral("Режим отображения (Render Mode)"));
    for (int i = 0; i < kRenderModeCount; ++i) {
        renderModeCombo_->addItem(QString::fromUtf8(kRenderModeNames[i]), i);
    }
    optionsBar->addWidget(renderModeCombo_);

    optionsBar->addAction(projectionAction_);

    viewPresetCombo_ = new QComboBox(optionsBar);
    viewPresetCombo_->setObjectName(QStringLiteral("rmeViewPresetCombo"));
    viewPresetCombo_->setFocusPolicy(Qt::NoFocus);
    viewPresetCombo_->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    viewPresetCombo_->setToolTip(QStringLiteral("Фиксированный ортогональный вид (повторный выбор — свободная камера)"));
    viewPresetCombo_->addItem(QStringLiteral("Ракурс"), -1);
    for (int i = 0; i < kFixedViewCount; ++i) {
        viewPresetCombo_->addItem(fixedViewComboLabel(kFixedViews[i]), i);
    }
    viewPresetCombo_->setCurrentIndex(0);
    optionsBar->addWidget(viewPresetCombo_);
    optionsBar->addSeparator();
    optionsBar->addAction(themeToggleAction_);
}

void MainWindow::createStatusBar() {
    statusBar()->setSizeGripEnabled(true);
    selectionLabel_ = new QLabel(this);
    selectionLabel_->setObjectName(QStringLiteral("rmeStatusSelection"));
    selectionLabel_->setToolTip(QStringLiteral("Количество выделенных деталей"));
    gizmoLabel_ = new QLabel(this);
    gizmoLabel_->setObjectName(QStringLiteral("rmeStatusGizmo"));
    gizmoLabel_->setToolTip(QStringLiteral("Активный инструмент редактора"));
    renderLabel_ = new QLabel(this);
    renderLabel_->setObjectName(QStringLiteral("rmeStatusRender"));
    renderLabel_->setToolTip(QStringLiteral("Текущий режим отображения"));
    moveSnapLabel_ = new QLabel(this);
    moveSnapLabel_->setObjectName(QStringLiteral("rmeStatusMoveSnap"));
    moveSnapLabel_->setToolTip(QStringLiteral("Активный шаг перемещения: Ctrl — стандартный, Shift — точный"));
    statusBar()->addPermanentWidget(selectionLabel_);
    statusBar()->addPermanentWidget(gizmoLabel_);
    statusBar()->addPermanentWidget(moveSnapLabel_);
    statusBar()->addPermanentWidget(renderLabel_);
    updateStatusLabels();
}

void MainWindow::wireSignals() {
    // --- File ---
    connect(newProjectAction_, &QAction::triggered, this, &MainWindow::newProject);
    connect(openProjectAction_, &QAction::triggered, this, &MainWindow::openProjectDialog);
    connect(importModelAction_, &QAction::triggered, this, &MainWindow::importModel);
    connect(saveProjectAction_, &QAction::triggered, this, &MainWindow::saveProject);
    connect(saveProjectAsAction_, &QAction::triggered, this, &MainWindow::saveProjectAs);
    connect(exportS3OAction_, &QAction::triggered, this, &MainWindow::exportS3O);
    connect(exportPackageAction_, &QAction::triggered, this, &MainWindow::exportPackage);
    connect(exitAction_, &QAction::triggered, this, [this]() { close(); });

    // --- Edit ---
    connect(undoAction_, &QAction::triggered, this, &MainWindow::undoAction);
    connect(redoAction_, &QAction::triggered, this, &MainWindow::redoAction);
    connect(duplicateAction_, &QAction::triggered, this, &MainWindow::duplicateSelection);
    connect(deleteAction_, &QAction::triggered, this, &MainWindow::deleteSelection);
    connect(selectAllAction_, &QAction::triggered, this, &MainWindow::selectAllPieces);
    connect(deselectAction_, &QAction::triggered, this, &MainWindow::deselectAll);
    connect(escapeAction_, &QAction::triggered, this, &MainWindow::escapePressed);
    connect(settingsAction_, &QAction::triggered, this, &MainWindow::openSettingsDialog);

    // --- Model ---
    connect(validateAction_, &QAction::triggered, this, &MainWindow::validateModelAction);
    connect(generateCollisionsAction_, &QAction::triggered, this, &MainWindow::generateCollisions);
    connect(autoFitAction_, &QAction::triggered, this, &MainWindow::autoFitS3O);
    connect(centerToOriginAction_, &QAction::triggered, this, &MainWindow::centerModelToOrigin);
    connect(placeOnGroundAction_, &QAction::triggered, this, &MainWindow::placeModelOnGround);
    connect(recalculateBoundsAction_, &QAction::triggered, this, &MainWindow::recalculateModelBoundingBox);
    connect(optimizeAction_, &QAction::triggered, this, &MainWindow::optimizeModelAction);
    connect(createLodAction_, &QAction::triggered, this, &MainWindow::createSimplifiedLod);

    // --- View ---
    connect(themeToggleAction_, &QAction::triggered, this, [this]() { setDarkTheme(!darkTheme_); });
    connect(resetLayoutAction_, &QAction::triggered, this, &MainWindow::resetLayout);
    connect(gizmoLocalAction_, &QAction::toggled, this, [this](bool local) {
        viewport_->setGizmoLocal(local);
        viewport_->update();
        statusBar()->showMessage(local ? QStringLiteral("Gizmo: локальные оси") : QStringLiteral("Gizmo: глобальные оси"),
                                 2500);
    });
    connect(gridSnapAction_, &QAction::toggled, this, [this](bool enabled) {
        renderer::ViewportOptions options = viewport_->viewportOptions();
        options.gridSnap = enabled;
        viewport_->setViewportOptions(options);
        viewport_->setDarkTheme(darkTheme_);
        viewport_->update();
        statusBar()->showMessage(enabled ? QStringLiteral("Привязка к сетке включена")
                                         : QStringLiteral("Привязка к сетке выключена"),
                                 2500);
    });
    connect(vertexSnapAction_, &QAction::toggled, this, [this](bool enabled) {
        renderer::ViewportOptions options = viewport_->viewportOptions();
        options.vertexSnap = enabled;
        viewport_->setViewportOptions(options);
        viewport_->setDarkTheme(darkTheme_);
        viewport_->update();
        statusBar()->showMessage(enabled ? QStringLiteral("Привязка к вершинам включена")
                                         : QStringLiteral("Привязка к вершинам выключена"),
                                 2500);
    });
    connect(projectionAction_, &QAction::toggled, this, [this](bool orthographic) {
        viewport_->setProjectionOrthographic(orthographic);
        viewport_->update();
        projectionAction_->setIconText(orthographic ? QStringLiteral("Ortho") : QStringLiteral("Persp"));
        projectionAction_->setToolTip(orthographic
                                          ? QStringLiteral("Проекция: ортогональная. Переключить на перспективную.")
                                          : QStringLiteral("Проекция: перспективная. Переключить на ортогональную."));
        updateStatusLabels();
        statusBar()->showMessage(orthographic ? QStringLiteral("Проекция: ортогональная")
                                              : QStringLiteral("Проекция: перспективная"),
                                 2500);
    });
    connect(frameAllAction_, &QAction::triggered, this, [this]() {
        viewport_->frameAll();
        statusBar()->showMessage(QStringLiteral("Показана вся модель"), 2000);
    });
    connect(focusSelectionAction_, &QAction::triggered, this, [this]() {
        if (context_->selection().empty()) {
            context_->setStatusMessage(QStringLiteral("Нет выделенных деталей для фокуса"), 2500);
            return;
        }
        viewport_->focusOnSelection();
        statusBar()->showMessage(QStringLiteral("Камера сфокусирована на выделении"), 2000);
    });
    connect(resetCameraAction_, &QAction::triggered, this, [this]() {
        if (!viewport_) return;
        viewport_->resetCamera();
        syncViewActionsFromViewport();
        updateStatusLabels();
        statusBar()->showMessage(QStringLiteral("Камера сброшена"), 2000);
    });
    connect(resetFovAction_, &QAction::triggered, this, [this]() {
        if (!viewport_) return;
        viewport_->resetFov();
        EditorSettingsData settings = loadEditorSettings();
        settings.cameraFovDegrees = kDefaultCameraFovDegrees;
        saveEditorSettings(settings);
        updateStatusLabels();
        statusBar()->showMessage(QStringLiteral("FOV сброшен: 45°"), 2000);
    });

    if (rotationModeCombo_) {
        connect(rotationModeCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int index) {
            if (index < 0 || index >= 4) return;
            if (static_cast<int>(viewport_->rotationMode()) == index) {
                syncRotationModeUi();
                return;
            }
            viewport_->setRotationMode(static_cast<RotationMode>(index));
            viewport_->update();
            syncRotationModeUi();
            statusBar()->showMessage(QStringLiteral("Rotation Mode: %1").arg(QString::fromLatin1(kRotationModeNames[index])),
                                     2500);
        });
    }
    if (selectionModeCombo_) {
        connect(selectionModeCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int index) {
            if (index < 0 || index > 1) return;
            renderer::ViewportOptions options = viewport_->viewportOptions();
            const bool xray = index == 1;
            if (options.xraySelection == xray) {
                syncSelectionModeUi();
                return;
            }
            options.xraySelection = xray;
            viewport_->setViewportOptions(options);
            viewport_->setDarkTheme(darkTheme_);
            viewport_->update();
            syncSelectionModeUi();
            statusBar()->showMessage(QStringLiteral("Selection Mode: %1").arg(QString::fromLatin1(kSelectionModeNames[index])),
                                     2500);
        });
    }

    if (renderModeCombo_) {
        connect(renderModeCombo_, QOverload<int>::of(&QComboBox::activated), this, [this](int index) {
            if (index < 0) return;
            const QVariant data = renderModeCombo_->itemData(index);
            if (data.isValid()) applyRenderMode(data.toInt());
        });
    }
    if (viewPresetCombo_) {
        connect(viewPresetCombo_, QOverload<int>::of(&QComboBox::activated), this, [this](int index) {
            if (index < 0) return;
            const QVariant data = viewPresetCombo_->itemData(index);
            if (!data.isValid()) {
                syncViewActionsFromViewport();
                return;
            }
            const int fixedView = data.toInt();
            if (fixedView >= 0 && fixedView < kFixedViewCount) applyFixedView(fixedView);
        });
    }

    // --- Editor context ---
    connect(context_, &EditorContext::modelChanged, this, &MainWindow::onModelChanged);
    connect(context_, &EditorContext::selectionChanged, this, &MainWindow::onSelectionChanged);
    connect(context_, &EditorContext::toolChanged, this, &MainWindow::onToolChanged);
    connect(context_, &EditorContext::selectedVertexChanged, this, [this]() { updateActions(); });
    connect(context_, &EditorContext::pivotPreviewChanged, this, [this]() { updateActions(); });
    connect(context_, &EditorContext::moveSnapChanged, this, &MainWindow::onMoveSnapChanged);
    connect(context_, &EditorContext::settingsChanged, this, [this]() { updateStatusLabels(); });
    connect(context_, &EditorContext::statusMessage, this, &MainWindow::onStatusMessage);
    connect(viewport_, &renderer::ViewportWidget::cameraChanged, this, [this]() { syncViewActionsFromViewport(); });
    connect(viewport_, &renderer::ViewportWidget::renderModeChanged, this, [this](renderer::RenderMode mode) {
        const int modeIndex = static_cast<int>(mode);
        for (int i = 0; i < static_cast<int>(renderModeActions_.size()); ++i) {
            QSignalBlocker blocker(renderModeActions_[i]);
            renderModeActions_[i]->setChecked(i == modeIndex);
        }
        if (renderModeCombo_) {
            QSignalBlocker blocker(renderModeCombo_);
            const int comboIndex = renderModeCombo_->findData(modeIndex);
            if (comboIndex >= 0) renderModeCombo_->setCurrentIndex(comboIndex);
        }
        updateStatusLabels();
    });
    connect(viewport_, &renderer::ViewportWidget::moveSnapChanged, this, &MainWindow::onMoveSnapChanged);
    connect(viewport_, &renderer::ViewportWidget::diagnosticMessage, this,
            [this](const QString& level, const QString& message) {
                if (!logPanel_) return;
                if (level == QStringLiteral("error"))
                    logPanel_->addError(message);
                else if (level == QStringLiteral("warning"))
                    logPanel_->addWarning(message);
                else if (level == QStringLiteral("success"))
                    logPanel_->addSuccess(message);
                else
                    logPanel_->addInfo(message);
            });

    // --- Inspector export buttons ---
    connect(inspectorPanel_, &InspectorPanel::exportS3ORequested, this, &MainWindow::exportS3O);
    connect(inspectorPanel_, &InspectorPanel::exportPackageRequested, this, &MainWindow::exportPackage);

    // --- Scripts panel ---
    if (scriptsPanel_) {
        connect(scriptsPanel_, &ScriptsPanel::statusMessage, this,
                [this](const QString& message, int timeoutMs) {
                    statusBar()->showMessage(message, timeoutMs);
                });
        connect(scriptsPanel_, &ScriptsPanel::logMessage, this,
                [this](const QString& message, int severity) {
                    if (!logPanel_) return;
                    switch (severity) {
                        case 1: logPanel_->addWarning(message); break;
                        case 2: logPanel_->addError(message); break;
                        case 3: logPanel_->addSuccess(message); break;
                        default: logPanel_->addInfo(message); break;
                    }
                });
        connect(scriptsPanel_, &ScriptsPanel::workspaceExpandRequested, this,
                &MainWindow::setScriptWorkspaceExpanded);
        connect(scriptsPanel_, &ScriptsPanel::detachRequested, this, &MainWindow::detachVisualEditor);
        connect(scriptsPanel_, &ScriptsPanel::reattachRequested, this, &MainWindow::reattachVisualEditor);
    }
    if (visualEditorPanel_) {
        connect(visualEditorPanel_, &VisualEditorPanel::statusMessage, this,
                [this](const QString& message, int timeoutMs) {
                    statusBar()->showMessage(message, timeoutMs);
                });
    }
    if (visualEditorWindow_) {
        connect(visualEditorWindow_, &VisualEditorWindow::reattachRequested, this,
                &MainWindow::reattachVisualEditor);
        connect(visualEditorWindow_, &VisualEditorWindow::fullScreenChanged, this,
                [this](bool fullscreen) {
                    if (scriptsPanel_) scriptsPanel_->setFullWorkspaceExpanded(fullscreen);
                    statusBar()->showMessage(fullscreen
                                                 ? QStringLiteral("Визуальный редактор: полноэкранный режим")
                                                 : QStringLiteral("Визуальный редактор: обычный режим"),
                                             2500);
                });
    }

    // --- Text-input shortcut guard ---
    connect(qApp, &QApplication::focusChanged, this, &MainWindow::onFocusChanged);
}

void MainWindow::createToolbox() {
    toolboxMenu_ = new ToolboxMenu(this, viewport_, this);
    toolboxMenu_->createMenu();

    toolboxMenu_->addPanelToggle(QStringLiteral("sceneTree"), QStringLiteral("Scene Tree"), sceneDock_);
    toolboxMenu_->addPanelToggle(QStringLiteral("inspector"), QStringLiteral("Inspector"), inspectorDock_);
    toolboxMenu_->addPanelToggle(QStringLiteral("collisions"), QStringLiteral("Collisions"), collisionDock_);
    toolboxMenu_->addPanelToggle(QStringLiteral("textures"), QStringLiteral("Textures"), textureDock_);
    toolboxMenu_->addPanelToggle(QStringLiteral("scripts"), QStringLiteral("Scripts"), scriptsDock_);
    toolboxMenu_->addPanelToggle(QStringLiteral("visualEditor"), QStringLiteral("Visual Editor"), visualEditorDock_);
    toolboxMenu_->addPanelToggle(QStringLiteral("animations"), QStringLiteral("Animations"), animationDock_);
    toolboxMenu_->addPanelToggle(QStringLiteral("timeline"), QStringLiteral("Timeline"), timelineDock_);
    toolboxMenu_->addPanelToggle(QStringLiteral("logs"), QStringLiteral("Logs"), logDock_);
    toolboxMenu_->addPanelToggle(QStringLiteral("statistics"), QStringLiteral("Statistics"), statisticsDock_);

    QList<QToolBar*> toolBars;
    if (toolBar_) toolBars.append(toolBar_);
    for (QToolBar* bar : findChildren<QToolBar*>(QString(), Qt::FindDirectChildrenOnly)) {
        if (bar && !toolBars.contains(bar)) toolBars.append(bar);
    }
    toolboxMenu_->addToolBarToggle(QStringLiteral("toolbar"), QStringLiteral("Toolbar"), toolBars);
    toolboxMenu_->addStatusBarToggle(QStringLiteral("statusBar"), QStringLiteral("Status Bar"));

    using namespace renderer;
    toolboxMenu_->addViewportToggle(QStringLiteral("coordinateGrid"), QStringLiteral("Coordinate Grid"),
                                    &ViewportOptions::showGrid);
    toolboxMenu_->addViewportToggle(QStringLiteral("xyzAxis"), QStringLiteral("XYZ Axis"),
                                    &ViewportOptions::showAxes);
    toolboxMenu_->addViewportToggle(QStringLiteral("navigationGizmo"), QStringLiteral("Navigation Gizmo"),
                                    &ViewportOptions::showOrientationGizmo);
    toolboxMenu_->addViewportToggle(QStringLiteral("transformGizmo"), QStringLiteral("Transform Gizmo"),
                                    &ViewportOptions::showTransformGizmo);
    toolboxMenu_->addViewportToggle(QStringLiteral("boundingBox"), QStringLiteral("Bounding Box"),
                                    &ViewportOptions::showBoundingBox);
    toolboxMenu_->addViewportToggle(QStringLiteral("boundingSphere"), QStringLiteral("Bounding Sphere"),
                                    &ViewportOptions::showBoundingSphere);
    toolboxMenu_->addViewportToggle(QStringLiteral("collisionVolumes"), QStringLiteral("Collision Volumes"),
                                    &ViewportOptions::showCollisions);
    toolboxMenu_->addViewportToggle(QStringLiteral("selectionVolumes"), QStringLiteral("Selection Volumes"),
                                    &ViewportOptions::showSelectionVolume);
    toolboxMenu_->addViewportToggle(QStringLiteral("pivotPoints"), QStringLiteral("Pivot Points"),
                                    &ViewportOptions::showPivots);
    toolboxMenu_->addViewportToggle(QStringLiteral("objectNames"), QStringLiteral("Object Names"),
                                    &ViewportOptions::showObjectNames);
    toolboxMenu_->addViewportToggle(QStringLiteral("wireframeOverlay"), QStringLiteral("Wireframe Overlay"),
                                    &ViewportOptions::showWireframeOverlay);
    toolboxMenu_->addViewportToggle(QStringLiteral("normals"), QStringLiteral("Normals"),
                                    &ViewportOptions::showNormals);
    toolboxMenu_->addViewportToggle(QStringLiteral("fpsCounter"), QStringLiteral("FPS Counter"),
                                    &ViewportOptions::showFpsCounter);

    workspaceManager_ = new WorkspaceManager(this, viewport_, this);
    workspaceManager_->setObjectName(QStringLiteral("rmeWorkspaceManager"));
    registerWorkspaceDocks();
    workspaceManager_->setDefaultLayoutCallback([this]() {
        applyDefaultLayout();
        applyDockSizes();
    });
    QMenu* profilesMenu = toolboxMenu_->menu()->addMenu(QStringLiteral("Workspace Profiles"));
    profilesMenu->setObjectName(QStringLiteral("rmeWorkspaceProfilesMenu"));
    workspaceManager_->populateProfilesMenu(profilesMenu);

    connect(toolboxMenu_->menu(), &QMenu::aboutToShow, this, [this]() {
        if (toolboxMenu_) toolboxMenu_->syncFromState();
        if (workspaceManager_) workspaceManager_->refreshProfilesMenu();
    });
}

void MainWindow::registerWorkspaceDocks() {
    if (!workspaceManager_) return;
    workspaceManager_->registerDock(sceneDock_, QStringLiteral("sceneTree"), QStringLiteral("Scene Tree"));
    workspaceManager_->registerDock(inspectorDock_, QStringLiteral("inspector"), QStringLiteral("Inspector"));
    workspaceManager_->registerDock(collisionDock_, QStringLiteral("collisions"), QStringLiteral("Collisions"));
    workspaceManager_->registerDock(textureDock_, QStringLiteral("textures"), QStringLiteral("Textures"));
    workspaceManager_->registerDock(scriptsDock_, QStringLiteral("scripts"), QStringLiteral("Scripts"));
    workspaceManager_->registerDock(visualEditorDock_, QStringLiteral("visualEditor"),
                                    QStringLiteral("Visual Editor"));
    workspaceManager_->registerDock(animationDock_, QStringLiteral("animations"), QStringLiteral("Animations"));
    workspaceManager_->registerDock(timelineDock_, QStringLiteral("timeline"), QStringLiteral("Timeline"));
    workspaceManager_->registerDock(logDock_, QStringLiteral("logs"), QStringLiteral("Logs"));
    workspaceManager_->registerDock(statisticsDock_, QStringLiteral("statistics"), QStringLiteral("Statistics"));
}

// ===========================================================================
// Window geometry / layout persistence
// ===========================================================================

void MainWindow::restoreWindowSettings() {
    QSettings settings;
    const QByteArray geometry = settings.value(QStringLiteral("window/geometry")).toByteArray();
    if (geometry.isEmpty() || !restoreGeometry(geometry)) {
        // First run: size relative to the available screen so docks and the
        // toolbar have room, clamped to a comfortable 1280x800..1720x1000 range.
        int width = 1440;
        int height = 900;
        if (const QScreen* screen = QGuiApplication::primaryScreen()) {
            const QRect available = screen->availableGeometry();
            width = qBound(1180, qRound(available.width() * 0.92), 1720);
            height = qBound(760, qRound(available.height() * 0.92), 1000);
            width = qMin(width, available.width());
            height = qMin(height, available.height());
            resize(width, height);
            move(available.center() - QPoint(width / 2, height / 2));
        } else {
            resize(width, height);
        }
    }
    const QByteArray state = settings.value(QStringLiteral("window/state")).toByteArray();
    stateRestored_ = !state.isEmpty() && restoreState(state);
    if (visualEditorWindow_) {
        visualEditorWindow_->restoreSettings(settings);
        pendingRestoreDetachedVisualEditor_ =
            settings.value(QStringLiteral("visualEditor/detached"), false).toBool();
    }
    if (toolboxMenu_) toolboxMenu_->restoreSettings(settings);
    if (workspaceManager_) workspaceManager_->restoreWorkspaceSettings();
}

void MainWindow::saveWindowSettings() {
    QSettings settings;
    settings.setValue(QStringLiteral("window/geometry"), saveGeometry());
    settings.setValue(QStringLiteral("window/state"), saveState());
    if (visualEditorWindow_) visualEditorWindow_->saveSettings(settings);
    if (toolboxMenu_) toolboxMenu_->saveSettings(settings);
    if (workspaceManager_) workspaceManager_->saveWorkspaceSettings();
}

void MainWindow::showEvent(QShowEvent* event) {
    QMainWindow::showEvent(event);
    if (firstShow_) {
        firstShow_ = false;
        if (!stateRestored_) applyDefaultLayout();
        // Dock sizes are final only after the first layout pass.
        QTimer::singleShot(0, this, [this]() {
            if (!stateRestored_) applyDockSizes();
            syncTabifiedDockTitleBars();
            restoreDetachedVisualEditorIfNeeded();
        });
    }
}

void MainWindow::resetLayout() {
    if (visualEditorDetached_) reattachVisualEditor();
    if (scriptWorkspaceExpanded_) setScriptWorkspaceExpanded(false);
    stateRestored_ = true;
    applyDefaultLayout();
    applyDockSizes();
    if (toolboxMenu_) toolboxMenu_->syncFromState();
    QTimer::singleShot(0, this, [this]() {
        applyDockSizes();
        syncTabifiedDockTitleBars();
    });
    statusBar()->showMessage(QStringLiteral("Расположение панелей сброшено"), 3000);
    logPanel_->addInfo(QStringLiteral("Расположение панелей сброшено."));
}

bool MainWindow::isScriptEditorOrFindFocus() const {
    QWidget* focus = QApplication::focusWidget();
    if (!focus) return false;
    for (QWidget* widget = focus; widget != nullptr; widget = widget->parentWidget()) {
        if (qobject_cast<LuaCodeEditor*>(widget) != nullptr) return true;
    }
    return false;
}

void MainWindow::setScriptWorkspaceExpanded(bool expanded) {
    if (!scriptsDock_ || !scriptsPanel_) return;
    if (visualEditorDetached_) {
        if (visualEditorWindow_) visualEditorWindow_->setFullScreenMode(expanded);
        scriptsPanel_->setFullWorkspaceExpanded(expanded);
        return;
    }
    if (expanded == scriptWorkspaceExpanded_) {
        scriptsPanel_->setFullWorkspaceExpanded(expanded);
        return;
    }
    const QList<QDockWidget*> allDocks = {sceneDock_,     inspectorDock_, collisionDock_,
                                          textureDock_,   logDock_,       statisticsDock_,
                                          animationDock_, timelineDock_,  scriptsDock_,
                                          visualEditorDock_};
    if (expanded) {
        scriptWorkspaceSavedState_ = saveState();
        scriptWorkspaceSavedDockVisibility_.clear();
        for (QDockWidget* dock : allDocks) {
            if (dock) scriptWorkspaceSavedDockVisibility_.emplace_back(dock, !dock->isHidden());
        }
        scriptWorkspaceSavedToolBarVisibility_.clear();
        const QList<QToolBar*> toolbars = findChildren<QToolBar*>();
        for (QToolBar* toolBar : toolbars) {
            if (!toolBar) continue;
            scriptWorkspaceSavedToolBarVisibility_.emplace_back(toolBar, !toolBar->isHidden());
            toolBar->hide();
        }
        for (QDockWidget* dock : allDocks) {
            if (dock && dock != scriptsDock_) dock->hide();
        }
        scriptWorkspaceSavedCentralWidget_ = takeCentralWidget();
        if (scriptWorkspaceSavedCentralWidget_) scriptWorkspaceSavedCentralWidget_->hide();
        if (scriptsDock_->isFloating()) scriptsDock_->setFloating(false);
        removeDockWidget(scriptsDock_);
        addDockWidget(Qt::RightDockWidgetArea, scriptsDock_);
        scriptsDock_->show();
        scriptsDock_->raise();
        syncTabifiedDockTitleBars();
        scriptWorkspaceExpanded_ = true;
        scriptsPanel_->setFullWorkspaceExpanded(true);
        resizeDocks({scriptsDock_}, {qMax(width(), 600)}, Qt::Horizontal);
        statusBar()->showMessage(QStringLiteral("Рабочее пространство скриптов развёрнуто (Esc — вернуть)"), 3500);
        return;
    }

    scriptWorkspaceExpanded_ = false;
    if (scriptWorkspaceSavedCentralWidget_) {
        QWidget* central = scriptWorkspaceSavedCentralWidget_;
        scriptWorkspaceSavedCentralWidget_ = nullptr;
        setCentralWidget(central);
        central->show();
    } else if (viewport_) {
        if (centralWidget() != viewport_) setCentralWidget(viewport_);
        viewport_->show();
    } else if (centralWidget()) {
        centralWidget()->show();
    }
    if (!scriptWorkspaceSavedState_.isEmpty()) {
        restoreState(scriptWorkspaceSavedState_);
        scriptWorkspaceSavedState_.clear();
    }
    for (const auto& entry : scriptWorkspaceSavedDockVisibility_) {
        if (entry.first) entry.first->setVisible(entry.second);
    }
    scriptWorkspaceSavedDockVisibility_.clear();
    for (const auto& entry : scriptWorkspaceSavedToolBarVisibility_) {
        if (entry.first) entry.first->setVisible(entry.second);
    }
    scriptWorkspaceSavedToolBarVisibility_.clear();
    if (scriptsDock_) scriptsDock_->show();
    syncTabifiedDockTitleBars();
    scriptsPanel_->setFullWorkspaceExpanded(false);
    if (viewport_) {
        viewport_->show();
        viewport_->update();
    }
    statusBar()->showMessage(QStringLiteral("Расположение панелей восстановлено"), 3000);
}

void MainWindow::syncDetachedVisualEditorUi() {
    if (scriptsPanel_) scriptsPanel_->setDetached(visualEditorDetached_);
}

void MainWindow::detachVisualEditor() {
    if (visualEditorDetached_ || !scriptsPanel_ || !scriptsDock_ || !visualEditorWindow_) return;
    if (scriptWorkspaceExpanded_) setScriptWorkspaceExpanded(false);

    QWidget* editor = scriptsDock_->widget();
    if (editor == nullptr) editor = scriptsPanel_;
    if (editor == nullptr) return;
    if (scriptsDock_->widget() != nullptr) scriptsDock_->setWidget(nullptr);

    animationDockVisibleBeforeDetach_ = animationDock_ && !animationDock_->isHidden();
    animationDetachedWidget_ = animationDock_ ? animationDock_->widget() : nullptr;
    if (animationDock_) {
        if (animationDetachedWidget_) animationDock_->setWidget(nullptr);
        animationDock_->hide();
    }
    if (animationDetachedWidget_) visualEditorWindow_->setAnimationWidget(animationDetachedWidget_);

    visualEditorWindow_->setEditorWidget(editor);
    visualEditorWindow_->setDetachedActive(true);
    scriptsDock_->hide();
    visualEditorDetached_ = true;
    syncDetachedVisualEditorUi();
    visualEditorWindow_->show();
    if (visualEditorWindow_->isFullScreenMode()) visualEditorWindow_->setFullScreenMode(true);
    visualEditorWindow_->raise();
    visualEditorWindow_->activateWindow();
    if (scriptsPanel_) {
        scriptsPanel_->setFullWorkspaceExpanded(visualEditorWindow_->isFullScreenMode());
    }
    if (toolboxMenu_) toolboxMenu_->syncFromState();
    statusBar()->showMessage(QStringLiteral("Визуальный редактор открыт в отдельном окне"), 3000);
    if (logPanel_) logPanel_->addInfo(QStringLiteral("Визуальный редактор открыт в отдельном окне."));
}

void MainWindow::reattachVisualEditor() {
    if (!visualEditorDetached_ || !visualEditorWindow_) return;
    if (visualEditorWindow_->isFullScreenMode()) visualEditorWindow_->setFullScreenMode(false);
    QWidget* editor = visualEditorWindow_->takeEditorWidget();
    QWidget* animation = visualEditorWindow_->takeAnimationWidget();
    if (editor != nullptr && scriptsDock_ != nullptr) {
        scriptsDock_->setWidget(editor);
        scriptsDock_->show();
        scriptsDock_->raise();
    }
    if (animation != nullptr && animationDock_ != nullptr) {
        animationDock_->setWidget(animation);
        if (animationDockVisibleBeforeDetach_) animationDock_->show();
    }
    animationDetachedWidget_ = nullptr;
    visualEditorWindow_->setDetachedActive(false);
    visualEditorWindow_->hide();
    visualEditorDetached_ = false;
    syncDetachedVisualEditorUi();
    if (scriptsPanel_) scriptsPanel_->setFullWorkspaceExpanded(false);
    if (toolboxMenu_) toolboxMenu_->syncFromState();
    QTimer::singleShot(0, this, [this]() {
        syncTabifiedDockTitleBars();
        if (viewport_) viewport_->update();
    });
    statusBar()->showMessage(QStringLiteral("Визуальный редактор возвращён в основное окно"), 3000);
    if (logPanel_) logPanel_->addInfo(QStringLiteral("Визуальный редактор возвращён в основное окно."));
}

void MainWindow::restoreDetachedVisualEditorIfNeeded() {
    if (!pendingRestoreDetachedVisualEditor_) return;
    pendingRestoreDetachedVisualEditor_ = false;
    detachVisualEditor();
}

void MainWindow::prepareDetachedWindowForClose() {
    if (visualEditorDetached_) reattachVisualEditor();
}

// ===========================================================================
// UI state updates
// ===========================================================================

QString MainWindow::currentProjectDisplayName() const {
    const Document& doc = context_->document();
    if (!doc.projectPath().empty()) {
        const QFileInfo info(qs(doc.projectPath()));
        const QString base = info.completeBaseName();
        if (!base.isEmpty()) return base;
    }
    const QString modelName = qs(doc.model().name);
    return modelName.isEmpty() ? QStringLiteral("Без имени") : modelName;
}

void MainWindow::updateTitle() {
    const Document& doc = context_->document();
    const QString project = QStringLiteral("%1%2").arg(currentProjectDisplayName(),
                                                       doc.dirty() ? QStringLiteral("*") : QString());
    // Qt appends applicationDisplayName to top-level window titles on most
    // platforms; only include the app prefix when no display name is set.
    setWindowTitle(QGuiApplication::applicationDisplayName().isEmpty()
                       ? QStringLiteral("Recoil Model Editor — %1").arg(project)
                       : project);
}

void MainWindow::updateStatusLabels() {
    if (selectionLabel_) {
        const size_t count = context_->selection().size();
        selectionLabel_->setText(QStringLiteral("Выделено: %1").arg(static_cast<qulonglong>(count)));
        const Piece* active = context_->document().model().findPiece(context_->activePiece());
        selectionLabel_->setToolTip(active ? QStringLiteral("Активная деталь: %1").arg(qs(active->name))
                                           : QStringLiteral("Нет активной детали"));
    }
    if (gizmoLabel_) {
        const QString name = context_ ? QString::fromUtf8(editorToolDisplayName(context_->activeTool()))
                                      : QStringLiteral("?");
        gizmoLabel_->setText(QStringLiteral("Tool: %1").arg(name));
    }
    if (moveSnapLabel_ && context_) {
        const renderer::MoveSnapMode mode = context_->moveSnapMode();
        const float step = context_->moveSnapStep();
        const renderer::MoveSnapSettings snap = context_->moveSnapSettings();
        if (mode == renderer::MoveSnapMode::Free) {
            moveSnapLabel_->setText(QStringLiteral("Шаг: свободно (Ctrl: %1, Shift: %2)")
                                        .arg(snap.standardStep, 0, 'f', 2)
                                        .arg(snap.fineStep, 0, 'f', 2));
        } else {
            moveSnapLabel_->setText(moveSnapStatusText(mode, step));
        }
        QString tip = QStringLiteral("Активный шаг перемещения: Ctrl — стандартный (%1), Shift — точный (%2)")
                          .arg(snap.standardStep, 0, 'f', 2)
                          .arg(snap.fineStep, 0, 'f', 2);
        if (mode == renderer::MoveSnapMode::Standard) tip = QStringLiteral("Активный шаг: Ctrl — %1").arg(step, 0, 'f', 2);
        else if (mode == renderer::MoveSnapMode::Fine) tip = QStringLiteral("Активный шаг: Shift — %1").arg(step, 0, 'f', 2);
        moveSnapLabel_->setToolTip(tip);
    }
    if (renderLabel_) {
        const int mode = static_cast<int>(viewport_->renderMode());
        const QString name =
            (mode >= 0 && mode < kRenderModeCount) ? QString::fromUtf8(kRenderModeNames[mode]) : QStringLiteral("?");
        renderLabel_->setText(QStringLiteral("Режим: %1").arg(name));
        renderLabel_->setToolTip(viewport_->isOrthographic() ? QStringLiteral("Проекция: ортогональная")
                                                              : QStringLiteral("Проекция: перспективная"));
    }
}

void MainWindow::updateThemeUi() {
    if (darkThemeAction_) {
        QSignalBlocker blocker(darkThemeAction_);
        darkThemeAction_->setChecked(darkTheme_);
    }
    if (lightThemeAction_) {
        QSignalBlocker blocker(lightThemeAction_);
        lightThemeAction_->setChecked(!darkTheme_);
    }
    if (themeToggleAction_) {
        themeToggleAction_->setIconText(darkTheme_ ? QStringLiteral("Dark") : QStringLiteral("Light"));
        themeToggleAction_->setToolTip(darkTheme_
                                           ? QStringLiteral("Текущая тема: тёмная. Переключить на светлую.")
                                           : QStringLiteral("Текущая тема: светлая. Переключить на тёмную."));
    }
}

void MainWindow::updateActions() {
    if (!context_) return;
    const Document& doc = context_->document();
    const bool busy = busyCount_ > 0;
    const bool idle = !busy;
    const bool hasSelection = !context_->selection().empty();

    newProjectAction_->setEnabled(idle);
    openProjectAction_->setEnabled(idle);
    importModelAction_->setEnabled(idle);
    saveProjectAction_->setEnabled(idle && (doc.dirty() || doc.projectPath().empty()));
    saveProjectAsAction_->setEnabled(idle);
    exportS3OAction_->setEnabled(idle);
    exportPackageAction_->setEnabled(idle);
    exitAction_->setEnabled(true);

    const bool canUndo = doc.canUndo();
    const bool canRedo = doc.canRedo();
    undoAction_->setEnabled(idle && canUndo);
    redoAction_->setEnabled(idle && canRedo);

    const QString undoLabel = qs(doc.undoLabel());
    undoAction_->setText(canUndo && !undoLabel.isEmpty()
                             ? QStringLiteral("Отменить: %1").arg(escapeMnemonic(undoLabel))
                             : QStringLiteral("Отменить"));
    undoAction_->setToolTip(canUndo && !undoLabel.isEmpty()
                                ? QStringLiteral("Отменить: %1 (Ctrl+Z)").arg(undoLabel)
                                : QStringLiteral("Отменить последнее действие (Ctrl+Z)"));
    const QString redoLabel = qs(doc.redoLabel());
    redoAction_->setText(canRedo && !redoLabel.isEmpty()
                             ? QStringLiteral("Повторить: %1").arg(escapeMnemonic(redoLabel))
                             : QStringLiteral("Повторить"));
    redoAction_->setToolTip(canRedo && !redoLabel.isEmpty()
                                ? QStringLiteral("Повторить: %1 (Ctrl+Shift+Z / Ctrl+Y)").arg(redoLabel)
                                : QStringLiteral("Повторить отменённое действие (Ctrl+Shift+Z / Ctrl+Y)"));

    duplicateAction_->setEnabled(idle && hasSelection);
    deleteAction_->setEnabled(idle && hasSelection);
    selectAllAction_->setEnabled(idle && !doc.model().pieces.empty());
    deselectAction_->setEnabled(idle && hasSelection);
    if (settingsAction_) settingsAction_->setEnabled(idle);

    const auto selectedVertex = context_->selectedVertex();
    const bool hasSelectedVertex = selectedVertex && selectedVertex->isValid();
    pivotGeometryCenterAction_->setEnabled(idle && hasSelection);
    pivotBoundsCenterAction_->setEnabled(idle && hasSelection);
    pivotWorldOriginAction_->setEnabled(idle && hasSelection);
    pivotParentOriginAction_->setEnabled(idle && hasSelection);
    pivotSelectedVertexAction_->setEnabled(idle && hasSelectedVertex);
    resetPivotAction_->setEnabled(idle && hasSelection);
    copyPivotAction_->setEnabled(idle && context_->activePiece() != kInvalidPiece);
    pastePivotAction_->setEnabled(idle && hasSelection && context_->hasClipboardPivot());

    generateCollisionsAction_->setEnabled(idle);
    autoFitAction_->setEnabled(idle);
    centerToOriginAction_->setEnabled(idle);
    placeOnGroundAction_->setEnabled(idle);
    recalculateBoundsAction_->setEnabled(idle);
    validateAction_->setEnabled(idle);
    optimizeAction_->setEnabled(idle);
    createLodAction_->setEnabled(idle);
}

void MainWindow::refreshUi() {
    updateTitle();
    updateActions();
    updateStatusLabels();
    logPanel_->updateStats(context_->document().model());
}

void MainWindow::onModelChanged() {
    logPanel_->updateStats(context_->document().model());
    updateTitle();
    updateActions();
    updateStatusLabels();
}

void MainWindow::onSelectionChanged() {
    updateActions();
    updateStatusLabels();
}

void MainWindow::onStatusMessage(const QString& message, int timeoutMs) {
    statusBar()->showMessage(message, timeoutMs);
    logPanel_->addInfo(message);
}

// ===========================================================================
// Busy state + shortcut guard for text inputs
// ===========================================================================

void MainWindow::beginBusy(const QString& text) {
    ++busyCount_;
    if (busyCount_ == 1) {
        busyText_ = text;
        QApplication::setOverrideCursor(Qt::BusyCursor);
        statusBar()->showMessage(text);
    }
    updateActions();
}

void MainWindow::endBusy() {
    if (busyCount_ <= 0) return;
    --busyCount_;
    if (busyCount_ == 0) {
        busyText_.clear();
        QApplication::restoreOverrideCursor();
        statusBar()->clearMessage();
    }
    updateActions();
}

void MainWindow::applyShortcutGuard() {
    if (textInputFocused_) {
        for (auto& entry : guardedShortcuts_) {
            const bool keepForNumeric =
                numericSpinboxFocused_ &&
                std::find(toolActions_.begin(), toolActions_.end(), entry.first) != toolActions_.end();
            if (keepForNumeric) entry.first->setShortcuts(entry.second);
            else entry.first->setShortcuts(QList<QKeySequence>());
        }
        shortcutsCleared_ = true;
    } else if (shortcutsCleared_) {
        for (auto& entry : guardedShortcuts_) entry.first->setShortcuts(entry.second);
        shortcutsCleared_ = false;
    }
}

void MainWindow::onFocusChanged(QWidget* oldWidget, QWidget* nowWidget) {
    Q_UNUSED(oldWidget);
    const bool editing = isEditableTextWidget(nowWidget);
    const bool numericSpinbox = editing && isNumericSpinBoxWidget(nowWidget);
    if (editing == textInputFocused_ && numericSpinbox == numericSpinboxFocused_) return;
    textInputFocused_ = editing;
    numericSpinboxFocused_ = numericSpinbox;
    applyShortcutGuard();
}

void MainWindow::commitPendingEdits() {
    QWidget* focus = QApplication::focusWidget();
    if (focus && isEditableTextWidget(focus)) focus->clearFocus();
    if (scriptsPanel_) scriptsPanel_->flushPendingEdits();
}

// ===========================================================================
// View slots
// ===========================================================================

void MainWindow::applyRenderMode(int modeIndex) {
    if (modeIndex < 0 || modeIndex >= kRenderModeCount) return;
    viewport_->setRenderMode(static_cast<renderer::RenderMode>(modeIndex));
    for (int i = 0; i < static_cast<int>(renderModeActions_.size()); ++i) {
        QSignalBlocker blocker(renderModeActions_[i]);
        renderModeActions_[i]->setChecked(i == modeIndex);
    }
    if (renderModeCombo_) {
        QSignalBlocker blocker(renderModeCombo_);
        const int comboIndex = renderModeCombo_->findData(modeIndex);
        if (comboIndex >= 0) renderModeCombo_->setCurrentIndex(comboIndex);
    }
    viewport_->update();
    updateStatusLabels();
    statusBar()->showMessage(QStringLiteral("Режим отображения: %1").arg(QString::fromUtf8(kRenderModeNames[modeIndex])),
                             2500);
}

void MainWindow::syncToolActions() {
    if (!context_) return;
    const int active = indexFromTool(context_->activeTool());
    for (int i = 0; i < static_cast<int>(toolActions_.size()); ++i) {
        QSignalBlocker blocker(toolActions_[static_cast<size_t>(i)]);
        toolActions_[static_cast<size_t>(i)]->setChecked(i == active);
    }
}

void MainWindow::syncRotationModeUi() {
    if (!viewport_) return;
    const int index = static_cast<int>(viewport_->rotationMode());
    for (int i = 0; i < static_cast<int>(rotationModeActions_.size()); ++i) {
        QSignalBlocker blocker(rotationModeActions_[static_cast<size_t>(i)]);
        rotationModeActions_[static_cast<size_t>(i)]->setChecked(i == index);
    }
    if (rotationModeCombo_) {
        QSignalBlocker blocker(rotationModeCombo_);
        rotationModeCombo_->setCurrentIndex(index);
    }
}

void MainWindow::syncSelectionModeUi() {
    if (!viewport_) return;
    const bool xray = viewport_->viewportOptions().xraySelection;
    if (visibleOnlyAction_) {
        QSignalBlocker blocker(visibleOnlyAction_);
        visibleOnlyAction_->setChecked(!xray);
    }
    if (xraySelectionAction_) {
        QSignalBlocker blocker(xraySelectionAction_);
        xraySelectionAction_->setChecked(xray);
    }
    if (selectionModeCombo_) {
        QSignalBlocker blocker(selectionModeCombo_);
        selectionModeCombo_->setCurrentIndex(xray ? 1 : 0);
    }
}

void MainWindow::syncPivotDisplayUi() {
    if (!viewport_) return;
    const int mode = static_cast<int>(viewport_->viewportOptions().pivotDisplayMode);
    for (int i = 0; i < static_cast<int>(pivotDisplayActions_.size()); ++i) {
        QSignalBlocker blocker(pivotDisplayActions_[static_cast<size_t>(i)]);
        pivotDisplayActions_[static_cast<size_t>(i)]->setChecked(i == mode);
    }
}

void MainWindow::onToolChanged(rme::EditorTool current, rme::EditorTool previous) {
    Q_UNUSED(previous);
    syncToolActions();
    updateStatusLabels();
    statusBar()->showMessage(QStringLiteral("Tool: %1").arg(QString::fromUtf8(editorToolDisplayName(current))), 2500);
}

void MainWindow::escapePressed() {
    if (scriptWorkspaceExpanded_ && !isScriptEditorOrFindFocus()) {
        setScriptWorkspaceExpanded(false);
        return;
    }
    if (viewport_ && viewport_->isDragging()) {
        // Cancel the active viewport operation (gizmo, box select, pending click
        // or camera drag) and stay in the current tool.
        viewport_->cancelActiveOperation();
        return;
    }
    if (viewport_) viewport_->cancelActiveOperation(); // discard stale preview overrides
    if (context_) {
        context_->handleEscape();
        syncToolActions();
        updateStatusLabels();
    }
}

void MainWindow::applyViewPreset(int presetIndex) {
    if (presetIndex < 0 || presetIndex >= kViewPresetCount) return;
    viewport_->setViewPreset(static_cast<renderer::ViewPreset>(presetIndex));
    viewport_->update();
    if (viewPresetCombo_) {
        QSignalBlocker blocker(viewPresetCombo_);
        viewPresetCombo_->setCurrentIndex(0);
    }
    syncViewActionsFromViewport();
    statusBar()->showMessage(QStringLiteral("Ракурс: %1").arg(QString::fromUtf8(kViewPresetNames[presetIndex])), 2500);
}

void MainWindow::applyFixedView(int fixedViewIndex) {
    if (!viewport_ || fixedViewIndex < 0 || fixedViewIndex >= kFixedViewCount) return;
    const renderer::FixedView view = kFixedViews[fixedViewIndex];
    viewport_->setFixedView(view);
    viewport_->update();
    const bool fixedNow = viewport_->activeFixedView().has_value();
    syncViewActionsFromViewport();
    if (fixedNow) {
        statusBar()->showMessage(
            QStringLiteral("Вид %1 (ортогональный)").arg(QString::fromUtf8(kFixedViewDescriptions[fixedViewIndex])),
            2500);
    } else {
        statusBar()->showMessage(QStringLiteral("Свободный режим камеры"), 2500);
    }
}

void MainWindow::addPrimitiveAction(int primitiveType) {
    if (!context_ || busyCount_ > 0) return;
    const auto type = static_cast<PrimitiveType>(primitiveType);
    PrimitiveParams params;
    params.segments = 32;
    params.polygons = 16;
    params.size = 1.0f;
    params.helper = addHelperOptionAction_ && addHelperOptionAction_->isChecked();
    QString error;
    const PieceId created = context_->addPrimitive(type, params, &error);
    if (created == kInvalidPiece) {
        const QString message = error.isEmpty()
            ? QStringLiteral("Не удалось добавить %1").arg(QString::fromUtf8(primitiveDisplayName(type)))
            : QStringLiteral("Не удалось добавить %1: %2").arg(QString::fromUtf8(primitiveDisplayName(type)), error);
        logPanel_->addWarning(message);
        statusBar()->showMessage(message, 4000);
        return;
    }
    const QString name = QStringLiteral("%1 добавлен").arg(QString::fromUtf8(primitiveDisplayName(type)));
    logPanel_->addSuccess(name + QStringLiteral(" (Pivot независимый)."));
    statusBar()->showMessage(name, 3000);
    if (viewport_) viewport_->setFocus(Qt::OtherFocusReason);
}

void MainWindow::openSettingsDialog() {
    if (!context_ || busyCount_ > 0) return;
    SettingsDialog dialog(this);
    dialog.setSettings(loadEditorSettings());
    if (dialog.exec() != QDialog::Accepted) return;
    const EditorSettingsData settings = dialog.settings();
    saveEditorSettings(settings);
    applyEditorSettingsToViewport(viewport_, settings);
    viewport_->update();
    context_->notifySettingsChanged();
    updateStatusLabels();
    statusBar()->showMessage(QStringLiteral("Настройки сохранены: шаг %1 / %2, камера %3 ед/с")
                                 .arg(settings.standardMoveStep, 0, 'f', 2)
                                 .arg(settings.fineMoveStep, 0, 'f', 2)
                                 .arg(settings.cameraMovementSpeed, 0, 'f', 2),
                             3000);
}

void MainWindow::onMoveSnapChanged(renderer::MoveSnapMode, float) {
    updateStatusLabels();
}

void MainWindow::applyGridStep(double step) {
    if (!(step > 0.0) || !std::isfinite(step)) return;
    renderer::ViewportOptions options = viewport_->viewportOptions();
    options.gridStep = static_cast<float>(step);
    viewport_->setViewportOptions(options);
    viewport_->setDarkTheme(darkTheme_);
    viewport_->update();
    for (int i = 0; i < static_cast<int>(gridStepActions_.size()); ++i) {
        QSignalBlocker blocker(gridStepActions_[i]);
        gridStepActions_[i]->setChecked(std::fabs(gridSteps_[static_cast<size_t>(i)] - step) < 1e-6);
    }
    statusBar()->showMessage(QStringLiteral("Шаг сетки: %1").arg(gridStepLabel(step)), 2500);
}

void MainWindow::syncViewActionsFromViewport() {
    const int mode = static_cast<int>(viewport_->renderMode());
    for (int i = 0; i < static_cast<int>(renderModeActions_.size()); ++i) {
        QSignalBlocker blocker(renderModeActions_[i]);
        renderModeActions_[i]->setChecked(i == mode);
    }
    if (renderModeCombo_) {
        QSignalBlocker blocker(renderModeCombo_);
        const int comboIndex = renderModeCombo_->findData(mode);
        if (comboIndex >= 0) renderModeCombo_->setCurrentIndex(comboIndex);
    }

    syncToolActions();
    syncRotationModeUi();
    syncSelectionModeUi();
    syncPivotDisplayUi();
    {
        QSignalBlocker blocker(gizmoLocalAction_);
        gizmoLocalAction_->setChecked(viewport_->gizmoLocal());
    }

    const renderer::ViewportOptions& options = viewport_->viewportOptions();
    {
        QSignalBlocker blocker(gridSnapAction_);
        gridSnapAction_->setChecked(options.gridSnap);
    }
    if (vertexSnapAction_) {
        QSignalBlocker blocker(vertexSnapAction_);
        vertexSnapAction_->setChecked(options.vertexSnap);
    }
    for (int i = 0; i < static_cast<int>(gridStepActions_.size()); ++i) {
        QSignalBlocker blocker(gridStepActions_[i]);
        gridStepActions_[i]->setChecked(std::fabs(gridSteps_[static_cast<size_t>(i)] - options.gridStep) < 1e-4);
    }
    for (int i = 0; i < static_cast<int>(showOptionActions_.size()); ++i) {
        QSignalBlocker blocker(showOptionActions_[i]);
        showOptionActions_[i]->setChecked(showOptionGetters_[static_cast<size_t>(i)]());
    }
    for (QAction* action : diagnosticActions_) {
        QSignalBlocker blocker(action);
        action->setChecked(static_cast<int>(options.diagnosticStage) == action->data().toInt());
    }

    {
        const bool orthographic = viewport_->isOrthographic();
        QSignalBlocker blocker(projectionAction_);
        projectionAction_->setChecked(orthographic);
        projectionAction_->setIconText(orthographic ? QStringLiteral("Ortho") : QStringLiteral("Persp"));
        projectionAction_->setToolTip(orthographic
                                          ? QStringLiteral("Проекция: ортогональная. Переключить на перспективную (NumPad 5).")
                                          : QStringLiteral("Проекция: перспективная. Переключить на ортогональную (NumPad 5)."));
    }
    const std::optional<renderer::FixedView> activeFixed = viewport_->activeFixedView();
    for (int i = 0; i < static_cast<int>(fixedViewActions_.size()); ++i) {
        QSignalBlocker blocker(fixedViewActions_[static_cast<size_t>(i)]);
        fixedViewActions_[static_cast<size_t>(i)]->setChecked(activeFixed &&
                                                              *activeFixed == kFixedViews[static_cast<size_t>(i)]);
    }
    if (viewPresetCombo_) {
        QSignalBlocker blocker(viewPresetCombo_);
        int comboIndex = 0;
        if (activeFixed) {
            for (int i = 0; i < kFixedViewCount; ++i) {
                if (kFixedViews[i] == *activeFixed) {
                    comboIndex = viewPresetCombo_->findData(i);
                    break;
                }
            }
        }
        viewPresetCombo_->setCurrentIndex(std::max(0, comboIndex));
    }
    updateStatusLabels();
}

void MainWindow::setDarkTheme(bool dark) {
    if (darkTheme_ != dark) {
        darkTheme_ = dark;
        if (qApp) applyTheme(*qApp, dark);
        if (viewport_) {
            viewport_->setDarkTheme(dark);
            viewport_->update();
        }
        if (logPanel_) {
            logPanel_->setDarkTheme(dark);
            logPanel_->updateStats(context_->document().model());
        }
        QSettings settings;
        settings.setValue(QStringLiteral("theme/dark"), dark);
    }
    updateThemeUi();
    statusBar()->showMessage(dark ? QStringLiteral("Включена тёмная тема") : QStringLiteral("Включена светлая тема"),
                             2500);
}

// ===========================================================================
// Edit operations
// ===========================================================================

void MainWindow::undoAction() {
    if (busyCount_ > 0) return;
    commitPendingEdits();
    if (busyCount_ > 0) return;
    context_->undo();
}

void MainWindow::redoAction() {
    if (busyCount_ > 0) return;
    commitPendingEdits();
    if (busyCount_ > 0) return;
    context_->redo();
}

void MainWindow::duplicateSelection() {
    if (busyCount_ > 0) return;
    const std::vector<PieceId> selected = context_->selection();
    if (selected.empty()) {
        context_->setStatusMessage(QStringLiteral("Не выбраны детали для дублирования"), 2500);
        return;
    }
    const Model& before = context_->document().model();
    std::vector<PieceId> candidates;
    for (PieceId id : topLevelSelectedPieces(before, selected)) {
        const Piece* piece = before.findPiece(id);
        if (!piece || piece->isRoot()) continue;
        candidates.push_back(id);
    }
    if (candidates.empty()) {
        context_->setStatusMessage(QStringLiteral("Нет деталей для дублирования (корень не дублируется)."), 3000);
        return;
    }

    std::vector<PieceId> created;
    QStringList failures;
    const bool ok = context_->commit("Дублирование деталей", [&](Model& model) {
        created.clear();
        failures.clear();
        for (PieceId id : candidates) {
            if (!model.findPiece(id)) continue;
            auto result = duplicatePiece(model, id, true);
            if (result.ok()) {
                created.push_back(*result.value);
            } else {
                QString reason = firstErrorText(result.diagnostics);
                if (reason.isEmpty()) reason = QStringLiteral("операция отклонена");
                failures << QStringLiteral("Деталь #%1: %2").arg(id).arg(reason);
            }
        }
        return !created.empty();
    });

    for (const QString& failure : failures) logPanel_->addWarning(failure);
    if (!ok) {
        if (failures.isEmpty()) logPanel_->addWarning(QStringLiteral("Не удалось дублировать выделенные детали."));
        return;
    }
    context_->setSelection(created, created.empty() ? kInvalidPiece : created.back());
    logPanel_->addSuccess(QStringLiteral("Дублировано деталей: %1.").arg(static_cast<qulonglong>(created.size())));
    statusBar()->showMessage(QStringLiteral("Дублировано деталей: %1").arg(static_cast<qulonglong>(created.size())), 3500);
}

void MainWindow::deleteSelection() {
    if (busyCount_ > 0) return;
    const std::vector<PieceId> selected = context_->selection();
    if (selected.empty()) {
        context_->setStatusMessage(QStringLiteral("Не выбраны детали для удаления"), 2500);
        return;
    }

    // Remove deepest pieces first so selecting a parent and its child works cleanly.
    const Model& before = context_->document().model();
    std::vector<PieceId> ordered = selected;
    std::stable_sort(ordered.begin(), ordered.end(), [&before](PieceId a, PieceId b) {
        return pieceDepth(before, a) > pieceDepth(before, b);
    });

    QStringList failures;
    int removedCount = 0;
    const bool ok = context_->commit("Удаление деталей", [&](Model& model) {
        failures.clear();
        removedCount = 0;
        for (PieceId id : ordered) {
            if (!model.findPiece(id)) continue; // already removed with an ancestor
            if (id == kRootPieceId) {
                failures << QStringLiteral("Корневая деталь не может быть удалена.");
                continue;
            }
            if (removePiece(model, id)) {
                ++removedCount;
                continue;
            }
            const Piece* piece = model.findPiece(id);
            const QString name = piece ? qs(piece->name) : QStringLiteral("#%1").arg(id);
            failures << QStringLiteral("Не удалось удалить деталь «%1» (заблокирована или содержит заблокированные дочерние детали).")
                            .arg(name);
        }
        return removedCount > 0;
    });

    for (const QString& failure : failures) logPanel_->addWarning(failure);
    if (!ok) {
        if (failures.isEmpty()) logPanel_->addWarning(QStringLiteral("Не удалось удалить выделенные детали."));
        return;
    }
    logPanel_->addSuccess(QStringLiteral("Удалено деталей: %1.").arg(removedCount));
    statusBar()->showMessage(QStringLiteral("Удалено деталей: %1").arg(removedCount), 3500);
}

void MainWindow::selectAllPieces() {
    const Model& model = context_->document().model();
    const std::vector<PieceId> ids = preorderPieces(model);
    if (ids.empty()) {
        context_->setStatusMessage(QStringLiteral("Модель не содержит деталей"), 2500);
        return;
    }
    const PieceId active = ids.size() > 1 ? ids[1] : ids.front();
    context_->setSelection(ids, active);
    statusBar()->showMessage(QStringLiteral("Выделено деталей: %1").arg(static_cast<qulonglong>(ids.size())), 2500);
}

void MainWindow::deselectAll() {
    context_->clearSelection();
    statusBar()->showMessage(QStringLiteral("Выделение снято"), 2000);
}

// ===========================================================================
// Model operations
// ===========================================================================

void MainWindow::generateCollisions() {
    if (busyCount_ > 0) return;
    const bool ok = context_->commit("Генерация коллизий", [](Model& model) {
        return generateAllCollisions(model, CollisionType::Box, true, true);
    });
    if (ok) {
        logPanel_->addSuccess(QStringLiteral("Коллизии сгенерированы (Box) для деталей, unit collision и selection volume."));
        statusBar()->showMessage(QStringLiteral("Коллизии сгенерированы (Box)"), 3500);
    } else {
        logPanel_->addWarning(QStringLiteral("Не удалось сгенерировать коллизии: возможно, в модели нет геометрии или детали заблокированы."));
    }
}

void MainWindow::autoFitS3O() {
    if (busyCount_ > 0) return;
    const bool ok = context_->commit("Автоподгон S3O", [](Model& model) {
        applyAutoS3O(model);
        return true;
    });
    if (ok) {
        const S3OProperties& s3o = context_->document().model().s3o;
        logPanel_->addSuccess(QStringLiteral("Автоподгон S3O выполнен: radius=%1, height=%2, mid=(%3; %4; %5).")
                                  .arg(formatReal(s3o.radius), formatReal(s3o.height), formatReal(s3o.mid.x),
                                       formatReal(s3o.mid.y), formatReal(s3o.mid.z)));
        statusBar()->showMessage(QStringLiteral("Автоподгон S3O границ выполнен"), 3500);
    } else {
        logPanel_->addWarning(QStringLiteral("Не удалось выполнить автоподгон S3O границ."));
    }
}

void MainWindow::centerModelToOrigin() {
    if (busyCount_ > 0) return;
    const bool ok = context_->commit(QStringLiteral("Center to Origin"), [](Model& model) {
        return rme::centerModelToOrigin(model);
    });
    if (ok) {
        viewport_->frameAll();
        logPanel_->addSuccess(QStringLiteral("Модель центрирована в начале координат (0, 0, 0)."));
        statusBar()->showMessage(QStringLiteral("Модель центрирована в начале координат"), 3000);
    } else {
        logPanel_->addWarning(QStringLiteral("Не удалось центрировать модель: нет геометрии или корневая часть заблокирована."));
    }
}

void MainWindow::placeModelOnGround() {
    if (busyCount_ > 0) return;
    const bool ok = context_->commit(QStringLiteral("Place on Ground"), [](Model& model) {
        return rme::placeModelOnGround(model);
    });
    if (ok) {
        viewport_->frameAll();
        logPanel_->addSuccess(QStringLiteral("Модель размещена на земле: центр X/Z = 0, нижняя граница Y = 0."));
        statusBar()->showMessage(QStringLiteral("Модель размещена на земле"), 3000);
    } else {
        logPanel_->addWarning(QStringLiteral("Не удалось разместить модель на земле: нет геометрии или корневая часть заблокирована."));
    }
}

void MainWindow::recalculateModelBoundingBox() {
    if (busyCount_ > 0) return;
    const bool ok = context_->commit(QStringLiteral("Recalculate Bounding Box"), [](Model& model) {
        return rme::recalculateModelBoundingBox(model);
    });
    if (ok) {
        const S3OProperties& s3o = context_->document().model().s3o;
        logPanel_->addSuccess(QStringLiteral("Bounding Box пересчитан: radius=%1, height=%2, mid=(%3; %4; %5).")
                                  .arg(formatReal(s3o.radius), formatReal(s3o.height), formatReal(s3o.mid.x),
                                       formatReal(s3o.mid.y), formatReal(s3o.mid.z)));
        statusBar()->showMessage(QStringLiteral("Bounding Box пересчитан"), 3000);
    } else {
        logPanel_->addWarning(QStringLiteral("Не удалось пересчитать Bounding Box: в модели нет геометрии."));
    }
}

void MainWindow::validateModelAction() {
    if (busyCount_ > 0) return;
    const Model& model = context_->document().model();
    const std::vector<ValidationIssue> issues = validateModel(model);
    size_t errors = 0;
    size_t warnings = 0;
    for (const ValidationIssue& issue : issues) {
        if (issue.severity == Severity::Error) {
            ++errors;
        } else if (issue.severity == Severity::Warning) {
            ++warnings;
        }
    }

    logPanel_->addInfo(QStringLiteral("Проверка модели: ошибок — %1, предупреждений — %2.")
                           .arg(static_cast<qulonglong>(errors))
                           .arg(static_cast<qulonglong>(warnings)));
    QStringList issueLines;
    issueLines.reserve(static_cast<qsizetype>(issues.size()));
    for (const ValidationIssue& issue : issues) {
        QString pieceInfo;
        if (issue.piece != kInvalidPiece) {
            const Piece* piece = model.findPiece(issue.piece);
            pieceInfo = piece ? QStringLiteral(" [%1]").arg(qs(piece->name))
                              : QStringLiteral(" [piece #%1]").arg(issue.piece);
        }
        const QString line = QStringLiteral("%1%2: %3").arg(qs(issue.code), pieceInfo, qs(issue.message));
        issueLines << line;
        switch (issue.severity) {
            case Severity::Error:
                logPanel_->addError(line);
                break;
            case Severity::Warning:
                logPanel_->addWarning(line);
                break;
            case Severity::Info:
                logPanel_->addInfo(line);
                break;
        }
    }

    if (logDock_) {
        logDock_->show();
        logDock_->raise();
    }

    QMessageBox box(this);
    box.setWindowTitle(QStringLiteral("Проверка модели"));
    if (issues.empty()) {
        box.setIcon(QMessageBox::Information);
        box.setText(QStringLiteral("Проблем не найдено."));
        box.setInformativeText(QStringLiteral("Модель прошла структурную и математическую проверку."));
    } else {
        box.setIcon(errors > 0 ? QMessageBox::Critical : QMessageBox::Warning);
        box.setText(QStringLiteral("Обнаружены проблемы: ошибок — %1, предупреждений — %2.")
                        .arg(static_cast<qulonglong>(errors))
                        .arg(static_cast<qulonglong>(warnings)));
        constexpr int kMaxShown = 12;
        QStringList shown;
        const int total = static_cast<int>(issues.size());
        for (int i = 0; i < total && i < kMaxShown; ++i) shown << issueLines.at(i);
        if (total > kMaxShown) shown << QStringLiteral("… и ещё %1").arg(total - kMaxShown);
        box.setInformativeText(shown.join(QLatin1Char('\n')));
        box.setDetailedText(qs(formatValidationIssues(issues)));
    }
    box.setStandardButtons(QMessageBox::Ok);
    if (QAbstractButton* ok = box.button(QMessageBox::Ok)) {
        ok->setText(QStringLiteral("ОК"));
        if (auto* okButton = qobject_cast<QPushButton*>(ok)) okButton->setIcon(QIcon());
    }
    box.exec();
}

void MainWindow::optimizeModelAction() {
    if (busyCount_ > 0) return;
    commitPendingEdits();
    if (busyCount_ > 0) return;

    OptimizeDialog dialog(context_->document().model(), this);
    if (dialog.exec() != QDialog::Accepted) return;
    const OptimizeOptions options = dialog.options();

    Model source = context_->document().model();
    beginBusy(QStringLiteral("Оптимизация модели..."));
    auto* watcher = new QFutureWatcher<OptimizeOutcome>(this);
    connect(watcher, &QFutureWatcher<OptimizeOutcome>::finished, this, [this, watcher]() {
        OptimizeOutcome outcome = watcher->result();
        watcher->deleteLater();
        endBusy();
        logDiagnostics(logPanel_, outcome.result.diagnostics);
        if (!outcome.result.ok()) {
            logPanel_->addError(QStringLiteral("Не удалось оптимизировать модель."));
            showDiagnosticsBox(this, QMessageBox::Critical, QStringLiteral("Ошибка оптимизации"),
                               QStringLiteral("Не удалось оптимизировать модель."), firstErrorText(outcome.result.diagnostics),
                               outcome.result.diagnostics);
            return;
        }
        const OptimizationReport report = *outcome.result.value;
        Model optimized = std::move(outcome.model);
        const bool replaced = context_->commit(QStringLiteral("Optimize model"), [&](Model& model) {
            model = std::move(optimized);
            return true;
        });
        if (!replaced) {
            logPanel_->addError(QStringLiteral("Не удалось применить оптимизированную модель к документу."));
            return;
        }
        logPanel_->addSuccess(
            QStringLiteral("Оптимизация завершена: деталей %1 → %2, вершин %3 → %4, треугольников %5 → %6; "
                           "удалено вырожденных треугольников: %7, оптимизировано текстур: %8, удалено текстур: %9.")
                .arg(static_cast<qulonglong>(report.piecesBefore))
                .arg(static_cast<qulonglong>(report.piecesAfter))
                .arg(static_cast<qulonglong>(report.verticesBefore))
                .arg(static_cast<qulonglong>(report.verticesAfter))
                .arg(static_cast<qulonglong>(report.trianglesBefore))
                .arg(static_cast<qulonglong>(report.trianglesAfter))
                .arg(static_cast<qulonglong>(report.degenerateTrianglesRemoved))
                .arg(static_cast<qulonglong>(report.texturesOptimized))
                .arg(static_cast<qulonglong>(report.texturesRemoved)));
        logDiagnostics(logPanel_, report.diagnostics);
        statusBar()->showMessage(QStringLiteral("Оптимизация завершена"), 4000);
    });
    watcher->setFuture(QtConcurrent::run([source = std::move(source), options]() mutable -> OptimizeOutcome {
        OptimizeOutcome outcome;
        try {
            auto result = optimizeModel(source, options);
            if (result.ok()) outcome.model = std::move(source);
            outcome.result = std::move(result);
        } catch (const std::exception& e) {
            outcome.result = Result<OptimizationReport>::failure(std::string("Исключение при оптимизации: ") + e.what());
        } catch (...) {
            outcome.result = Result<OptimizationReport>::failure("Неизвестное исключение при оптимизации.");
        }
        return outcome;
    }));
}

void MainWindow::createSimplifiedLod() {
    if (busyCount_ > 0) return;
    commitPendingEdits();
    if (busyCount_ > 0) return;

    bool ok = false;
    const double ratio = QInputDialog::getDouble(this, QStringLiteral("Создать упрощённый LOD"),
                                                 QStringLiteral("Целевая доля треугольников (0.10–0.95):"), 0.5, 0.10,
                                                 0.95, 2, &ok);
    if (!ok) return;

    QSettings settings;
    const QString name = baseModelName(context_->document().model());
    QString startDir = defaultStartDirectory();
    if (!context_->document().projectPath().empty()) {
        const QString projectDir = QFileInfo(qs(context_->document().projectPath())).absolutePath();
        if (QDir(projectDir).exists()) startDir = projectDir;
    } else {
        startDir = lastDirectory(settings, QStringLiteral("paths/lastLodDir"), startDir);
    }
    const QString suggested = QDir(startDir).filePath(name + QStringLiteral("_lod.s3o"));
    QString selectedFilter;
    QString path = QFileDialog::getSaveFileName(
        this, QStringLiteral("Сохранить упрощённый LOD"), suggested,
        QStringLiteral("Модель S3O (*.s3o);;Проект Recoil Model Editor (*.rmodel)"), &selectedFilter);
    if (path.isEmpty()) return;
    if (QFileInfo(path).suffix().isEmpty()) {
        path += selectedFilter.contains(QStringLiteral("rmodel"), Qt::CaseInsensitive) ? QStringLiteral(".rmodel")
                                                                                       : QStringLiteral(".s3o");
    }
    path = QDir::cleanPath(path);
    settings.setValue(QStringLiteral("paths/lastLodDir"), QFileInfo(path).absolutePath());

    Model source = context_->document().model();
    const std::string targetPath = ss(path);
    const float targetRatio = static_cast<float>(ratio);
    const int percent = qRound(ratio * 100.0);
    beginBusy(QStringLiteral("Создание упрощённого LOD..."));
    auto* watcher = new QFutureWatcher<LodOutcome>(this);
    connect(watcher, &QFutureWatcher<LodOutcome>::finished, this, [this, watcher]() {
        const LodOutcome outcome = watcher->result();
        watcher->deleteLater();
        endBusy();
        logDiagnostics(logPanel_, outcome.diagnostics);
        if (outcome.ok) {
            logPanel_->addSuccess(
                QStringLiteral("Упрощённый LOD (%1%) сохранён: %2 (деталей: %3, треугольников: %4 → %5). "
                               "Текущая модель не изменена.")
                    .arg(outcome.ratioPercent)
                    .arg(QDir::toNativeSeparators(outcome.path))
                    .arg(static_cast<qulonglong>(outcome.pieces))
                    .arg(static_cast<qulonglong>(outcome.trianglesBefore))
                    .arg(static_cast<qulonglong>(outcome.trianglesAfter)));
            statusBar()->showMessage(QStringLiteral("LOD сохранён: %1").arg(QDir::toNativeSeparators(outcome.path)), 5000);
        } else {
            const QString title = QStringLiteral("Ошибка создания LOD");
            logPanel_->addError(QStringLiteral("Не удалось создать упрощённый LOD: %1").arg(QDir::toNativeSeparators(outcome.path)));
            showDiagnosticsBox(this, QMessageBox::Critical, title, QStringLiteral("Не удалось создать упрощённый LOD."),
                               outcome.error, outcome.diagnostics, outcome.error);
        }
    });
    watcher->setFuture(QtConcurrent::run(
        [source = std::move(source), targetRatio, targetPath, percent]() mutable -> LodOutcome {
            LodOutcome outcome;
            outcome.path = qs(targetPath);
            outcome.ratioPercent = percent;
            try {
                std::vector<Diagnostic> buildDiagnostics;
                auto simplified = makeSimplifiedCopy(source, targetRatio, &buildDiagnostics);
                outcome.diagnostics = buildDiagnostics;
                for (const Diagnostic& d : simplified.diagnostics) outcome.diagnostics.push_back(d);
                if (!simplified.ok()) {
                    outcome.error = firstErrorText(simplified.diagnostics);
                    if (outcome.error.isEmpty()) outcome.error = firstErrorText(buildDiagnostics);
                    if (outcome.error.isEmpty()) outcome.error = QStringLiteral("Не удалось построить упрощённую модель.");
                    return outcome;
                }
                Model lod = std::move(*simplified.value);
                const QString suffix = QFileInfo(qs(targetPath)).suffix().toLower();
                Status status;
                if (suffix == QStringLiteral("rmodel")) {
                    status = project::saveProjectFile(lod, targetPath);
                } else {
                    std::vector<Diagnostic> s3oDiagnostics;
                    status = s3o::exportFile(lod, targetPath, &s3oDiagnostics);
                    for (const Diagnostic& d : s3oDiagnostics) outcome.diagnostics.push_back(d);
                }
                for (const Diagnostic& d : status.diagnostics) outcome.diagnostics.push_back(d);
                if (!status.ok()) {
                    outcome.error = firstErrorText(status.diagnostics);
                    if (outcome.error.isEmpty()) outcome.error = QStringLiteral("Не удалось сохранить файл LOD.");
                    return outcome;
                }
                const ModelStats before = computeStats(source);
                const ModelStats after = computeStats(lod);
                outcome.trianglesBefore = before.triangles;
                outcome.trianglesAfter = after.triangles;
                outcome.pieces = after.pieces;
                outcome.ok = true;
            } catch (const std::exception& e) {
                outcome.error = QStringLiteral("Исключение при создании LOD: %1").arg(QString::fromUtf8(e.what()));
                outcome.diagnostics.push_back(Diagnostic::error(ss(outcome.error)));
            } catch (...) {
                outcome.error = QStringLiteral("Неизвестное исключение при создании LOD.");
                outcome.diagnostics.push_back(Diagnostic::error(ss(outcome.error)));
            }
            return outcome;
        }));
}

// ===========================================================================
// Project workflow: unsaved changes, new/open/save, recent, recovery
// ===========================================================================

void MainWindow::clearRecoveryStorage() {
    if (recoveryStore_) recoveryStore_->clearRecovery();
}

void MainWindow::ensureSavedThen(std::function<void()> action) {
    if (!action) return;
    if (busyCount_ > 0) return;
    commitPendingEdits();
    if (busyCount_ > 0) return;
    if (!context_->document().dirty()) {
        action();
        return;
    }

    QMessageBox box(this);
    box.setIcon(QMessageBox::Warning);
    box.setWindowTitle(QStringLiteral("Несохранённые изменения"));
    box.setText(QStringLiteral("Проект был изменён."));
    box.setInformativeText(QStringLiteral("Сохранить изменения перед продолжением?"));
    QPushButton* saveButton = box.addButton(QStringLiteral("Сохранить"), QMessageBox::AcceptRole);
    QPushButton* discardButton = box.addButton(QStringLiteral("Не сохранять"), QMessageBox::DestructiveRole);
    QPushButton* cancelButton = box.addButton(QStringLiteral("Отмена"), QMessageBox::RejectRole);
    box.setDefaultButton(saveButton);
    box.setEscapeButton(cancelButton);
    box.exec();
    const QAbstractButton* clicked = box.clickedButton();
    if (clicked == saveButton) {
        QString path = qs(context_->document().projectPath());
        if (path.isEmpty() && !promptSavePath(&path)) return;
        startSaveProject(path, std::move(action));
    } else if (clicked == discardButton) {
        action();
    }
}

bool MainWindow::promptSavePath(QString* outPath) {
    if (!outPath) return false;
    QSettings settings;
    const QString current = qs(context_->document().projectPath());
    QString startDir;
    if (!current.isEmpty()) {
        const QString dir = QFileInfo(current).absolutePath();
        if (QDir(dir).exists()) startDir = dir;
    }
    if (startDir.isEmpty()) {
        startDir = lastDirectory(settings, QStringLiteral("paths/lastSaveDir"), defaultStartDirectory());
    }
    const QString suggested = QDir(startDir).filePath(baseModelName(context_->document().model()) + QStringLiteral(".rmodel"));
    QString path = QFileDialog::getSaveFileName(this, QStringLiteral("Сохранить проект как"), suggested,
                                                QStringLiteral("Проект Recoil Model Editor (*.rmodel)"));
    if (path.isEmpty()) return false;
    if (QFileInfo(path).suffix().isEmpty()) path += QStringLiteral(".rmodel");
    path = QDir::cleanPath(path);
    settings.setValue(QStringLiteral("paths/lastSaveDir"), QFileInfo(path).absolutePath());
    *outPath = path;
    return true;
}

void MainWindow::newProject() {
    if (busyCount_ > 0) return;
    ensureSavedThen([this]() {
        if (busyCount_ > 0) return;
        performNewProject();
    });
}

void MainWindow::performNewProject() {
    Model model = Model::makeDefault("unit");
    context_->clearSelection();
    context_->document().load(std::move(model), std::string{});
    context_->document().markSaved();
    clearRecoveryStorage();
    viewport_->resetCamera();
    refreshUi();
    logPanel_->addInfo(QStringLiteral("Создан новый проект."));
    statusBar()->showMessage(QStringLiteral("Создан новый проект"), 3500);
}

void MainWindow::openProjectDialog() {
    if (busyCount_ > 0) return;
    ensureSavedThen([this]() {
        if (busyCount_ > 0) return;
        QSettings settings;
        QString startDir = defaultStartDirectory();
        if (!context_->document().projectPath().empty()) {
            const QString dir = QFileInfo(qs(context_->document().projectPath())).absolutePath();
            if (QDir(dir).exists()) startDir = dir;
        } else {
            startDir = lastDirectory(settings, QStringLiteral("paths/lastOpenDir"), startDir);
        }
        const QString path = QFileDialog::getOpenFileName(
            this, QStringLiteral("Открыть проект"), startDir,
            QStringLiteral("Проект Recoil Model Editor (*.rmodel);;Все файлы (*)"));
        if (path.isEmpty()) return;
        settings.setValue(QStringLiteral("paths/lastOpenDir"), QFileInfo(path).absolutePath());
        doOpenProject(QDir::cleanPath(path));
    });
}

void MainWindow::openProjectPath(const QString& path) {
    if (busyCount_ > 0) return;
    ensureSavedThen([this, path]() {
        if (busyCount_ > 0) return;
        doOpenProject(QDir::cleanPath(path));
    });
}

void MainWindow::doOpenProject(const QString& path) {
    if (busyCount_ > 0) return;
    const QString normalized = QDir::cleanPath(path);
    const std::string pathStd = ss(normalized);
    beginBusy(QStringLiteral("Открытие проекта..."));
    auto* watcher = new QFutureWatcher<Result<Model>>(this);
    connect(watcher, &QFutureWatcher<Result<Model>>::finished, this, [this, watcher, normalized]() {
        Result<Model> result = watcher->result();
        watcher->deleteLater();
        endBusy();
        if (!result.ok()) {
            const QString error = firstErrorText(result.diagnostics);
            logPanel_->addError(QStringLiteral("Не удалось открыть проект: %1").arg(QDir::toNativeSeparators(normalized)));
            logDiagnostics(logPanel_, result.diagnostics);
            qWarning().noquote() << QStringLiteral("Не удалось открыть проект %1: %2")
                                        .arg(QDir::toNativeSeparators(normalized), error);
            showDiagnosticsBox(this, QMessageBox::Critical, QStringLiteral("Ошибка открытия"),
                               QStringLiteral("Не удалось открыть проект «%1».").arg(QDir::toNativeSeparators(normalized)),
                               error, result.diagnostics);
            return;
        }
        logDiagnostics(logPanel_, result.diagnostics);
        Model model = std::move(*result.value);
        context_->clearSelection();
        context_->document().load(std::move(model), ss(normalized));
        context_->document().markSaved();
        clearRecoveryStorage();
        if (recentProjects_) {
            recentProjects_->add(ss(normalized));
            recentProjects_->save();
        }
        QSettings settings;
        settings.setValue(QStringLiteral("paths/lastOpenDir"), QFileInfo(normalized).absolutePath());
        viewport_->resetCamera();
        refreshUi();
        logPanel_->addSuccess(QStringLiteral("Проект открыт: %1").arg(QDir::toNativeSeparators(normalized)));
        statusBar()->showMessage(QStringLiteral("Проект открыт"), 3500);
        qInfo().noquote() << QStringLiteral("Открыт проект: %1").arg(QDir::toNativeSeparators(normalized));
    });
    watcher->setFuture(QtConcurrent::run([pathStd]() -> Result<Model> {
        try {
            return project::loadProjectFile(pathStd);
        } catch (const std::exception& e) {
            return Result<Model>::failure(std::string("Исключение при открытии проекта: ") + e.what());
        } catch (...) {
            return Result<Model>::failure("Неизвестное исключение при открытии проекта.");
        }
    }));
}

void MainWindow::saveProject() {
    if (busyCount_ > 0) return;
    commitPendingEdits();
    if (busyCount_ > 0) return;
    QString path = qs(context_->document().projectPath());
    if (path.isEmpty()) {
        if (!promptSavePath(&path)) return;
    }
    startSaveProject(QDir::cleanPath(path), {});
}

void MainWindow::saveProjectAs() {
    if (busyCount_ > 0) return;
    commitPendingEdits();
    if (busyCount_ > 0) return;
    QString path;
    if (!promptSavePath(&path)) return;
    startSaveProject(path, {});
}

void MainWindow::startSaveProject(const QString& path, std::function<void()> onSaved) {
    if (busyCount_ > 0) return;
    if (scriptsPanel_) scriptsPanel_->flushPendingEdits();
    const QString normalized = QDir::cleanPath(path);
    const std::string pathStd = ss(normalized);
    afterSave_ = std::move(onSaved);
    const uint64_t revisionAtStart = context_->document().revision();
    Model modelCopy = context_->document().model();

    beginBusy(QStringLiteral("Сохранение проекта..."));
    auto* watcher = new QFutureWatcher<Status>(this);
    connect(watcher, &QFutureWatcher<Status>::finished, this, [this, watcher, normalized, revisionAtStart]() {
        const Status status = watcher->result();
        watcher->deleteLater();
        endBusy();
        std::function<void()> continuation = std::move(afterSave_);
        afterSave_ = {};
        logDiagnostics(logPanel_, status.diagnostics);
        if (!status.ok()) {
            logPanel_->addError(QStringLiteral("Не удалось сохранить проект: %1").arg(QDir::toNativeSeparators(normalized)));
            showDiagnosticsBox(this, QMessageBox::Critical, QStringLiteral("Ошибка сохранения"),
                               QStringLiteral("Не удалось сохранить проект «%1».").arg(QDir::toNativeSeparators(normalized)),
                               firstErrorText(status.diagnostics), status.diagnostics);
            return;
        }
        Document& doc = context_->document();
        const bool unchanged = doc.revision() == revisionAtStart;
        doc.setProjectPath(ss(normalized));
        if (unchanged) {
            doc.markSaved();
            clearRecoveryStorage();
        }
        if (recentProjects_) {
            recentProjects_->add(ss(normalized));
            recentProjects_->save();
        }
        QSettings settings;
        settings.setValue(QStringLiteral("paths/lastSaveDir"), QFileInfo(normalized).absolutePath());
        refreshUi();
        logPanel_->addSuccess(QStringLiteral("Проект сохранён: %1").arg(QDir::toNativeSeparators(normalized)));
        statusBar()->showMessage(QStringLiteral("Проект сохранён"), 3500);
        if (continuation) continuation();
    });
    watcher->setFuture(QtConcurrent::run([modelCopy = std::move(modelCopy), pathStd]() -> Status {
        try {
            return project::saveProjectFile(modelCopy, pathStd);
        } catch (const std::exception& e) {
            return Status::failure(std::string("Исключение при сохранении: ") + e.what());
        } catch (...) {
            return Status::failure("Неизвестное исключение при сохранении.");
        }
    }));
}

void MainWindow::rebuildRecentMenu() {
    if (!recentMenu_) return;
    recentMenu_->clear();
    QStringList entries;
    if (recentProjects_) {
        recentProjects_->reload();
        const auto& stored = recentProjects_->entries();
        entries.reserve(static_cast<qsizetype>(stored.size()));
        for (const std::string& path : stored) entries << qs(path);
    }
    if (entries.isEmpty()) {
        QAction* none = recentMenu_->addAction(QStringLiteral("Нет недавних проектов"));
        none->setEnabled(false);
    } else {
        for (const QString& path : entries) {
            const QFileInfo info(path);
            QString label = info.fileName().isEmpty() ? path : info.fileName();
            if (!info.exists()) label += QStringLiteral(" (файл не найден)");
            QAction* action = recentMenu_->addAction(escapeMnemonic(label));
            action->setToolTip(QDir::toNativeSeparators(path));
            action->setStatusTip(QStringLiteral("Открыть проект %1").arg(QDir::toNativeSeparators(path)));
            connect(action, &QAction::triggered, this, [this, path]() { openProjectPath(path); });
        }
    }
    recentMenu_->addSeparator();
    QAction* clearAction = recentMenu_->addAction(QStringLiteral("Очистить список"));
    clearAction->setEnabled(!entries.isEmpty());
    connect(clearAction, &QAction::triggered, this, [this]() {
        if (recentProjects_) {
            recentProjects_->clear();
            recentProjects_->save();
        }
        logPanel_->addInfo(QStringLiteral("Список недавних проектов очищен."));
    });
}

void MainWindow::autosaveTick() {
    if (autosaveInFlight_ || busyCount_ > 0) return;
    if (scriptsPanel_) scriptsPanel_->flushPendingEdits();
    const Document& doc = context_->document();
    if (!doc.dirty() || !recoveryStore_) return;
    autosaveInFlight_ = true;
    const std::string directory = recoveryStore_->directory();
    const std::string projectPath = doc.projectPath();
    Model modelCopy = doc.model();
    auto* watcher = new QFutureWatcher<Status>(this);
    connect(watcher, &QFutureWatcher<Status>::finished, this, [this, watcher]() {
        const Status status = watcher->result();
        watcher->deleteLater();
        autosaveInFlight_ = false;
        if (!status.ok()) {
            const QString detail = firstErrorText(status.diagnostics);
            logPanel_->addWarning(QStringLiteral("Не удалось записать аварийное сохранение: %1")
                                      .arg(detail.isEmpty() ? QStringLiteral("неизвестная ошибка") : detail));
            return;
        }
        if (!autosaveNotified_) {
            autosaveNotified_ = true;
            logPanel_->addInfo(QStringLiteral("Создано аварийное сохранение несохранённых изменений (autosave)."));
        }
    });
    watcher->setFuture(QtConcurrent::run([modelCopy = std::move(modelCopy), directory, projectPath]() -> Status {
        try {
            project::RecoveryStore store(directory);
            return store.writeAutosave(modelCopy, projectPath);
        } catch (const std::exception& e) {
            return Status::failure(std::string("Исключение при автосохранении: ") + e.what());
        } catch (...) {
            return Status::failure("Неизвестное исключение при автосохранении.");
        }
    }));
}

void MainWindow::checkRecoveryOnStartup() {
    if (!recoveryStore_) return;
    if (busyCount_ > 0) {
        // A command-line project/import is still running; ask afterwards.
        QTimer::singleShot(300, this, &MainWindow::checkRecoveryOnStartup);
        return;
    }
    std::optional<project::RecoveryInfo> info;
    try {
        info = recoveryStore_->recoveryInfo();
    } catch (...) {
        return;
    }
    if (!info || info->autosavePath.empty()) return;

    QMessageBox box(this);
    box.setIcon(QMessageBox::Warning);
    box.setWindowTitle(QStringLiteral("Восстановление проекта"));
    box.setText(QStringLiteral("Найдено несохранённое аварийное сохранение проекта."));
    QString infoText = QStringLiteral("Модель: %1").arg(info->modelName.empty() ? QStringLiteral("—") : qs(info->modelName));
    if (!info->timestamp.empty()) infoText += QStringLiteral("\nВремя сохранения (UTC): %1").arg(qs(info->timestamp));
    if (!info->originalProjectPath.empty()) {
        infoText += QStringLiteral("\nИсходный проект: %1").arg(QDir::toNativeSeparators(qs(info->originalProjectPath)));
    } else {
        infoText += QStringLiteral("\nИсходный проект: новый (ещё не сохранённый) проект");
    }
    infoText += QStringLiteral("\n\nВосстановить несохранённые изменения?");
    box.setInformativeText(infoText);
    QPushButton* restoreButton = box.addButton(QStringLiteral("Восстановить"), QMessageBox::AcceptRole);
    QPushButton* discardButton = box.addButton(QStringLiteral("Удалить"), QMessageBox::DestructiveRole);
    box.setDefaultButton(restoreButton);
    box.exec();

    const QAbstractButton* clicked = box.clickedButton();
    if (clicked == restoreButton) {
        auto restored = recoveryStore_->loadRecovery();
        if (!restored.ok()) {
            logPanel_->addError(QStringLiteral("Не удалось восстановить аварийное сохранение."));
            logDiagnostics(logPanel_, restored.diagnostics);
            showDiagnosticsBox(this, QMessageBox::Critical, QStringLiteral("Ошибка восстановления"),
                               QStringLiteral("Не удалось загрузить аварийное сохранение."),
                               firstErrorText(restored.diagnostics), restored.diagnostics);
            return;
        }
        logDiagnostics(logPanel_, restored.diagnostics);
        Model model = std::move(*restored.value);
        context_->clearSelection();
        context_->document().load(std::move(model), info->originalProjectPath);
        context_->document().markDirty(true);
        viewport_->resetCamera();
        refreshUi();
        const QString source = info->originalProjectPath.empty()
                                   ? QStringLiteral("новый проект")
                                   : QStringLiteral("исходный путь: %1")
                                         .arg(QDir::toNativeSeparators(qs(info->originalProjectPath)));
        logPanel_->addInfo(QStringLiteral("Проект восстановлен из аварийного сохранения (%1).").arg(source));
        statusBar()->showMessage(QStringLiteral("Проект восстановлен из аварийного сохранения"), 5000);
    } else if (clicked == discardButton) {
        if (recoveryStore_->clearRecovery()) {
            logPanel_->addInfo(QStringLiteral("Аварийное сохранение удалено."));
        } else {
            logPanel_->addWarning(QStringLiteral("Не удалось удалить файл аварийного сохранения."));
        }
    }
    // Closing the dialog without choosing keeps the recovery file for next time.
}

// ===========================================================================
// Import / export
// ===========================================================================

bool MainWindow::openPath(const QString& rawPath) {
    if (busyCount_ > 0) return false;
    const QString trimmed = rawPath.trimmed();
    if (trimmed.isEmpty()) return false;
    const QString path = QDir::cleanPath(trimmed);
    const QFileInfo info(path);
    const QString suffix = info.suffix().toLower();
    if (suffix == QStringLiteral("rmodel")) {
        openProjectPath(path);
        return true;
    }
    if (isImportExtensionSupported(ss(path))) {
        ensureSavedThen([this, path]() {
            if (busyCount_ > 0) return;
            startImport(path, ImportOptions{});
        });
        return true;
    }
    const QString message = QStringLiteral("Неподдерживаемый формат файла: %1").arg(QDir::toNativeSeparators(path));
    logPanel_->addError(message);
    statusBar()->showMessage(message, 6000);
    qWarning().noquote() << message;
    return false;
}

void MainWindow::startImport(const QString& rawPath, const ImportOptions& options) {
    if (busyCount_ > 0) return;
    const QString path = QDir::cleanPath(rawPath);
    const std::string pathStd = ss(path);
    const QString displayName = QFileInfo(path).fileName();
    beginBusy(QStringLiteral("Импорт модели..."));
    auto* watcher = new QFutureWatcher<Result<Model>>(this);
    connect(watcher, &QFutureWatcher<Result<Model>>::finished, this, [this, watcher, path, displayName]() {
        Result<Model> result = watcher->result();
        watcher->deleteLater();
        endBusy();
        if (!result.ok()) {
            const QString error = firstErrorText(result.diagnostics);
            logPanel_->addError(QStringLiteral("Не удалось импортировать модель: %1").arg(QDir::toNativeSeparators(path)));
            logDiagnostics(logPanel_, result.diagnostics);
            qWarning().noquote() << QStringLiteral("Не удалось импортировать модель %1: %2")
                                        .arg(QDir::toNativeSeparators(path), error);
            showDiagnosticsBox(this, QMessageBox::Critical, QStringLiteral("Ошибка импорта"),
                               QStringLiteral("Не удалось импортировать модель «%1».").arg(displayName), error,
                               result.diagnostics);
            return;
        }
        logDiagnostics(logPanel_, result.diagnostics);
        Model model = std::move(*result.value);
        if (model.name.empty()) model.name = ss(QFileInfo(path).completeBaseName());
        context_->clearSelection();
        context_->document().load(std::move(model), std::string{});
        context_->document().markDirty(true);
        clearRecoveryStorage();
        viewport_->resetCamera();
        refreshUi();
        const ModelStats stats = computeStats(context_->document().model());
        logPanel_->addSuccess(QStringLiteral("Модель импортирована: %1 (деталей: %2, треугольников: %3).")
                                  .arg(displayName)
                                  .arg(static_cast<qulonglong>(stats.pieces))
                                  .arg(static_cast<qulonglong>(stats.triangles)));
        statusBar()->showMessage(QStringLiteral("Импорт завершён: %1").arg(displayName), 4500);
        qInfo().noquote() << QStringLiteral("Импортирована модель: %1 (деталей: %2, треугольников: %3)")
                                 .arg(QDir::toNativeSeparators(path))
                                 .arg(static_cast<qulonglong>(stats.pieces))
                                 .arg(static_cast<qulonglong>(stats.triangles));
    });
    watcher->setFuture(QtConcurrent::run([pathStd, options]() -> Result<Model> {
        try {
            return importModelFile(pathStd, options);
        } catch (const std::exception& e) {
            return Result<Model>::failure(std::string("Исключение при импорте: ") + e.what());
        } catch (...) {
            return Result<Model>::failure("Неизвестное исключение при импорте.");
        }
    }));
}

void MainWindow::importModel() {
    if (busyCount_ > 0) return;
    ensureSavedThen([this]() {
        if (busyCount_ > 0) return;
        QSettings settings;
        const QString startDir = lastDirectory(settings, QStringLiteral("paths/lastImportDir"), defaultStartDirectory());
        const QString filter = QStringLiteral(
            "Все поддерживаемые форматы (*.obj *.fbx *.stl *.s3o *.gltf *.glb *.dae);;"
            "Wavefront OBJ (*.obj);;FBX (*.fbx);;STL (*.stl);;S3O (*.s3o);;glTF (*.gltf *.glb);;"
            "Collada (*.dae);;Все файлы (*)");
        const QString path = QFileDialog::getOpenFileName(this, QStringLiteral("Импорт модели"), startDir, filter);
        if (path.isEmpty()) return;
        settings.setValue(QStringLiteral("paths/lastImportDir"), QFileInfo(path).absolutePath());

        ImportDialog dialog(path, this);
        if (dialog.exec() != QDialog::Accepted) return;
        startImport(path, dialog.options());
    });
}

void MainWindow::exportS3O() {
    if (busyCount_ > 0) return;
    commitPendingEdits();
    if (busyCount_ > 0) return;

    const Model& currentModel = context_->document().model();
    QDialog textureDialog(this);
    textureDialog.setWindowTitle(QStringLiteral("Экспорт S3O"));
    auto* textureLayout = new QVBoxLayout(&textureDialog);
    auto* textureLabel = new QLabel(
        QStringLiteral("Настройки текстур, записываемых рядом с файлом S3O (и ссылок в заголовке):"), &textureDialog);
    textureLabel->setWordWrap(true);
    textureLayout->addWidget(textureLabel);
    auto* textureOptions = new TextureExportOptionsWidget(&textureDialog);
    textureOptions->setObjectName(QStringLiteral("rmeS3OExportTextureOptions"));
    TextureExportOptions initialOptions;
    initialOptions.format = currentModel.exportSettings.textureFormat;
    initialOptions.colorDepth = currentModel.exportSettings.textureColorDepth;
    initialOptions.preserveAlpha = currentModel.exportSettings.texturePreserveAlpha;
    initialOptions.rleCompression = currentModel.exportSettings.textureRleCompression;
    textureOptions->setOptions(initialOptions);
    textureOptions->setConvertOnExport(currentModel.exportSettings.textureConvertOnExport);
    textureLayout->addWidget(textureOptions);
    auto* writeTexturesCheck = new QCheckBox(
        QStringLiteral("Записывать файлы текстур рядом с S3O"), &textureDialog);
    writeTexturesCheck->setObjectName(QStringLiteral("rmeS3OExportWriteTextures"));
    writeTexturesCheck->setChecked(currentModel.exportSettings.exportTextures);
    writeTexturesCheck->setToolTip(
        QStringLiteral("Если выключено, экспортируется только бинарный S3O без файлов текстур."));
    textureLayout->addWidget(writeTexturesCheck);
    auto* textureButtons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &textureDialog);
    textureButtons->button(QDialogButtonBox::Ok)->setText(QStringLiteral("Продолжить"));
    textureButtons->button(QDialogButtonBox::Cancel)->setText(QStringLiteral("Отмена"));
    connect(textureButtons, &QDialogButtonBox::accepted, &textureDialog, &QDialog::accept);
    connect(textureButtons, &QDialogButtonBox::rejected, &textureDialog, &QDialog::reject);
    textureLayout->addWidget(textureButtons);
    if (textureDialog.exec() != QDialog::Accepted) return;

    QSettings settings;
    const QString name = baseModelName(context_->document().model());
    QString startDir = defaultStartDirectory();
    if (!context_->document().projectPath().empty()) {
        const QString dir = QFileInfo(qs(context_->document().projectPath())).absolutePath();
        if (QDir(dir).exists()) startDir = dir;
    } else {
        startDir = lastDirectory(settings, QStringLiteral("paths/lastExportDir"), startDir);
    }
    const QString suggested = QDir(startDir).filePath(name + QStringLiteral(".s3o"));
    QString path = QFileDialog::getSaveFileName(this, QStringLiteral("Экспорт S3O"), suggested,
                                                QStringLiteral("Модель S3O (*.s3o);;Все файлы (*)"));
    if (path.isEmpty()) return;
    if (QFileInfo(path).suffix().isEmpty()) path += QStringLiteral(".s3o");
    path = QDir::cleanPath(path);
    settings.setValue(QStringLiteral("paths/lastExportDir"), QFileInfo(path).absolutePath());

    Model modelCopy = context_->document().model();
    const TextureExportOptions chosenOptions = textureOptions->options();
    modelCopy.exportSettings.textureFormat = chosenOptions.format;
    modelCopy.exportSettings.textureColorDepth = chosenOptions.colorDepth;
    modelCopy.exportSettings.texturePreserveAlpha = chosenOptions.preserveAlpha;
    modelCopy.exportSettings.textureRleCompression = chosenOptions.rleCompression;
    modelCopy.exportSettings.textureConvertOnExport = textureOptions->convertOnExport();
    modelCopy.exportSettings.exportTextures = writeTexturesCheck->isChecked();
    auto modelPtr = std::make_shared<const Model>(std::move(modelCopy));
    const std::string pathStd = ss(path);
    beginBusy(QStringLiteral("Экспорт S3O..."));
    auto* watcher = new QFutureWatcher<Result<PackageExportResult>>(this);
    connect(watcher, &QFutureWatcher<Result<PackageExportResult>>::finished, this, [this, watcher, path]() {
        Result<PackageExportResult> result = watcher->result();
        watcher->deleteLater();
        endBusy();
        logDiagnostics(logPanel_, result.diagnostics);
        if (result.ok() && result.diagnostics.empty() && result.value) {
            logDiagnostics(logPanel_, result.value->diagnostics);
        }
        if (result.ok()) {
            if (result.value) {
                for (const std::string& file : result.value->filesWritten) {
                    logPanel_->addInfo(QStringLiteral("Записан файл: %1").arg(QDir::toNativeSeparators(qs(file))));
                }
            }
            logPanel_->addSuccess(QStringLiteral("S3O экспортирован: %1").arg(QDir::toNativeSeparators(path)));
            statusBar()->showMessage(QStringLiteral("S3O экспортирован: %1").arg(QDir::toNativeSeparators(path)), 5000);
        } else {
            logPanel_->addError(QStringLiteral("Не удалось экспортировать S3O: %1").arg(QDir::toNativeSeparators(path)));
            showDiagnosticsBox(this, QMessageBox::Critical, QStringLiteral("Ошибка экспорта S3O"),
                               QStringLiteral("Не удалось экспортировать S3O «%1».").arg(QDir::toNativeSeparators(path)),
                               firstErrorText(result.diagnostics), result.diagnostics);
        }
    });
    watcher->setFuture(QtConcurrent::run([modelPtr, pathStd]() -> Result<PackageExportResult> {
        try {
            return exportS3OToFile(*modelPtr, pathStd);
        } catch (const std::exception& e) {
            return Result<PackageExportResult>::failure(std::string("Исключение при экспорте S3O: ") + e.what());
        } catch (...) {
            return Result<PackageExportResult>::failure("Неизвестное исключение при экспорте S3O.");
        }
    }));
}

void MainWindow::exportPackage() {
    if (busyCount_ > 0) return;
    commitPendingEdits();
    if (busyCount_ > 0) return;

    ExportDialog dialog(context_->document().model(), this);
    if (dialog.exec() != QDialog::Accepted) return;
    const ExportSettings exportSettings = dialog.settings();
    const bool exportScripts = dialog.exportScripts();
    const bool overwrite = dialog.overwriteExistingScripts();

    Model modelCopy = context_->document().model();
    modelCopy.exportSettings = exportSettings;

    PackageExportOptions options;
    options.outputDirectory = exportSettings.outputDirectory;
    options.overwriteExistingScripts = overwrite;
    options.overwriteModelAndTextures = true;
    options.exportScripts = exportScripts;
    options.exportTextures = exportSettings.exportTextures;

    auto modelPtr = std::make_shared<const Model>(std::move(modelCopy));
    startPackageExport(modelPtr, options, overwrite, dialog.existingLuaFiles(), exportScripts);
}

void MainWindow::startPackageExport(const std::shared_ptr<const Model>& modelPtr, const PackageExportOptions& options,
                                    bool overwriteConfirmed, const std::vector<std::string>& existingLua,
                                    bool exportScripts) {
    if (busyCount_ > 0 || !modelPtr) return;
    beginBusy(QStringLiteral("Экспорт полного пакета Recoil..."));
    auto* watcher = new QFutureWatcher<Result<PackageExportResult>>(this);
    connect(watcher, &QFutureWatcher<Result<PackageExportResult>>::finished, this,
            [this, watcher, modelPtr, options, overwriteConfirmed, existingLua, exportScripts]() {
                Result<PackageExportResult> result = watcher->result();
                watcher->deleteLater();
                endBusy();
                logDiagnostics(logPanel_, result.diagnostics);
                if (result.ok() && result.diagnostics.empty() && result.value) {
                    logDiagnostics(logPanel_, result.value->diagnostics);
                }
                const QString outputDirDisplay = QDir::toNativeSeparators(qs(options.outputDirectory));
                if (result.ok()) {
                    logPanel_->addSuccess(QStringLiteral("Полный пакет Recoil экспортирован в %1.").arg(outputDirDisplay));
                    if (result.value) {
                        for (const std::string& file : result.value->filesWritten) {
                            logPanel_->addInfo(QStringLiteral("Записан файл: %1").arg(QDir::toNativeSeparators(qs(file))));
                        }
                        logPanel_->addInfo(QStringLiteral("Всего файлов записано: %1.")
                                               .arg(static_cast<qulonglong>(result.value->filesWritten.size())));
                    }
                    statusBar()->showMessage(QStringLiteral("Пакет Recoil экспортирован"), 5000);
                    return;
                }

                logPanel_->addError(QStringLiteral("Не удалось экспортировать пакет Recoil в %1.").arg(outputDirDisplay));
                const bool maybeScriptConflict =
                    exportScripts && !overwriteConfirmed &&
                    (!existingLua.empty() || looksLikeScriptOverwriteConflict(result.diagnostics));
                if (maybeScriptConflict) {
                    const QString details = diagnosticsPlainText(result.diagnostics);
                    QStringList existing;
                    constexpr size_t kMaxListed = 12;
                    for (size_t i = 0; i < existingLua.size() && i < kMaxListed; ++i) existing << qs(existingLua[i]);
                    QMessageBox question(this);
                    question.setIcon(QMessageBox::Question);
                    question.setWindowTitle(QStringLiteral("Перезапись существующих Lua-скриптов"));
                    question.setText(QStringLiteral("Перезаписать существующие Lua-скрипты?"));
                    QString infoText = QStringLiteral(
                        "Экспорт не выполнен, так как в папке вывода уже есть Lua-скрипты. "
                        "Перезапись возможна только с вашего явного подтверждения.");
                    if (!existing.isEmpty()) {
                        infoText += QStringLiteral("\n\nСуществующие файлы: %1").arg(existing.join(QStringLiteral(", ")));
                    }
                    if (static_cast<qsizetype>(existingLua.size()) > existing.size()) {
                        infoText += QStringLiteral(" … и ещё %1")
                                        .arg(static_cast<qulonglong>(static_cast<qsizetype>(existingLua.size()) - existing.size()));
                    }
                    question.setInformativeText(infoText);
                    if (!details.isEmpty()) question.setDetailedText(details);
                    QPushButton* overwriteButton = question.addButton(QStringLiteral("Перезаписать"), QMessageBox::AcceptRole);
                    QPushButton* cancelButton = question.addButton(QStringLiteral("Отмена"), QMessageBox::RejectRole);
                    question.setDefaultButton(cancelButton);
                    question.setEscapeButton(cancelButton);
                    question.exec();
                    if (question.clickedButton() == overwriteButton) {
                        // The exporter also honors exportSettings.useExistingScripts,
                        // so clear it in a fresh model copy for the confirmed retry.
                        Model retryModel = *modelPtr;
                        retryModel.exportSettings.useExistingScripts = false;
                        auto retryModelPtr = std::make_shared<const Model>(std::move(retryModel));
                        PackageExportOptions retryOptions = options;
                        retryOptions.overwriteExistingScripts = true;
                        logPanel_->addWarning(
                            QStringLiteral("Пользователь подтвердил перезапись существующих Lua-скриптов; выполняется повторный экспорт..."));
                        startPackageExport(retryModelPtr, retryOptions, true, existingLua, exportScripts);
                        return;
                    }
                }
                showDiagnosticsBox(
                    this, QMessageBox::Critical, QStringLiteral("Ошибка экспорта пакета"),
                    QStringLiteral("Не удалось экспортировать полный пакет Recoil в «%1».").arg(outputDirDisplay),
                    firstErrorText(result.diagnostics), result.diagnostics);
            });
    const std::shared_ptr<const Model> sharedModel = modelPtr;
    watcher->setFuture(QtConcurrent::run([sharedModel, options]() -> Result<PackageExportResult> {
        try {
            return exportFullPackage(*sharedModel, options);
        } catch (const std::exception& e) {
            return Result<PackageExportResult>::failure(std::string("Исключение при экспорте пакета: ") + e.what());
        } catch (...) {
            return Result<PackageExportResult>::failure("Неизвестное исключение при экспорте пакета.");
        }
    }));
}

// ===========================================================================
// Window close
// ===========================================================================

void MainWindow::closeEvent(QCloseEvent* event) {
    if (scriptWorkspaceExpanded_) setScriptWorkspaceExpanded(false);
    commitPendingEdits();
    if (busyCount_ > 0) {
        event->ignore();
        statusBar()->showMessage(QStringLiteral("Дождитесь завершения фоновой операции"), 3000);
        return;
    }
    if (!context_->document().dirty()) {
        clearRecoveryStorage();
        saveWindowSettings();
        prepareDetachedWindowForClose();
        event->accept();
        return;
    }

    QMessageBox box(this);
    box.setIcon(QMessageBox::Warning);
    box.setWindowTitle(QStringLiteral("Несохранённые изменения"));
    box.setText(QStringLiteral("Проект был изменён."));
    box.setInformativeText(QStringLiteral("Сохранить изменения перед выходом?"));
    QPushButton* saveButton = box.addButton(QStringLiteral("Сохранить"), QMessageBox::AcceptRole);
    QPushButton* discardButton = box.addButton(QStringLiteral("Не сохранять"), QMessageBox::DestructiveRole);
    QPushButton* cancelButton = box.addButton(QStringLiteral("Отмена"), QMessageBox::RejectRole);
    box.setDefaultButton(saveButton);
    box.setEscapeButton(cancelButton);
    box.exec();
    const QAbstractButton* clicked = box.clickedButton();
    if (clicked == saveButton) {
        event->ignore();
        QString path = qs(context_->document().projectPath());
        if (path.isEmpty() && !promptSavePath(&path)) return;
        startSaveProject(path, [this]() { close(); });
        return;
    }
    if (clicked == discardButton) {
        clearRecoveryStorage();
        saveWindowSettings();
        prepareDetachedWindowForClose();
        event->accept();
        return;
    }
    event->ignore();
}

} // namespace rme::ui
