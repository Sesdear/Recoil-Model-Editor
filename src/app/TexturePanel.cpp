#include "app/TexturePanel.h"

#include "app/CollapsibleSection.h"
#include "app/CreateTextureDialog.h"
#include "app/TexturePreviewWidget.h"
#include "app/TextureExportOptionsWidget.h"
#include "app/TextureSlotEditor.h"
#include "app/TextureUiUtils.h"
#include "app/UvPreviewWidget.h"
#include "core/Geometry.h"
#include "materials/Texture.h"
#include "materials/TextureEditing.h"

#include <QAbstractItemView>
#include <QAction>
#include <QCheckBox>
#include <QColor>
#include <QColorDialog>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QDrag>
#include <QEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QFutureWatcher>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QImage>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLineF>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QPair>
#include <QPointF>
#include <QPointer>
#include <QPixmap>
#include <QPushButton>
#include <QResizeEvent>
#include <QSaveFile>
#include <QScrollBar>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QSizePolicy>
#include <QSpinBox>
#include <QStringList>
#include <QTabWidget>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QVector>
#include <QtConcurrent/QtConcurrentRun>

#include <unordered_map>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace rme::ui {

namespace {

constexpr size_t kMaxUvTriangles = 200000;

QString diagnosticsText(const std::vector<Diagnostic>& diags) {
    QStringList lines;
    lines.reserve(static_cast<qsizetype>(diags.size()));
    for (const Diagnostic& d : diags) {
        QString prefix;
        switch (d.severity) {
            case Severity::Info: prefix = QStringLiteral("Инфо"); break;
            case Severity::Warning: prefix = QStringLiteral("Предупреждение"); break;
            case Severity::Error: prefix = QStringLiteral("Ошибка"); break;
        }
        lines << QStringLiteral("[%1] %2").arg(prefix, QString::fromStdString(d.message));
    }
    return lines.join(QStringLiteral("\n"));
}

bool hasNotableDiagnostics(const std::vector<Diagnostic>& diags) {
    for (const Diagnostic& d : diags) {
        if (d.severity != Severity::Info) return true;
    }
    return false;
}

QString firstErrorMessage(const std::vector<Diagnostic>& diags) {
    for (const Diagnostic& d : diags) {
        if (d.severity == Severity::Error) return QString::fromStdString(d.message);
    }
    if (!diags.empty()) return QString::fromStdString(diags.back().message);
    return QStringLiteral("неизвестная ошибка");
}

QString withDiagnostics(const QString& heading, const std::vector<Diagnostic>& diags) {
    const QString details = diagnosticsText(diags);
    return details.isEmpty() ? heading : heading + QStringLiteral("\n\n") + details;
}

uint64_t textureDataHash(const std::vector<uint8_t>& data) {
    uint64_t hash = 1469598103934665603ull; // FNV-1a
    for (const uint8_t byte : data) {
        hash ^= byte;
        hash *= 1099511628211ull;
    }
    return hash;
}

QString sanitizeAssetName(const QString& raw) {
    QString out;
    out.reserve(raw.size());
    for (const QChar ch : raw) {
        if (ch.isLetterOrNumber() || ch == QLatin1Char('.') || ch == QLatin1Char('_') || ch == QLatin1Char('-')) {
            out.append(ch);
        } else {
            out.append(QLatin1Char('_'));
        }
    }
    while (out.contains(QStringLiteral("__"))) out.replace(QStringLiteral("__"), QStringLiteral("_"));
    while (out.startsWith(QLatin1Char('_'))) out.remove(0, 1);
    if (out.isEmpty() || out == QStringLiteral(".") || out == QStringLiteral("..")) out = QStringLiteral("texture.png");
    return out;
}

bool textureNameExists(const Model& model, const std::string& name) {
    for (const TextureAsset& t : model.textures) {
        if (t.name == name) return true;
    }
    return false;
}

std::string uniqueTextureName(const Model& model, const std::string& base) {
    if (!textureNameExists(model, base)) return base;
    std::string stem = base;
    std::string extension;
    const size_t dot = base.rfind('.');
    if (dot != std::string::npos && dot > 0) {
        stem = base.substr(0, dot);
        extension = base.substr(dot);
    }
    for (int suffix = 2;; ++suffix) {
        std::string candidate = stem + "_" + std::to_string(suffix) + extension;
        if (!textureNameExists(model, candidate)) return candidate;
    }
}

QColor diffuseToQColor(const Vec3& diffuse) {
    const auto channel = [](float v) { return std::clamp(v, 0.0f, 1.0f); };
    return QColor::fromRgbF(channel(diffuse.r), channel(diffuse.g), channel(diffuse.b));
}

void configureCombo(QComboBox* combo) {
    combo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    combo->setMinimumContentsLength(10);
    combo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
}

QString textureFormatDisplay(const TextureAsset& asset) {
    std::string format = asset.format;
    if (format.empty()) {
        QString path = QString::fromStdString(asset.originalPath);
        if (path.isEmpty()) path = QString::fromStdString(asset.name);
        format = QFileInfo(path).suffix().toLower().toStdString();
    }
    if (format.empty()) return QStringLiteral("—");
    return QString::fromStdString(format).toUpper();
}

} // namespace

/// Project texture list that exports the selected asset name through the
/// slot editor MIME type so it can be dropped onto Texture1/Texture2.
class TextureTreeWidget : public QTreeWidget {
public:
    explicit TextureTreeWidget(QWidget* parent = nullptr) : QTreeWidget(parent) {
        // The viewport width changes when the dock is resized or when the
        // vertical scrollbar appears; both affect how many columns fit.
        viewport()->installEventFilter(this);
    }

    /// Hides the least important columns until the remaining ones fit the
    /// viewport, and brings them back when the panel gets wider. Item data for
    /// hidden columns is untouched.
    void updateAdaptiveColumns() {
        if (updatingColumns_ || header() == nullptr || columnCount() < 6) return;
        updatingColumns_ = true;

        // Fractional font metrics at non-integer DPI scale factors can make the
        // real header a few pixels longer than the estimates below; keep a
        // safety gap so the horizontal scrollbar never appears.
        constexpr int kColumnSafetyMargin = 8;
        const int available = std::max(0, viewport()->width() - kColumnSafetyMargin);
        // Column 0 stretches and elides its text, so it only needs a usable
        // minimum instead of its full content width.
        constexpr int kNameColumnMinimum = 90;
        int cost[6] = {};
        int total = 0;
        for (int column = 0; column < 6; ++column) {
            if (column == 0) {
                cost[column] = kNameColumnMinimum;
            } else {
                // sizeHintForColumn() does not depend on the section being
                // visible, so hidden columns still get a correct estimate.
                const QString headerText = headerItem() ? headerItem()->text(column) : QString();
                const int headerWidth = header()->fontMetrics().horizontalAdvance(headerText) + 24;
                const int contentWidth = std::max(sizeHintForColumn(column), headerWidth);
                cost[column] = std::max(header()->sectionSizeHint(column), contentWidth) + 2;
            }
            total += cost[column];
        }

        // Secondary columns are dropped first: Alpha, Size, Format, Resolution.
        // Texture (0) and Assignment (5) always stay visible.
        static constexpr int kHideOrder[] = {4, 3, 2, 1};
        int hideCount = 0;
        while (total > available && hideCount < 4) {
            total -= cost[kHideOrder[hideCount]];
            ++hideCount;
        }

        for (int column = 0; column < 6; ++column) {
            bool hidden = false;
            for (int i = 0; i < hideCount; ++i) {
                if (kHideOrder[i] == column) {
                    hidden = true;
                    break;
                }
            }
            if (header()->isSectionHidden(column) != hidden) header()->setSectionHidden(column, hidden);
        }
        updatingColumns_ = false;
    }

protected:
    QMimeData* mimeData(const QList<QTreeWidgetItem*>& items) const override {
        if (items.isEmpty()) return nullptr;
        const QString name = items.first()->data(0, Qt::UserRole).toString();
        if (name.isEmpty()) return nullptr;
        auto* mime = new QMimeData;
        mime->setData(QString::fromLatin1(TextureSlotEditor::mimeType()), name.toUtf8());
        return mime;
    }

    void resizeEvent(QResizeEvent* event) override {
        QTreeWidget::resizeEvent(event);
        updateAdaptiveColumns();
    }

    void showEvent(QShowEvent* event) override {
        QTreeWidget::showEvent(event);
        updateAdaptiveColumns();
    }

    void changeEvent(QEvent* event) override {
        QTreeWidget::changeEvent(event);
        if (event->type() == QEvent::FontChange || event->type() == QEvent::StyleChange) {
            updateAdaptiveColumns();
        }
    }

    bool eventFilter(QObject* watched, QEvent* event) override {
        if (watched == viewport() && event->type() == QEvent::Resize) updateAdaptiveColumns();
        return QTreeWidget::eventFilter(watched, event);
    }

private:
    bool updatingColumns_ = false;
};

/// Material list that never scrolls horizontally: long rows are elided by the
/// view's text elide mode instead.
class MaterialListWidget : public QListWidget {
public:
    using QListWidget::QListWidget;

protected:
    void updateGeometries() override {
        QListWidget::updateGeometries();
        // QListView still computes a horizontal range from the full item text
        // even when the scrollbar is disabled; keep it at zero so the list
        // cannot be scrolled sideways and the elided text stays in place.
        if (horizontalScrollBar()->maximum() != 0) horizontalScrollBar()->setRange(0, 0);
    }
};

struct TextureAtlasJob {
    Model model;
    Result<AtlasBuildResult> result;
};

struct TextureOptimizeJob {
    Result<TextureAsset> result;
    int index = -1;
    std::string oldName;
    int maxDimension = 0;
    uint32_t beforeWidth = 0;
    uint32_t beforeHeight = 0;
};

struct TexturePanel::Impl : public QObject {
    Impl(TexturePanel* panel, EditorContext* context) : QObject(panel), q(panel), ctx(context) {}

    TexturePanel* q = nullptr;
    EditorContext* ctx = nullptr;
    bool refreshing = false;

    // Collapsible sections
    CollapsibleSection* slotsSection = nullptr;
    CollapsibleSection* texturesSection = nullptr;
    CollapsibleSection* texture2Section = nullptr;
    CollapsibleSection* previewSection = nullptr;
    CollapsibleSection* teamColorSection = nullptr;
    CollapsibleSection* materialsSection = nullptr;

    // S3O slots
    TextureSlotEditor* texture1Editor = nullptr;
    TextureSlotEditor* texture2Editor = nullptr;
    QPushButton* swapSlotsButton = nullptr;
    QLabel* s3oWarning = nullptr;

    // Texture assets
    TextureTreeWidget* textureTree = nullptr;
    QPushButton* createButton = nullptr;
    QPushButton* importButton = nullptr;
    QPushButton* deleteButton = nullptr;
    QPushButton* exportButton = nullptr;
    QPushButton* optimizeButton = nullptr;
    int selectedTexture = -1;
    std::string selectedTextureName;

    // Decoded image cache shared by previews, thumbnails and slot previews.
    // Entries are validated by encoded size plus a content hash whenever the
    // document revision changed, so undo/redo and in-place asset replacement
    // can never serve stale pixels.
    struct DecodedTexture {
        bool attempted = false;
        bool valid = false;
        size_t dataSize = 0;
        uint64_t dataHash = 0;
        uint64_t revision = 0;
        TextureImage image;
        QString error;
    };
    struct ThumbnailEntry {
        QImage image;
        uint64_t dataHash = 0;
    };
    std::unordered_map<std::string, DecodedTexture> decodedCache;
    std::unordered_map<std::string, ThumbnailEntry> thumbnailCache;

    // Preview
    QTabWidget* previewTabs = nullptr;
    QComboBox* previewSourceCombo = nullptr;
    QComboBox* previewModeCombo = nullptr;
    TexturePreviewWidget* texturePreview = nullptr;
    QCheckBox* checkerCheck = nullptr;
    QPushButton* fitButton = nullptr;
    QPushButton* originalSizeButton = nullptr;
    QPushButton* detachButton = nullptr;
    QLabel* pixelLabel = nullptr;
    QLabel* previewMessage = nullptr;
    QPointer<QDialog> detachedPreviewDialog;
    QPointer<TexturePreviewWidget> detachedPreview;
    QImage originalImage;
    QString previewError;

    // Team color
    QComboBox* teamColorCombo = nullptr;
    QPushButton* teamColorButton = nullptr;
    QLabel* teamColorStatus = nullptr;
    QLabel* teamColorWarning = nullptr;
    QPushButton* disableTeamColorButton = nullptr;
    QPushButton* clearTeamColorButton = nullptr;
    QPushButton* fullTeamColorButton = nullptr;
    QPushButton* invertTeamColorButton = nullptr;
    QPushButton* importMaskButton = nullptr;
    QPushButton* exportMaskButton = nullptr;
    QPushButton* viewMaskButton = nullptr;
    QColor teamColor{64, 160, 64};

    // Texture2 generation
    QLineEdit* texture2NameEdit = nullptr;
    QComboBox* texture2SizeCombo = nullptr;
    QSpinBox* texture2WidthSpin = nullptr;
    QSpinBox* texture2HeightSpin = nullptr;
    QComboBox* texture2FormatCombo = nullptr;
    QSpinBox* texture2RSpin = nullptr;
    QSpinBox* texture2GSpin = nullptr;
    QSpinBox* texture2BSpin = nullptr;
    QSpinBox* texture2ASpin = nullptr;
    QComboBox* texture2PresetCombo = nullptr;
    QLabel* texture2PresetLabel = nullptr;
    QLineEdit* texture2FolderEdit = nullptr;
    QPushButton* texture2FolderButton = nullptr;
    QPushButton* texture2GenerateButton = nullptr;
    bool texture2Initialized = false;
    QString texture2LastAutoName;
    QString texture2FolderProjectPath;
    QString texture2AutoFolder;

    // UV layout
    UvPreviewWidget* uvPreview = nullptr;
    QLabel* uvInfoLabel = nullptr;
    QPushButton* uvFitButton = nullptr;
    bool uvCacheValid = false;
    uint64_t uvCacheRevision = std::numeric_limits<uint64_t>::max();
    std::vector<PieceId> uvCacheSelection;
    PieceId uvCacheActive = kInvalidPiece;

    // Materials
    QListWidget* materialList = nullptr;
    QLineEdit* materialNameEdit = nullptr;
    QComboBox* materialColorCombo = nullptr;
    QComboBox* materialOtherCombo = nullptr;
    QPushButton* diffuseButton = nullptr;
    QDoubleSpinBox* opacitySpin = nullptr;
    QPushButton* assignButton = nullptr;
    QPushButton* addMaterialButton = nullptr;
    QPushButton* removeMaterialButton = nullptr;
    int selectedMaterial = -1;

    // Atlas / background jobs
    QPushButton* atlasButton = nullptr;
    TexturePreviewWidget* atlasPreview = nullptr;
    QLabel* atlasStatus = nullptr;
    uint64_t atlasPreviewRevision = std::numeric_limits<uint64_t>::max();
    bool busy = false;
    QPointer<QFutureWatcher<TextureAtlasJob>> atlasWatcher;
    QPointer<QFutureWatcher<TextureOptimizeJob>> optimizeWatcher;

    void buildUi();
    void refresh();

    // S3O slots
    QString slotValue(int which) const;
    void refreshSlotEditors(const Model& model);
    void assignSlot(int which, const std::string& value, const QString& label);
    void onSlotValueCommitted(int which, const QString& value);
    void onSlotTextureChosen(int which, const QString& name);
    void onSlotBrowse(int which);
    void onSlotReload(int which);
    void onSwapSlots();

    // Texture assets
    const DecodedTexture& decodedTexture(const TextureAsset& asset);
    QImage thumbnailFor(const TextureAsset& asset);
    void syncTextureSelection(const Model& model);
    void refreshTextureTree(const Model& model);
    void refreshTextureActions();
    void onTextureSelectionChanged();
    void onCreateTexture();
    void onImportTexture();
    void onDeleteTexture();
    void onExportTexture();
    void onOptimizeTexture();
    void onTextureContextMenu(const QPoint& pos);
    bool importTextureFiles(const QStringList& paths, int assignSlot);
    void assignTextureToSlot(int index, int which);
    void renameTexture(int index);
    void duplicateTexture(int index);
    void deleteTextureAt(int index);
    void exportTextureAt(int index);
    void optimizeTextureAt(int index);

    // Preview and Team Color
    void refreshPreview(const Model& model);
    void updateAtlasPreview(const Model& model);
    void onPreviewSourceChanged();
    void onPreviewModeChanged();
    void openDetachedPreview();
    int teamColorTextureIndex(const Model& model) const;
    void updateTeamColorControls(const Model& model);
    void onTeamColorChanged(int index);
    void applyTeamColorOperation(int op);
    void importTeamColorMask();
    void exportTeamColorMask();
    void viewTeamColorMask();
    void replaceTexturePixels(int index, const TextureImage& image, const QString& label);
    void updateTeamColorButton();

    // Texture2 generation
    void refreshTexture2Defaults(const Model& model);
    void onTexture2PresetChanged();
    void onTexture2ValueEdited();
    void onTexture2SizeChanged();
    void onTexture2FolderBrowse();
    void onGenerateTexture2();
    std::string defaultTexture2Name(const Model& model) const;

    // Shared
    bool convertSelectedTextureToFile(const QString& targetPath, QString* error = nullptr);
    void updateUvPreview(const Model& model, const QImage& background);
    void rebuildUvLines(const Model& model, uint64_t revision, const std::vector<PieceId>& selection, PieceId active);
    void updateEnabledStates();
    void setBusy(bool value);
    void updateDiffuseButton(const Material* material);
    void rebuildTextureChoiceCombo(QComboBox* combo, const std::string& current, const Model& model);
    void populateMaterialList(const Model& model);
    void syncMaterialSelection(const Model& model);
    void updateMaterialEditor(const Model& model);
    void onMaterialRowChanged(int row);
    void onMaterialNameEdited();
    void onMaterialTextureChanged(bool other);
    void onDiffuseClicked();
    void onOpacityChanged(double value);
    void onAssignMaterial();
    void onAddMaterial();
    void onRemoveMaterial();
    void onCreateAtlas();
    void handleAtlasFinished(TextureAtlasJob job);
    void handleOptimizeFinished(TextureOptimizeJob job);
};

void TexturePanel::Impl::buildUi() {
    auto* root = new QVBoxLayout(q);
    root->setContentsMargins(6, 6, 6, 6);
    root->setSpacing(6);

    // ------------------------------------------------------------------
    // 1. S3O texture slots
    // ------------------------------------------------------------------
    slotsSection = new CollapsibleSection(QStringLiteral("Текстурные слоты S3O"), q);
    slotsSection->setObjectName(QStringLiteral("rmeSectionTextureSlots"));
    slotsSection->setSettingsKey(QStringLiteral("textures/sections/slots"));
    root->addWidget(slotsSection);
    QVBoxLayout* slotsLayout = slotsSection->contentLayout();
    slotsLayout->setSpacing(4);

    auto* slotsNote = new QLabel(
        QStringLiteral("Texture1: RGB + маска Team Color в alpha. "
                       "Texture2: R — свечение, G — отражение, B — совместимость, A — непрозрачность."),
        slotsSection);
    slotsNote->setWordWrap(true);
    slotsNote->setProperty("rmeRole", QStringLiteral("hint"));
    slotsLayout->addWidget(slotsNote);

    texture1Editor = new TextureSlotEditor(QStringLiteral("Texture1 — Diffuse / Team Color"), slotsSection);
    texture1Editor->setObjectName(QStringLiteral("rmeTexture1Editor"));
    texture1Editor->setToolTip(
        QStringLiteral("Строка, записываемая в заголовок S3O. Допускается любое значение, в том числе "
                       "относительный путь или имя отсутствующего файла."));
    slotsLayout->addWidget(texture1Editor);

    texture2Editor = new TextureSlotEditor(QStringLiteral("Texture2 — Glow / Reflectivity / Opacity"), slotsSection);
    texture2Editor->setObjectName(QStringLiteral("rmeTexture2Editor"));
    texture2Editor->setToolTip(
        QStringLiteral("Вторая строка заголовка S3O. Допускается любое значение, в том числе пустое."));
    slotsLayout->addWidget(texture2Editor);

    swapSlotsButton = new QPushButton(QStringLiteral("Поменять Texture1 и Texture2"), slotsSection);
    swapSlotsButton->setObjectName(QStringLiteral("rmeSwapTextureSlots"));
    swapSlotsButton->setToolTip(QStringLiteral("Обменять содержимое двух слотов (одна отменяемая операция)."));
    swapSlotsButton->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    slotsLayout->addWidget(swapSlotsButton);

    s3oWarning = new QLabel(
        QStringLiteral("В S3O один набор текстур (texture1/texture2). В модели несколько материалов — при экспорте в S3O "
                       "они не сохранятся раздельно. Объедините материалы в атлас (вкладка «Атлас»)."),
        slotsSection);
    s3oWarning->setWordWrap(true);
    s3oWarning->setStyleSheet(QStringLiteral(
        "QLabel { color: #e0a43a; background-color: rgba(224, 164, 58, 30); border: 1px solid rgba(224, 164, 58, 110); "
        "border-radius: 3px; padding: 3px 4px; }"));
    s3oWarning->setVisible(false);
    slotsLayout->addWidget(s3oWarning);

    // ------------------------------------------------------------------
    // 2. Texture assets
    // ------------------------------------------------------------------
    texturesSection = new CollapsibleSection(QStringLiteral("Текстуры"), q);
    texturesSection->setObjectName(QStringLiteral("rmeSectionTextures"));
    texturesSection->setSettingsKey(QStringLiteral("textures/sections/list"));
    root->addWidget(texturesSection);
    QVBoxLayout* texturesLayout = texturesSection->contentLayout();

    textureTree = new TextureTreeWidget(texturesSection);
    textureTree->setObjectName(QStringLiteral("rmeTextureTree"));
    textureTree->setColumnCount(6);
    textureTree->setHeaderLabels({QStringLiteral("Текстура"), QStringLiteral("Разрешение"),
                                  QStringLiteral("Формат"), QStringLiteral("Размер"),
                                  QStringLiteral("Альфа"), QStringLiteral("Назначение")});
    textureTree->setRootIsDecorated(false);
    textureTree->setAlternatingRowColors(true);
    textureTree->setSelectionMode(QAbstractItemView::SingleSelection);
    textureTree->setContextMenuPolicy(Qt::CustomContextMenu);
    textureTree->setDragEnabled(true);
    textureTree->setDragDropMode(QAbstractItemView::DragOnly);
    textureTree->setIconSize(QSize(32, 32));
    textureTree->setMinimumHeight(110);
    if (QHeaderView* header = textureTree->header()) {
        header->setSectionResizeMode(0, QHeaderView::Stretch);
        for (int column = 1; column < 6; ++column) header->setSectionResizeMode(column, QHeaderView::ResizeToContents);
    }
    texturesLayout->addWidget(textureTree, 1);

    auto* textureButtons = new QGridLayout;
    textureButtons->setContentsMargins(0, 0, 0, 0);
    textureButtons->setSpacing(4);
    createButton = new QPushButton(QStringLiteral("Создать…"), texturesSection);
    createButton->setObjectName(QStringLiteral("rmeTextureCreate"));
    importButton = new QPushButton(QStringLiteral("Импорт…"), texturesSection);
    importButton->setObjectName(QStringLiteral("rmeTextureImport"));
    exportButton = new QPushButton(QStringLiteral("Экспорт…"), texturesSection);
    exportButton->setObjectName(QStringLiteral("rmeTextureExport"));
    deleteButton = new QPushButton(QStringLiteral("Удалить"), texturesSection);
    deleteButton->setObjectName(QStringLiteral("rmeTextureDelete"));
    optimizeButton = new QPushButton(QStringLiteral("Оптимизировать…"), texturesSection);
    optimizeButton->setObjectName(QStringLiteral("rmeTextureOptimize"));
    createButton->setToolTip(QStringLiteral("Создать новое изображение и добавить его в проект."));
    importButton->setToolTip(QStringLiteral("Загрузить текстуру из файла и встроить её в модель."));
    exportButton->setToolTip(QStringLiteral("Сохранить выбранную текстуру в файл PNG/TGA."));
    deleteButton->setToolTip(QStringLiteral("Удалить текстуру из проекта (файл на диске не удаляется)."));
    optimizeButton->setToolTip(QStringLiteral("Уменьшить текстуру до заданной максимальной стороны и перекодировать в PNG."));
    for (QPushButton* button : {createButton, importButton, exportButton, deleteButton, optimizeButton}) {
        button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }
    textureButtons->addWidget(createButton, 0, 0);
    textureButtons->addWidget(importButton, 0, 1);
    textureButtons->addWidget(exportButton, 1, 0);
    textureButtons->addWidget(deleteButton, 1, 1);
    textureButtons->addWidget(optimizeButton, 2, 0, 1, 2);
    textureButtons->setColumnStretch(0, 1);
    textureButtons->setColumnStretch(1, 1);
    texturesLayout->addLayout(textureButtons);

    // ------------------------------------------------------------------
    // 3. Texture2 creation
    // ------------------------------------------------------------------
    texture2Section = new CollapsibleSection(QStringLiteral("Создание Texture2"), q);
    texture2Section->setObjectName(QStringLiteral("rmeSectionTexture2"));
    texture2Section->setSettingsKey(QStringLiteral("textures/sections/texture2"));
    root->addWidget(texture2Section);
    QVBoxLayout* texture2Layout = texture2Section->contentLayout();
    texture2Layout->setSpacing(4);

    auto* texture2Note = new QLabel(
        QStringLiteral("Texture2: R — свечение, G — отражение, B — совместимость, A — непрозрачность. "
                       "Нейтрально: R=0, G=0, B=0, A=255."),
        texture2Section);
    texture2Note->setWordWrap(true);
    texture2Note->setProperty("rmeRole", QStringLiteral("hint"));
    texture2Layout->addWidget(texture2Note);

    texture2GenerateButton = new QPushButton(QStringLiteral("Создать Texture2 автоматически"), texture2Section);
    texture2GenerateButton->setObjectName(QStringLiteral("rmeTexture2Generate"));
    texture2GenerateButton->setToolTip(
        QStringLiteral("Создать RGBA-текстуру на основе имени модели, добавить её в проект и назначить в Texture2."));
    texture2GenerateButton->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    texture2Layout->addWidget(texture2GenerateButton);

    auto* texture2Form = new QFormLayout;
    texture2Form->setContentsMargins(0, 0, 0, 0);
    texture2Form->setHorizontalSpacing(6);
    texture2Form->setVerticalSpacing(4);
    texture2Form->setRowWrapPolicy(QFormLayout::WrapLongRows);
    texture2Form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);

    texture2NameEdit = new QLineEdit(texture2Section);
    texture2NameEdit->setObjectName(QStringLiteral("rmeTexture2Name"));
    texture2NameEdit->setToolTip(QStringLiteral("Имя файла новой Texture2 внутри проекта."));
    texture2Form->addRow(QStringLiteral("Имя файла:"), texture2NameEdit);

    texture2SizeCombo = new QComboBox(texture2Section);
    texture2SizeCombo->setObjectName(QStringLiteral("rmeTexture2Size"));
    texture2SizeCombo->addItem(QStringLiteral("16×16 (по умолчанию)"), 0);
    texture2SizeCombo->addItem(QStringLiteral("Размер основной текстуры"), 1);
    texture2SizeCombo->addItem(QStringLiteral("Пользовательский"), 2);
    configureCombo(texture2SizeCombo);
    texture2Form->addRow(QStringLiteral("Разрешение:"), texture2SizeCombo);

    auto* sizeRow = new QWidget(texture2Section);
    sizeRow->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    auto* sizeRowLayout = new QHBoxLayout(sizeRow);
    sizeRowLayout->setContentsMargins(0, 0, 0, 0);
    sizeRowLayout->setSpacing(4);
    texture2WidthSpin = new QSpinBox(sizeRow);
    texture2WidthSpin->setObjectName(QStringLiteral("rmeTexture2Width"));
    texture2WidthSpin->setRange(1, 8192);
    texture2WidthSpin->setValue(16);
    texture2WidthSpin->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    texture2HeightSpin = new QSpinBox(sizeRow);
    texture2HeightSpin->setObjectName(QStringLiteral("rmeTexture2Height"));
    texture2HeightSpin->setRange(1, 8192);
    texture2HeightSpin->setValue(16);
    texture2HeightSpin->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    sizeRowLayout->addWidget(texture2WidthSpin);
    sizeRowLayout->addWidget(new QLabel(QStringLiteral("×"), sizeRow));
    sizeRowLayout->addWidget(texture2HeightSpin);
    texture2Form->addRow(QStringLiteral("Ширина × высота:"), sizeRow);

    texture2FormatCombo = new QComboBox(texture2Section);
    texture2FormatCombo->setObjectName(QStringLiteral("rmeTexture2Format"));
    texture2FormatCombo->addItem(QStringLiteral("PNG"), QStringLiteral("png"));
    texture2FormatCombo->addItem(QStringLiteral("TGA"), QStringLiteral("tga"));
    texture2FormatCombo->setCurrentIndex(1);
    configureCombo(texture2FormatCombo);
    texture2Form->addRow(QStringLiteral("Формат:"), texture2FormatCombo);

    auto* rgbaRow = new QWidget(texture2Section);
    rgbaRow->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    auto* rgbaLayout = new QGridLayout(rgbaRow);
    rgbaLayout->setContentsMargins(0, 0, 0, 0);
    rgbaLayout->setHorizontalSpacing(4);
    rgbaLayout->setVerticalSpacing(2);
    const auto makeChannel = [&](const QString& name, const QString& tip, int value, int row, int column,
                                 QSpinBox*& target) {
        auto* label = new QLabel(name, rgbaRow);
        label->setToolTip(tip);
        target = new QSpinBox(rgbaRow);
        target->setRange(0, 255);
        target->setValue(value);
        target->setToolTip(tip);
        target->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        rgbaLayout->addWidget(label, row, column * 2);
        rgbaLayout->addWidget(target, row, column * 2 + 1);
    };
    makeChannel(QStringLiteral("R"), QStringLiteral("Свечение (self-illumination)"), 0, 0, 0, texture2RSpin);
    makeChannel(QStringLiteral("G"), QStringLiteral("Отражательная способность (reflectivity)"), 0, 0, 1, texture2GSpin);
    makeChannel(QStringLiteral("B"), QStringLiteral("Зарезервировано для совместимости"), 0, 1, 0, texture2BSpin);
    makeChannel(QStringLiteral("A"), QStringLiteral("Непрозрачность: < 128 отсекает пиксель"), 255, 1, 1, texture2ASpin);
    texture2RSpin->setObjectName(QStringLiteral("rmeTexture2R"));
    texture2GSpin->setObjectName(QStringLiteral("rmeTexture2G"));
    texture2BSpin->setObjectName(QStringLiteral("rmeTexture2B"));
    texture2ASpin->setObjectName(QStringLiteral("rmeTexture2A"));
    rgbaLayout->setColumnStretch(1, 1);
    rgbaLayout->setColumnStretch(3, 1);
    texture2Form->addRow(QStringLiteral("RGBA:"), rgbaRow);

    texture2PresetCombo = new QComboBox(texture2Section);
    texture2PresetCombo->setObjectName(QStringLiteral("rmeTexture2Preset"));
    texture2PresetCombo->addItem(QStringLiteral("Нейтральная"), static_cast<int>(Texture2Preset::Neutral));
    texture2PresetCombo->addItem(QStringLiteral("Матовая"), static_cast<int>(Texture2Preset::Matte));
    texture2PresetCombo->addItem(QStringLiteral("С отражением"), static_cast<int>(Texture2Preset::Reflective));
    texture2PresetCombo->addItem(QStringLiteral("Со свечением"), static_cast<int>(Texture2Preset::Glow));
    texture2PresetCombo->addItem(QStringLiteral("Пользовательская"), static_cast<int>(Texture2Preset::Custom));
    configureCombo(texture2PresetCombo);
    texture2Form->addRow(QStringLiteral("Пресет:"), texture2PresetCombo);

    texture2PresetLabel = new QLabel(texture2Section);
    texture2PresetLabel->setObjectName(QStringLiteral("rmeTexture2PresetValues"));
    texture2PresetLabel->setWordWrap(true);
    texture2Form->addRow(QString(), texture2PresetLabel);

    auto* folderRow = new QWidget(texture2Section);
    folderRow->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    auto* folderLayout = new QHBoxLayout(folderRow);
    folderLayout->setContentsMargins(0, 0, 0, 0);
    folderLayout->setSpacing(4);
    texture2FolderEdit = new QLineEdit(folderRow);
    texture2FolderEdit->setObjectName(QStringLiteral("rmeTexture2Folder"));
    texture2FolderEdit->setPlaceholderText(QStringLiteral("Папка для записи файла (необязательно)"));
    texture2FolderButton = new QPushButton(QStringLiteral("Обзор…"), folderRow);
    texture2FolderButton->setObjectName(QStringLiteral("rmeTexture2FolderBrowse"));
    texture2FolderButton->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    folderLayout->addWidget(texture2FolderEdit, 1);
    folderLayout->addWidget(texture2FolderButton);
    texture2Form->addRow(QStringLiteral("Папка сохранения:"), folderRow);

    texture2Layout->addLayout(texture2Form);

    // ------------------------------------------------------------------
    // 4. Preview
    // ------------------------------------------------------------------
    previewSection = new CollapsibleSection(QStringLiteral("Предпросмотр"), q);
    previewSection->setObjectName(QStringLiteral("rmeSectionPreview"));
    previewSection->setSettingsKey(QStringLiteral("textures/sections/preview"));
    root->addWidget(previewSection);
    QVBoxLayout* previewLayout = previewSection->contentLayout();
    previewTabs = new QTabWidget(previewSection);
    previewTabs->setObjectName(QStringLiteral("rmeTexturePreviewTabs"));
    previewTabs->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);

    // Image tab
    auto* texturePage = new QWidget(previewTabs);
    texturePage->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    auto* texturePageLayout = new QVBoxLayout(texturePage);
    texturePageLayout->setContentsMargins(4, 4, 4, 4);
    texturePageLayout->setSpacing(4);

    // Two rows instead of one: at a ~300 px panel width the source and mode
    // combos with their labels no longer fit on a single line.
    auto* sourceRow = new QGridLayout;
    sourceRow->setContentsMargins(0, 0, 0, 0);
    sourceRow->setSpacing(4);
    sourceRow->addWidget(new QLabel(QStringLiteral("Источник:"), texturePage), 0, 0);
    previewSourceCombo = new QComboBox(texturePage);
    previewSourceCombo->setObjectName(QStringLiteral("rmePreviewSource"));
    previewSourceCombo->addItem(QStringLiteral("Texture1"), 0);
    previewSourceCombo->addItem(QStringLiteral("Texture2"), 1);
    previewSourceCombo->addItem(QStringLiteral("Выбранная текстура проекта"), 2);
    previewSourceCombo->addItem(QStringLiteral("Итоговый материал"), 3);
    configureCombo(previewSourceCombo);
    sourceRow->addWidget(previewSourceCombo, 0, 1);
    sourceRow->addWidget(new QLabel(QStringLiteral("Режим:"), texturePage), 1, 0);
    previewModeCombo = new QComboBox(texturePage);
    previewModeCombo->setObjectName(QStringLiteral("rmePreviewMode"));
    previewModeCombo->addItem(QStringLiteral("RGB"), 0);
    previewModeCombo->addItem(QStringLiteral("RGBA"), 1);
    previewModeCombo->addItem(QStringLiteral("Red"), 2);
    previewModeCombo->addItem(QStringLiteral("Green"), 3);
    previewModeCombo->addItem(QStringLiteral("Blue"), 4);
    previewModeCombo->addItem(QStringLiteral("Alpha"), 5);
    previewModeCombo->addItem(QStringLiteral("Team Color Mask"), 6);
    previewModeCombo->setCurrentIndex(1);
    configureCombo(previewModeCombo);
    sourceRow->addWidget(previewModeCombo, 1, 1);
    sourceRow->setColumnStretch(1, 1);
    texturePageLayout->addLayout(sourceRow);

    // Two rows: the checker toggle on top, the view buttons below, so the row
    // does not overflow at narrow panel widths.
    auto* previewTools = new QGridLayout;
    previewTools->setContentsMargins(0, 0, 0, 0);
    previewTools->setSpacing(4);
    checkerCheck = new QCheckBox(QStringLiteral("Шахматный фон"), texturePage);
    checkerCheck->setObjectName(QStringLiteral("rmePreviewChecker"));
    checkerCheck->setChecked(true);
    fitButton = new QPushButton(QStringLiteral("Вписать"), texturePage);
    fitButton->setObjectName(QStringLiteral("rmePreviewFit"));
    fitButton->setToolTip(QStringLiteral("Вписать изображение в область предпросмотра."));
    originalSizeButton = new QPushButton(QStringLiteral("1:1"), texturePage);
    originalSizeButton->setObjectName(QStringLiteral("rmePreviewOriginal"));
    originalSizeButton->setToolTip(QStringLiteral("Показать изображение в масштабе 1:1."));
    detachButton = new QPushButton(QStringLiteral("Отдельно"), texturePage);
    detachButton->setObjectName(QStringLiteral("rmePreviewDetach"));
    detachButton->setToolTip(QStringLiteral("Открыть предпросмотр в отдельном окне."));
    for (QPushButton* button : {fitButton, originalSizeButton, detachButton}) {
        button->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    }
    previewTools->addWidget(checkerCheck, 0, 0, 1, 3);
    previewTools->addWidget(fitButton, 1, 0);
    previewTools->addWidget(originalSizeButton, 1, 1);
    previewTools->addWidget(detachButton, 1, 2);
    previewTools->addItem(new QSpacerItem(0, 0, QSizePolicy::Expanding, QSizePolicy::Minimum), 1, 3);
    texturePageLayout->addLayout(previewTools);

    texturePreview = new TexturePreviewWidget(texturePage);
    texturePreview->setObjectName(QStringLiteral("rmeTexturePreview"));
    texturePreview->setToolTip(
        QStringLiteral("Колесо мыши — масштаб, перетаскивание — перемещение, курсор показывает RGBA пикселя."));
    texturePageLayout->addWidget(texturePreview, 1);

    previewMessage = new QLabel(QStringLiteral("Нет текстуры для предпросмотра."), texturePage);
    previewMessage->setObjectName(QStringLiteral("rmePreviewMessage"));
    previewMessage->setWordWrap(true);
    previewMessage->setProperty("rmeRole", QStringLiteral("hint"));
    texturePageLayout->addWidget(previewMessage);

    pixelLabel = new QLabel(QStringLiteral("Пиксель: —"), texturePage);
    pixelLabel->setObjectName(QStringLiteral("rmeTexturePixelLabel"));
    pixelLabel->setWordWrap(true);
    pixelLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    texturePageLayout->addWidget(pixelLabel);

    previewTabs->addTab(texturePage, QStringLiteral("Изображение"));

    // UV tab
    auto* uvPage = new QWidget(previewTabs);
    uvPage->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    auto* uvLayout = new QVBoxLayout(uvPage);
    uvLayout->setContentsMargins(4, 4, 4, 4);
    uvLayout->setSpacing(4);
    uvInfoLabel = new QLabel(QStringLiteral("UV-развёртка: вся модель"), uvPage);
    uvInfoLabel->setWordWrap(true);
    uvFitButton = new QPushButton(QStringLiteral("Вписать"), uvPage);
    uvFitButton->setObjectName(QStringLiteral("rmeUvFit"));
    uvFitButton->setToolTip(QStringLiteral("Вписать UV-развёртку в область и сбросить масштаб и панораму."));
    uvFitButton->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    auto* uvInfoRow = new QHBoxLayout;
    uvInfoRow->setContentsMargins(0, 0, 0, 0);
    uvInfoRow->setSpacing(4);
    uvInfoRow->addWidget(uvInfoLabel, 1);
    uvInfoRow->addWidget(uvFitButton, 0, Qt::AlignTop);
    uvLayout->addLayout(uvInfoRow);
    uvPreview = new UvPreviewWidget(uvPage);
    uvPreview->setObjectName(QStringLiteral("rmeUvPreview"));
    uvPreview->setToolTip(
        QStringLiteral("UV вне диапазона [0, 1] переносятся (fract). Оранжевый — активная часть, голубой — остальные. "
                       "Колесо мыши — масштаб, перетаскивание — панорама, «Вписать» — сброс."));
    connect(uvFitButton, &QPushButton::clicked, uvPreview, &UvPreviewWidget::fitToView);
    uvLayout->addWidget(uvPreview, 1);
    previewTabs->addTab(uvPage, QStringLiteral("UV-развёртка"));

    // Atlas tab
    auto* atlasPage = new QWidget(previewTabs);
    atlasPage->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    auto* atlasLayout = new QVBoxLayout(atlasPage);
    atlasLayout->setContentsMargins(4, 4, 4, 4);
    atlasLayout->setSpacing(4);
    auto* atlasText = new QLabel(
        QStringLiteral("Объединяет материалы в один атлас, пересчитывает UV и заменяет список материалов. "
                       "Действие можно отменить."),
        atlasPage);
    atlasText->setObjectName(QStringLiteral("rmeAtlasHint"));
    atlasText->setWordWrap(true);
    atlasText->setProperty("rmeRole", QStringLiteral("hint"));
    atlasText->setToolTip(
        QStringLiteral("Текстуры материалов упаковываются в общее изображение, UV-координаты частей пересчитываются, "
                       "а список материалов заменяется одним материалом-атласом. Исходные текстуры остаются в модели, "
                       "texture1 указывает на атлас. Действие можно отменить."));
    atlasLayout->addWidget(atlasText);
    atlasButton = new QPushButton(QStringLiteral("Создать текстурный атлас…"), atlasPage);
    atlasButton->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    atlasLayout->addWidget(atlasButton);
    atlasStatus = new QLabel(QStringLiteral("Атлас ещё не создан."), atlasPage);
    atlasStatus->setObjectName(QStringLiteral("rmeAtlasStatus"));
    atlasStatus->setWordWrap(true);
    atlasStatus->setProperty("rmeRole", QStringLiteral("hint"));
    atlasLayout->addWidget(atlasStatus);
    atlasPreview = new TexturePreviewWidget(atlasPage);
    atlasPreview->setObjectName(QStringLiteral("rmeAtlasPreview"));
    atlasPreview->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    atlasPreview->setMode(TexturePreviewWidget::Mode::Rgba);
    atlasPreview->setCheckerboard(true);
    atlasPreview->setToolTip(
        QStringLiteral("Предпросмотр атласа: колесо мыши — масштаб, перетаскивание — перемещение."));
    atlasLayout->addWidget(atlasPreview, 1);
    previewTabs->addTab(atlasPage, QStringLiteral("Атлас"));

    previewLayout->addWidget(previewTabs, 1);

    // ------------------------------------------------------------------
    // 5. Team Color
    // ------------------------------------------------------------------
    teamColorSection = new CollapsibleSection(QStringLiteral("Team Color"), q);
    teamColorSection->setObjectName(QStringLiteral("rmeSectionTeamColor"));
    teamColorSection->setSettingsKey(QStringLiteral("textures/sections/teamColor"));
    root->addWidget(teamColorSection);
    QVBoxLayout* teamColorLayout = teamColorSection->contentLayout();
    teamColorLayout->setSpacing(4);

    auto* teamColorHeaderRow = new QHBoxLayout;
    teamColorHeaderRow->setContentsMargins(0, 0, 0, 0);
    teamColorHeaderRow->setSpacing(6);
    teamColorHeaderRow->addWidget(new QLabel(QStringLiteral("Цвет команды:"), teamColorSection));
    teamColorCombo = new QComboBox(teamColorSection);
    teamColorCombo->setObjectName(QStringLiteral("rmeTeamColorCombo"));
    teamColorCombo->addItem(QStringLiteral("Красный"), QStringLiteral("#e04040"));
    teamColorCombo->addItem(QStringLiteral("Синий"), QStringLiteral("#4060e0"));
    teamColorCombo->addItem(QStringLiteral("Зелёный"), QStringLiteral("#40a040"));
    teamColorCombo->addItem(QStringLiteral("Жёлтый"), QStringLiteral("#e0c040"));
    teamColorCombo->addItem(QStringLiteral("Белый"), QStringLiteral("#ffffff"));
    teamColorCombo->addItem(QStringLiteral("Пользовательский"), QString());
    teamColorCombo->setCurrentIndex(2);
    configureCombo(teamColorCombo);
    teamColorHeaderRow->addWidget(teamColorCombo, 1);
    teamColorLayout->addLayout(teamColorHeaderRow);

    auto* teamColorButtonRow = new QHBoxLayout;
    teamColorButtonRow->setContentsMargins(0, 0, 0, 0);
    teamColorButtonRow->setSpacing(4);
    teamColorButton = new QPushButton(QStringLiteral("Цвет…"), teamColorSection);
    teamColorButton->setObjectName(QStringLiteral("rmeTeamColorCustom"));
    teamColorButton->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    QPushButton* showTeamColor3DButton = new QPushButton(QStringLiteral("Показать в 3D"), teamColorSection);
    showTeamColor3DButton->setObjectName(QStringLiteral("rmeShowTeamColor3D"));
    showTeamColor3DButton->setToolTip(
        QStringLiteral("Переключить 3D-вьюпорт в режим Team Color с выбранным цветом команды."));
    showTeamColor3DButton->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    teamColorButtonRow->addWidget(teamColorButton);
    teamColorButtonRow->addWidget(showTeamColor3DButton);
    teamColorLayout->addLayout(teamColorButtonRow);

    teamColorStatus = new QLabel(QStringLiteral("Team Color: —"), teamColorSection);
    teamColorStatus->setObjectName(QStringLiteral("rmeTeamColorStatus"));
    teamColorStatus->setWordWrap(true);
    teamColorStatus->setProperty("rmeRole", QStringLiteral("hint"));
    teamColorLayout->addWidget(teamColorStatus);

    teamColorWarning = new QLabel(
        QStringLiteral("Вся поверхность модели может окрашиваться в цвет команды."), teamColorSection);
    teamColorWarning->setObjectName(QStringLiteral("rmeTeamColorWarning"));
    teamColorWarning->setWordWrap(true);
    teamColorWarning->setStyleSheet(QStringLiteral(
        "QLabel { color: #e0a43a; background-color: rgba(224, 164, 58, 30); border: 1px solid rgba(224, 164, 58, 110); "
        "border-radius: 3px; padding: 3px 4px; }"));
    teamColorWarning->setVisible(false);
    teamColorLayout->addWidget(teamColorWarning);

    auto* teamColorOps = new QGridLayout;
    teamColorOps->setContentsMargins(0, 0, 0, 0);
    teamColorOps->setSpacing(4);
    clearTeamColorButton = new QPushButton(QStringLiteral("A=0 (очистить)"), teamColorSection);
    clearTeamColorButton->setObjectName(QStringLiteral("rmeTeamColorClear"));
    clearTeamColorButton->setToolTip(
        QStringLiteral("Заполнить alpha основной текстуры нулями: Team Color больше не применяется."));
    fullTeamColorButton = new QPushButton(QStringLiteral("A=255 (полная)"), teamColorSection);
    fullTeamColorButton->setObjectName(QStringLiteral("rmeTeamColorFull"));
    fullTeamColorButton->setToolTip(
        QStringLiteral("Заполнить alpha основной текстуры максимумом: вся поверхность окрашивается в цвет команды."));
    invertTeamColorButton = new QPushButton(QStringLiteral("Инвертировать"), teamColorSection);
    invertTeamColorButton->setObjectName(QStringLiteral("rmeTeamColorInvert"));
    invertTeamColorButton->setToolTip(QStringLiteral("Инвертировать маску Team Color (alpha основной текстуры)."));
    importMaskButton = new QPushButton(QStringLiteral("Импорт маски…"), teamColorSection);
    importMaskButton->setObjectName(QStringLiteral("rmeTeamColorImportMask"));
    importMaskButton->setToolTip(QStringLiteral("Импортировать маску Team Color из изображения."));
    exportMaskButton = new QPushButton(QStringLiteral("Экспорт маски…"), teamColorSection);
    exportMaskButton->setObjectName(QStringLiteral("rmeTeamColorExportMask"));
    exportMaskButton->setToolTip(QStringLiteral("Экспортировать текущую маску Team Color в изображение."));
    viewMaskButton = new QPushButton(QStringLiteral("Просмотр маски"), teamColorSection);
    viewMaskButton->setObjectName(QStringLiteral("rmeTeamColorViewMask"));
    viewMaskButton->setToolTip(QStringLiteral("Показать маску Team Color в предпросмотре."));
    disableTeamColorButton = new QPushButton(QStringLiteral("Отключить Team Color"), teamColorSection);
    disableTeamColorButton->setObjectName(QStringLiteral("rmeDisableTeamColor"));
    disableTeamColorButton->setToolTip(
        QStringLiteral("Заполнить alpha основной текстуры нулями: цвет команды больше не применяется."));
    for (QPushButton* button : {clearTeamColorButton, fullTeamColorButton, invertTeamColorButton, importMaskButton,
                                exportMaskButton, viewMaskButton, disableTeamColorButton}) {
        button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }
    teamColorOps->addWidget(clearTeamColorButton, 0, 0);
    teamColorOps->addWidget(fullTeamColorButton, 0, 1);
    teamColorOps->addWidget(invertTeamColorButton, 1, 0);
    teamColorOps->addWidget(importMaskButton, 1, 1);
    teamColorOps->addWidget(exportMaskButton, 2, 0);
    teamColorOps->addWidget(viewMaskButton, 2, 1);
    teamColorOps->addWidget(disableTeamColorButton, 3, 0, 1, 2);
    teamColorLayout->addLayout(teamColorOps);

    // ------------------------------------------------------------------
    // 6. Materials
    // ------------------------------------------------------------------
    materialsSection = new CollapsibleSection(QStringLiteral("Материалы"), q);
    materialsSection->setObjectName(QStringLiteral("rmeSectionMaterials"));
    materialsSection->setSettingsKey(QStringLiteral("textures/sections/materials"));
    root->addWidget(materialsSection);
    QWidget* materialsGroup = materialsSection->contentWidget();
    auto* materialsLayout = materialsSection->contentLayout();
    materialsLayout->setSpacing(4);
    materialList = new MaterialListWidget(materialsGroup);
    materialList->setSelectionMode(QAbstractItemView::SingleSelection);
    materialList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    materialList->setTextElideMode(Qt::ElideRight);
    materialList->setWordWrap(false);
    materialList->setMinimumHeight(60);
    materialList->setMaximumHeight(84);
    materialsLayout->addWidget(materialList);

    auto* materialForm = new QFormLayout;
    materialForm->setContentsMargins(0, 0, 0, 0);
    materialForm->setHorizontalSpacing(6);
    materialForm->setVerticalSpacing(4);
    materialForm->setRowWrapPolicy(QFormLayout::WrapLongRows);
    materialForm->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    materialForm->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    materialNameEdit = new QLineEdit(materialsGroup);
    materialNameEdit->setToolTip(QStringLiteral("Имя материала (непустое и уникальное)."));
    materialColorCombo = new QComboBox(materialsGroup);
    materialOtherCombo = new QComboBox(materialsGroup);
    configureCombo(materialColorCombo);
    configureCombo(materialOtherCombo);
    materialColorCombo->setToolTip(QStringLiteral("Основная текстура материала."));
    materialOtherCombo->setToolTip(QStringLiteral("Дополнительная текстура материала (otherTexture)."));
    diffuseButton = new QPushButton(QStringLiteral("Диффузный цвет"), materialsGroup);
    diffuseButton->setToolTip(QStringLiteral("Выбрать диффузный цвет материала."));
    opacitySpin = new QDoubleSpinBox(materialsGroup);
    opacitySpin->setRange(0.0, 1.0);
    opacitySpin->setSingleStep(0.05);
    opacitySpin->setDecimals(2);
    opacitySpin->setKeyboardTracking(false);
    opacitySpin->setToolTip(QStringLiteral("Непрозрачность материала (0 — прозрачный, 1 — непрозрачный)."));
    materialForm->addRow(QStringLiteral("Имя:"), materialNameEdit);
    materialForm->addRow(QStringLiteral("Текстура цвета:"), materialColorCombo);
    materialForm->addRow(QStringLiteral("Вторая текстура:"), materialOtherCombo);
    materialForm->addRow(QStringLiteral("Диффузный цвет:"), diffuseButton);
    materialForm->addRow(QStringLiteral("Непрозрачность:"), opacitySpin);
    materialsLayout->addLayout(materialForm);

    auto* materialButtons = new QGridLayout;
    materialButtons->setContentsMargins(0, 0, 0, 0);
    materialButtons->setSpacing(4);
    assignButton = new QPushButton(QStringLiteral("Назначить выбранный"), materialsGroup);
    assignButton->setToolTip(QStringLiteral("Назначить выбранный материал всем выбранным незаблокированным частям."));
    addMaterialButton = new QPushButton(QStringLiteral("Добавить"), materialsGroup);
    addMaterialButton->setToolTip(QStringLiteral("Добавить новый материал с уникальным именем material_N."));
    removeMaterialButton = new QPushButton(QStringLiteral("Удалить"), materialsGroup);
    removeMaterialButton->setToolTip(QStringLiteral("Удалить неиспользуемый частями материал (не последний)."));
    for (QPushButton* button : {assignButton, addMaterialButton, removeMaterialButton}) {
        button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }
    materialButtons->addWidget(assignButton, 0, 0, 1, 2);
    materialButtons->addWidget(addMaterialButton, 1, 0);
    materialButtons->addWidget(removeMaterialButton, 1, 1);
    materialsLayout->addLayout(materialButtons);

    // The preview section absorbs all remaining vertical space while it is
    // expanded. When it is collapsed the bottom spacer takes that role so the
    // other sections stay at their natural height and stay at the top. Using
    // widget stretch factors keeps this independent of the section order.
    auto* bottomSpacer = new QSpacerItem(0, 0, QSizePolicy::Minimum, QSizePolicy::Expanding);
    root->addItem(bottomSpacer);
    const auto updatePreviewStretch = [this, root, bottomSpacer](bool expanded) {
        root->setStretchFactor(previewSection, expanded ? 1 : 0);
        bottomSpacer->changeSize(0, 0, QSizePolicy::Minimum,
                                 expanded ? QSizePolicy::Minimum : QSizePolicy::Expanding);
        root->invalidate();
    };
    connect(previewSection, &CollapsibleSection::expandedChanged, q, updatePreviewStretch);
    updatePreviewStretch(previewSection->isExpanded());

    // ------------------------------------------------------------------
    // Connections
    // ------------------------------------------------------------------
    const auto connectSlot = [this](TextureSlotEditor* editor, int which) {
        connect(editor, &TextureSlotEditor::valueCommitted, this,
                [this, which](const QString& value) { onSlotValueCommitted(which, value); });
        connect(editor, &TextureSlotEditor::textureChosen, this,
                [this, which](const QString& name) { onSlotTextureChosen(which, name); });
        connect(editor, &TextureSlotEditor::browseRequested, this, [this, which]() { onSlotBrowse(which); });
        connect(editor, &TextureSlotEditor::reloadRequested, this, [this, which]() { onSlotReload(which); });
    };
    connectSlot(texture1Editor, 1);
    connectSlot(texture2Editor, 2);
    connect(swapSlotsButton, &QPushButton::clicked, this, [this]() { onSwapSlots(); });

    connect(textureTree, &QTreeWidget::itemSelectionChanged, this, [this]() { onTextureSelectionChanged(); });
    connect(textureTree, &QTreeWidget::customContextMenuRequested, this,
            [this](const QPoint& pos) { onTextureContextMenu(pos); });
    connect(createButton, &QPushButton::clicked, this, [this]() { onCreateTexture(); });
    connect(importButton, &QPushButton::clicked, this, [this]() { onImportTexture(); });
    connect(deleteButton, &QPushButton::clicked, this, [this]() { onDeleteTexture(); });
    connect(exportButton, &QPushButton::clicked, this, [this]() { onExportTexture(); });
    connect(optimizeButton, &QPushButton::clicked, this, [this]() { onOptimizeTexture(); });

    connect(texture2PresetCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
        if (!refreshing) onTexture2PresetChanged();
    });
    connect(texture2SizeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
        if (!refreshing) onTexture2SizeChanged();
    });
    for (QSpinBox* spin : {texture2WidthSpin, texture2HeightSpin, texture2RSpin, texture2GSpin,
                           texture2BSpin, texture2ASpin}) {
        connect(spin, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int) {
            if (!refreshing) onTexture2ValueEdited();
        });
    }
    connect(texture2FormatCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
        if (refreshing) return;
        const QFileInfo info(texture2NameEdit->text());
        QString base = info.completeBaseName();
        if (base.isEmpty()) base = QStringLiteral("texture");
        texture2NameEdit->setText(base + QLatin1Char('.') + texture2FormatCombo->currentData().toString());
        onTexture2ValueEdited();
    });
    connect(texture2FolderButton, &QPushButton::clicked, this, [this]() { onTexture2FolderBrowse(); });
    connect(texture2GenerateButton, &QPushButton::clicked, this, [this]() { onGenerateTexture2(); });

    connect(previewSourceCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
        if (!refreshing) onPreviewSourceChanged();
    });
    connect(previewModeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
        if (!refreshing) onPreviewModeChanged();
    });
    connect(checkerCheck, &QCheckBox::toggled, this, [this](bool checked) {
        texturePreview->setCheckerboard(checked);
        if (detachedPreview) detachedPreview->setCheckerboard(checked);
    });
    connect(fitButton, &QPushButton::clicked, this, [this]() {
        texturePreview->fitToWindow();
        if (detachedPreview) detachedPreview->fitToWindow();
    });
    connect(originalSizeButton, &QPushButton::clicked, this, [this]() {
        texturePreview->zoomToOriginal();
        if (detachedPreview) detachedPreview->zoomToOriginal();
    });
    connect(detachButton, &QPushButton::clicked, this, [this]() { openDetachedPreview(); });
    connect(texturePreview, &TexturePreviewWidget::pixelHovered, this,
            [this](int x, int y, const QColor& color) {
                pixelLabel->setText(QStringLiteral("Пиксель: X=%1, Y=%2 — R=%3 G=%4 B=%5 A=%6")
                                        .arg(x)
                                        .arg(y)
                                        .arg(color.red())
                                        .arg(color.green())
                                        .arg(color.blue())
                                        .arg(color.alpha()));
            });
    connect(texturePreview, &TexturePreviewWidget::pixelLeft, this,
            [this]() { pixelLabel->setText(QStringLiteral("Пиксель: —")); });

    connect(teamColorCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int index) {
        if (!refreshing) onTeamColorChanged(index);
    });
    connect(teamColorButton, &QPushButton::clicked, this, [this]() { onTeamColorChanged(5); });
    connect(showTeamColor3DButton, &QPushButton::clicked, this, [this]() {
        if (auto* viewport = ctx->viewport()) viewport->setRenderMode(renderer::RenderMode::TeamColor);
    });
    connect(clearTeamColorButton, &QPushButton::clicked, this, [this]() { applyTeamColorOperation(0); });
    connect(fullTeamColorButton, &QPushButton::clicked, this, [this]() { applyTeamColorOperation(1); });
    connect(invertTeamColorButton, &QPushButton::clicked, this, [this]() { applyTeamColorOperation(2); });
    connect(disableTeamColorButton, &QPushButton::clicked, this, [this]() { applyTeamColorOperation(0); });
    connect(importMaskButton, &QPushButton::clicked, this, [this]() { importTeamColorMask(); });
    connect(exportMaskButton, &QPushButton::clicked, this, [this]() { exportTeamColorMask(); });
    connect(viewMaskButton, &QPushButton::clicked, this, [this]() { viewTeamColorMask(); });

    connect(materialList, &QListWidget::currentRowChanged, this, [this](int row) { onMaterialRowChanged(row); });
    connect(materialNameEdit, &QLineEdit::editingFinished, this, [this]() { onMaterialNameEdited(); });
    connect(materialColorCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int) { onMaterialTextureChanged(false); });
    connect(materialOtherCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int) { onMaterialTextureChanged(true); });
    connect(diffuseButton, &QPushButton::clicked, this, [this]() { onDiffuseClicked(); });
    connect(opacitySpin, &QDoubleSpinBox::valueChanged, this, [this](double value) { onOpacityChanged(value); });
    connect(assignButton, &QPushButton::clicked, this, [this]() { onAssignMaterial(); });
    connect(addMaterialButton, &QPushButton::clicked, this, [this]() { onAddMaterial(); });
    connect(removeMaterialButton, &QPushButton::clicked, this, [this]() { onRemoveMaterial(); });
    connect(atlasButton, &QPushButton::clicked, this, [this]() { onCreateAtlas(); });

    updateTeamColorButton();
}

void TexturePanel::Impl::rebuildTextureChoiceCombo(QComboBox* combo, const std::string& current, const Model& model) {
    const QSignalBlocker blocker(combo);
    QVector<QPair<QString, QString>> desired;
    desired.append({QStringLiteral("(нет)"), QString()});
    bool exactMatch = false;
    for (const TextureAsset& asset : model.textures) {
        if (asset.name.empty()) continue;
        const QString name = QString::fromStdString(asset.name);
        desired.append({name, name});
        if (asset.name == current) exactMatch = true;
    }
    if (!current.empty() && !exactMatch) {
        desired.append({QString::fromStdString(current) + QStringLiteral(" (не встроена)"),
                        QString::fromStdString(current)});
    }

    // Avoid clearing a combo from inside its own currentIndexChanged handler when
    // the item list did not actually change (e.g. selecting another existing asset).
    bool sameItems = combo->count() == desired.size();
    if (sameItems) {
        for (int i = 0; i < desired.size(); ++i) {
            if (combo->itemText(i) != desired.at(i).first || combo->itemData(i).toString() != desired.at(i).second) {
                sameItems = false;
                break;
            }
        }
    }
    if (!sameItems) {
        combo->clear();
        for (const auto& item : desired) combo->addItem(item.first, item.second);
    }
    int index = combo->findData(QString::fromStdString(current));
    if (index < 0) index = 0;
    combo->setCurrentIndex(index);
    combo->setToolTip(current.empty() ? QStringLiteral("Текстура не назначена")
                                      : QStringLiteral("Текущее значение: %1").arg(QString::fromStdString(current)));
}

void TexturePanel::Impl::syncTextureSelection(const Model& model) {
    const int count = static_cast<int>(model.textures.size());
    if (count == 0) {
        selectedTexture = -1;
        selectedTextureName.clear();
        return;
    }
    if (selectedTexture >= 0 && selectedTexture < count && model.textures[selectedTexture].name == selectedTextureName) {
        return;
    }
    if (!selectedTextureName.empty()) {
        for (int i = 0; i < count; ++i) {
            if (model.textures[i].name == selectedTextureName) {
                selectedTexture = i;
                return;
            }
        }
    }
    selectedTexture = std::clamp(selectedTexture < 0 ? 0 : selectedTexture, 0, count - 1);
    selectedTextureName = model.textures[selectedTexture].name;
}

const TexturePanel::Impl::DecodedTexture& TexturePanel::Impl::decodedTexture(const TextureAsset& asset) {
    DecodedTexture& entry = decodedCache[asset.name];
    const uint64_t currentRevision = ctx->document().revision();
    if (entry.attempted && entry.dataSize == asset.data.size()) {
        if (entry.revision == currentRevision) return entry;
        // Size alone is not enough: an undo or an in-place replacement can keep
        // the same encoded size while changing pixels.
        if (textureDataHash(asset.data) == entry.dataHash) {
            entry.revision = currentRevision;
            return entry;
        }
    }
    entry = DecodedTexture{};
    entry.attempted = true;
    entry.dataSize = asset.data.size();
    entry.dataHash = textureDataHash(asset.data);
    entry.revision = currentRevision;
    if (asset.data.empty()) {
        entry.error = QStringLiteral("Текстура не содержит закодированных данных.");
        return entry;
    }
    Result<TextureImage> decoded = decodeTexture(asset.data, asset.name);
    if (!decoded) {
        entry.error = QStringLiteral("Не удалось декодировать текстуру: %1").arg(firstErrorMessage(decoded.diagnostics));
        return entry;
    }
    if (!decoded->valid() || decoded->width <= 0 || decoded->height <= 0) {
        entry.error = QStringLiteral("Декодированное изображение пустое или повреждено.");
        return entry;
    }
    entry.image = std::move(*decoded);
    entry.valid = true;
    return entry;
}

QImage TexturePanel::Impl::thumbnailFor(const TextureAsset& asset) {
    const DecodedTexture& decoded = decodedTexture(asset);
    const auto cacheIt = thumbnailCache.find(asset.name);
    if (cacheIt != thumbnailCache.end() && cacheIt->second.dataHash == decoded.dataHash) {
        return cacheIt->second.image;
    }
    QImage thumbnail;
    if (decoded.valid) thumbnail = makeThumbnail(qImageFromTexture(decoded.image), 48);
    thumbnailCache[asset.name] = {thumbnail, decoded.dataHash};
    return thumbnail;
}

void TexturePanel::Impl::refreshTextureTree(const Model& model) {
    const QSignalBlocker blocker(textureTree);
    textureTree->clear();
    const TextureAsset* slot1 = findTexture(model, model.texture1);
    const TextureAsset* slot2 = findTexture(model, model.texture2);
    for (int i = 0; i < static_cast<int>(model.textures.size()); ++i) {
        const TextureAsset& asset = model.textures[i];
        auto* item = new QTreeWidgetItem(textureTree);
        const QString name = asset.name.empty() ? QStringLiteral("(без имени)") : QString::fromStdString(asset.name);
        item->setData(0, Qt::UserRole, QString::fromStdString(asset.name));
        item->setText(0, name);
        const QImage thumbnail = thumbnailFor(asset);
        if (!thumbnail.isNull()) item->setIcon(0, QIcon(QPixmap::fromImage(thumbnail)));
        // Fetch the decoded entry only after thumbnailFor() so the reference is
        // not invalidated by a cache insertion/rehash.
        const DecodedTexture& decoded = decodedTexture(asset);
        const int width = decoded.valid ? decoded.image.width : static_cast<int>(asset.width);
        const int height = decoded.valid ? decoded.image.height : static_cast<int>(asset.height);
        item->setText(1, width > 0 && height > 0 ? QStringLiteral("%1×%2").arg(width).arg(height)
                                                : QStringLiteral("—"));
        item->setText(2, textureFormatDisplay(asset));
        item->setText(3, QString::fromStdString(formatByteSize(asset.data.size())));
        item->setText(4, decoded.valid ? (textureImageHasAlpha(decoded.image) ? QStringLiteral("Да")
                                                                             : QStringLiteral("Нет"))
                                      : QStringLiteral("?"));
        QStringList assignments;
        if (slot1 == &asset) assignments << QStringLiteral("Texture1");
        if (slot2 == &asset) assignments << QStringLiteral("Texture2");
        item->setText(5, assignments.isEmpty() ? QStringLiteral("—") : assignments.join(QStringLiteral(", ")));

        QStringList tip;
        if (!asset.originalPath.empty()) {
            tip << QStringLiteral("Локальный путь: %1").arg(QString::fromStdString(asset.originalPath));
        }
        if (!asset.name.empty()) tip << QStringLiteral("Ресурс проекта: %1").arg(QString::fromStdString(asset.name));
        tip << QStringLiteral("Размер данных: %1").arg(QString::fromStdString(formatByteSize(asset.data.size())));
        if (decoded.valid) {
            tip << QStringLiteral("Размеры: %1×%2").arg(decoded.image.width).arg(decoded.image.height);
            tip << (textureImageHasAlpha(decoded.image) ? QStringLiteral("Альфа-канал: есть")
                                                       : QStringLiteral("Альфа-канал: нет"));
        } else if (!decoded.error.isEmpty()) {
            tip << decoded.error;
        }
        if (!assignments.isEmpty()) tip << QStringLiteral("Назначение: %1").arg(assignments.join(QStringLiteral(", ")));
        item->setToolTip(0, tip.join(QStringLiteral("\n")));
        if (i == selectedTexture) textureTree->setCurrentItem(item);
    }
    textureTree->updateAdaptiveColumns();
    refreshTextureActions();
}

void TexturePanel::Impl::syncMaterialSelection(const Model& model) {
    const int count = static_cast<int>(model.materials.size());
    if (count == 0) {
        selectedMaterial = -1;
        return;
    }
    if (selectedMaterial >= 0 && selectedMaterial < count) return;
    selectedMaterial = -1;
    if (const Piece* active = model.findPiece(ctx->activePiece())) {
        if (active->material >= 0 && active->material < count) selectedMaterial = active->material;
    }
    if (selectedMaterial < 0) selectedMaterial = 0;
}

void TexturePanel::Impl::populateMaterialList(const Model& model) {
    const QSignalBlocker blocker(materialList);
    materialList->clear();
    for (const Material& material : model.materials) {
        QString text = QString::fromStdString(material.name);
        const QString color = material.colorTexture.empty() ? QStringLiteral("—")
                                                            : QString::fromStdString(material.colorTexture);
        text += QStringLiteral("  —  ") + color;
        if (!material.otherTexture.empty()) text += QStringLiteral(" / ") + QString::fromStdString(material.otherTexture);
        auto* item = new QListWidgetItem(text, materialList);
        item->setToolTip(text + QStringLiteral("\nДиффузный цвет: RGB(%1, %2, %3); непрозрачность: %4")
                                    .arg(static_cast<double>(material.diffuse.r), 0, 'f', 2)
                                    .arg(static_cast<double>(material.diffuse.g), 0, 'f', 2)
                                    .arg(static_cast<double>(material.diffuse.b), 0, 'f', 2)
                                    .arg(static_cast<double>(material.opacity), 0, 'f', 2));
    }
    if (selectedMaterial >= 0 && selectedMaterial < static_cast<int>(model.materials.size())) {
        materialList->setCurrentRow(selectedMaterial);
    }
}

void TexturePanel::Impl::updateDiffuseButton(const Material* material) {
    if (!material) {
        diffuseButton->setText(QStringLiteral("Диффузный цвет"));
        diffuseButton->setStyleSheet(QString());
        diffuseButton->setToolTip(QStringLiteral("Выбрать диффузный цвет материала."));
        return;
    }
    const QColor color = diffuseToQColor(material->diffuse);
    const int luminance = color.red() * 299 + color.green() * 587 + color.blue() * 114;
    const QString foreground = luminance > 140000 ? QStringLiteral("#111111") : QStringLiteral("#f5f5f5");
    diffuseButton->setText(QStringLiteral("Диффузный цвет: %1").arg(color.name(QColor::HexRgb)));
    diffuseButton->setStyleSheet(
        QStringLiteral("QPushButton { background-color: %1; color: %2; border: 1px solid #555; border-radius: 3px; "
                       "padding: 4px 8px; } QPushButton:disabled { background-color: %1; color: %2; }")
            .arg(color.name(QColor::HexRgb), foreground));
    diffuseButton->setToolTip(QStringLiteral("RGB: %1, %2, %3")
                                  .arg(static_cast<double>(material->diffuse.r), 0, 'f', 3)
                                  .arg(static_cast<double>(material->diffuse.g), 0, 'f', 3)
                                  .arg(static_cast<double>(material->diffuse.b), 0, 'f', 3));
}

void TexturePanel::Impl::updateMaterialEditor(const Model& model) {
    const bool valid = selectedMaterial >= 0 && selectedMaterial < static_cast<int>(model.materials.size());
    if (!valid) {
        {
            const QSignalBlocker blocker(materialNameEdit);
            materialNameEdit->clear();
        }
        rebuildTextureChoiceCombo(materialColorCombo, std::string(), model);
        rebuildTextureChoiceCombo(materialOtherCombo, std::string(), model);
        {
            const QSignalBlocker blocker(opacitySpin);
            opacitySpin->setValue(1.0);
        }
        updateDiffuseButton(nullptr);
        return;
    }
    const Material& material = model.materials[selectedMaterial];
    {
        const QSignalBlocker blocker(materialNameEdit);
        materialNameEdit->setText(QString::fromStdString(material.name));
    }
    rebuildTextureChoiceCombo(materialColorCombo, material.colorTexture, model);
    rebuildTextureChoiceCombo(materialOtherCombo, material.otherTexture, model);
    {
        const QSignalBlocker blocker(opacitySpin);
        opacitySpin->setValue(static_cast<double>(std::clamp(material.opacity, 0.0f, 1.0f)));
    }
    updateDiffuseButton(&material);
}

void TexturePanel::Impl::updateEnabledStates() {
    const Model& model = ctx->document().model();
    const bool idle = !busy;
    const bool textureSelected =
        selectedTexture >= 0 && selectedTexture < static_cast<int>(model.textures.size());
    texture1Editor->setEnabled(idle);
    texture2Editor->setEnabled(idle);
    swapSlotsButton->setEnabled(idle);
    createButton->setEnabled(idle);
    importButton->setEnabled(idle);
    deleteButton->setEnabled(idle && textureSelected);
    exportButton->setEnabled(idle && textureSelected);
    optimizeButton->setEnabled(idle && textureSelected);
    atlasButton->setEnabled(idle);
    texture2GenerateButton->setEnabled(idle);
    const bool teamColorAvailable = teamColorTextureIndex(model) >= 0;
    for (QPushButton* button : {clearTeamColorButton, fullTeamColorButton, invertTeamColorButton,
                                importMaskButton, exportMaskButton, viewMaskButton}) {
        button->setEnabled(idle && teamColorAvailable);
    }
    disableTeamColorButton->setEnabled(idle && teamColorAvailable);

    const bool materialSelected =
        selectedMaterial >= 0 && selectedMaterial < static_cast<int>(model.materials.size());
    materialNameEdit->setEnabled(idle && materialSelected);
    materialColorCombo->setEnabled(idle && materialSelected);
    materialOtherCombo->setEnabled(idle && materialSelected);
    diffuseButton->setEnabled(idle && materialSelected);
    opacitySpin->setEnabled(idle && materialSelected);
    assignButton->setEnabled(idle && materialSelected);
    addMaterialButton->setEnabled(idle);
    removeMaterialButton->setEnabled(idle && model.materials.size() > 1);
}

void TexturePanel::Impl::refreshTextureActions() {
    updateEnabledStates();
}

void TexturePanel::Impl::setBusy(bool value) {
    busy = value;
    updateEnabledStates();
}


bool TexturePanel::Impl::convertSelectedTextureToFile(const QString& targetPath, QString* error) {
    const auto fail = [&](const QString& message) -> bool {
        if (error) *error = message;
        ctx->setStatusMessage(QStringLiteral("Не удалось конвертировать текстуру в TGA: %1").arg(message), 8000);
        return false;
    };
    if (error) error->clear();
    if (targetPath.trimmed().isEmpty()) {
        return fail(QStringLiteral("не указан путь для сохранения файла."));
    }
    const Model& model = ctx->document().model();
    if (selectedTexture < 0 || selectedTexture >= static_cast<int>(model.textures.size())) {
        return fail(QStringLiteral("нет выбранной текстуры."));
    }
    const TextureAsset& asset = model.textures[selectedTexture];
    if (!asset.originalPath.empty()) {
        const QString sourceAbs =
            QDir::cleanPath(QFileInfo(QString::fromStdString(asset.originalPath)).absoluteFilePath());
        const QString targetAbs = QDir::cleanPath(QFileInfo(targetPath).absoluteFilePath());
        if (sourceAbs == targetAbs) {
            return fail(QStringLiteral(
                "целевой файл совпадает с исходным файлом текстуры; исходный файл не изменяется."));
        }
    }
    if (asset.data.empty()) {
        return fail(QStringLiteral("текстура не содержит закодированных данных."));
    }

    TextureExportOptions options;
    options.format = TextureExportFormat::Tga;
    options.colorDepth = model.exportSettings.textureColorDepth;
    options.preserveAlpha = model.exportSettings.texturePreserveAlpha;
    options.rleCompression = model.exportSettings.textureRleCompression;

    Result<TextureConversionResult> converted = convertTextureAsset(asset, options);
    if (!converted) {
        return fail(firstErrorMessage(converted.diagnostics));
    }
    const TextureConversionResult& result = *converted;
    QSaveFile file(targetPath);
    if (!file.open(QIODevice::WriteOnly)) {
        return fail(QStringLiteral("не удалось открыть файл «%1»: %2").arg(targetPath, file.errorString()));
    }
    const qint64 expected = static_cast<qint64>(result.data.size());
    const qint64 written =
        expected > 0 ? file.write(reinterpret_cast<const char*>(result.data.data()), expected) : 0;
    if (written != expected) {
        const QString reason = file.errorString().isEmpty() ? QStringLiteral("ошибка записи.") : file.errorString();
        file.cancelWriting();
        return fail(QStringLiteral("ошибка записи в «%1»: %2").arg(targetPath, reason));
    }
    if (!file.commit()) {
        return fail(QStringLiteral("не удалось сохранить файл «%1»: %2").arg(targetPath, file.errorString()));
    }

    refreshPreview(model);
    ctx->setStatusMessage(QStringLiteral("Текстура конвертирована в TGA: %1").arg(targetPath));
    return true;
}


// ===========================================================================
// S3O texture slots
// ===========================================================================

QString TexturePanel::Impl::slotValue(int which) const {
    const Model& model = ctx->document().model();
    return QString::fromStdString(which == 2 ? model.texture2 : model.texture1);
}

void TexturePanel::Impl::refreshSlotEditors(const Model& model) {
    TextureSlotEditor* editors[2] = {texture1Editor, texture2Editor};
    for (int i = 0; i < 2; ++i) {
        const int which = i + 1;
        TextureSlotEditor* editor = editors[i];
        QStringList names;
        names.reserve(static_cast<qsizetype>(model.textures.size()));
        for (const TextureAsset& asset : model.textures) {
            if (!asset.name.empty()) names << QString::fromStdString(asset.name);
        }
        editor->setAvailableTextures(names);

        const std::string value = which == 2 ? model.texture2 : model.texture1;
        editor->setValue(QString::fromStdString(value));
        if (value.empty()) {
            editor->setMissing(false);
            editor->clearThumbnail(QStringLiteral("не назначена"));
            continue;
        }

        const TextureAsset* asset = findTexture(model, value);
        if (!asset) {
            const QFileInfo info(QString::fromStdString(value));
            QString detail;
            if (info.isFile()) {
                detail = QStringLiteral("Файл «%1» найден на диске, но не встроен в проект. "
                                        "Значение всё равно будет сохранено.")
                             .arg(QString::fromStdString(value));
            } else {
                detail = QStringLiteral("Текстура «%1» не найдена ни в проекте, ни на диске. "
                                        "Значение всё равно будет сохранено.")
                             .arg(QString::fromStdString(value));
            }
            editor->setMissing(true, detail);
            editor->clearThumbnail(QStringLiteral("нет встроенной текстуры"));
            continue;
        }

        const DecodedTexture& decoded = decodedTexture(*asset);
        if (!decoded.valid) {
            editor->setMissing(true, decoded.error.isEmpty()
                                         ? QStringLiteral("Не удалось декодировать «%1».")
                                               .arg(QString::fromStdString(asset->name))
                                         : decoded.error);
            editor->clearThumbnail(QStringLiteral("ошибка декодирования"));
            continue;
        }
        editor->setMissing(false);
        QString note = QStringLiteral("%1 (%2×%3)")
                           .arg(QString::fromStdString(asset->name))
                           .arg(decoded.image.width)
                           .arg(decoded.image.height);
        if (!asset->originalPath.empty()) {
            note += QStringLiteral("\nЛокальный путь: %1").arg(QString::fromStdString(asset->originalPath));
        }
        editor->setThumbnail(qImageFromTexture(decoded.image), note);
    }
}

void TexturePanel::Impl::assignSlot(int which, const std::string& value, const QString& label) {
    if (busy) return;
    const Model& model = ctx->document().model();
    const std::string oldValue = which == 2 ? model.texture2 : model.texture1;
    if (value == oldValue) {
        refreshSlotEditors(model);
        return;
    }
    const bool ok = ctx->commit(label, [&](Model& m) -> bool {
        std::string& slot = which == 2 ? m.texture2 : m.texture1;
        slot = value;
        if (!m.materials.empty()) {
            Material& material = m.materials[0];
            std::string& field = which == 2 ? material.otherTexture : material.colorTexture;
            if (field.empty() || field == oldValue) field = value;
        }
        return true;
    });
    if (!ok) {
        TextureSlotEditor* editor = which == 2 ? texture2Editor : texture1Editor;
        editor->setValue(QString::fromStdString(oldValue), true);
        refresh();
    }
}

void TexturePanel::Impl::onSlotValueCommitted(int which, const QString& value) {
    assignSlot(which, value.toStdString(),
               which == 1 ? QStringLiteral("Изменить texture1") : QStringLiteral("Изменить texture2"));
}

void TexturePanel::Impl::onSlotTextureChosen(int which, const QString& name) {
    assignSlot(which, name.toStdString(),
               which == 1 ? QStringLiteral("Назначить Texture1") : QStringLiteral("Назначить Texture2"));
}

void TexturePanel::Impl::onSlotBrowse(int which) {
    if (busy) return;
    const QString path = QFileDialog::getOpenFileName(
        q, which == 1 ? QStringLiteral("Выбрать Texture1") : QStringLiteral("Выбрать Texture2"), QString(),
        QStringLiteral("Текстуры (*.png *.jpg *.jpeg *.tga *.dds *.bmp);;Все файлы (*)"));
    if (path.isEmpty()) return;
    importTextureFiles(QStringList{path}, which);
}

void TexturePanel::Impl::onSlotReload(int which) {
    if (busy) return;
    const Model& model = ctx->document().model();
    const std::string value = which == 2 ? model.texture2 : model.texture1;
    const QString valueQ = QString::fromStdString(value);
    if (valueQ.isEmpty()) return;
    const TextureAsset* asset = findTexture(model, value);
    const QString localPath =
        asset && !asset->originalPath.empty() ? QString::fromStdString(asset->originalPath) : valueQ;
    if (!QFileInfo(localPath).isFile()) {
        QMessageBox::warning(q, QStringLiteral("Перезагрузка текстуры"),
                             QStringLiteral("Файл «%1» не найден. Укажите существующий локальный путь "
                                            "или выберите файл через «…».")
                                 .arg(localPath));
        return;
    }
    const std::string logicalName = asset ? asset->name : value;
    Result<TextureAsset> loaded = loadTextureAsset(localPath.toStdString(), logicalName);
    if (!loaded) {
        QMessageBox::warning(q, QStringLiteral("Перезагрузка текстуры"),
                             withDiagnostics(QStringLiteral("Не удалось перечитать «%1».").arg(localPath),
                                             loaded.diagnostics));
        return;
    }
    TextureAsset fresh = std::move(*loaded);
    int index = -1;
    if (asset) {
        for (int i = 0; i < static_cast<int>(model.textures.size()); ++i) {
            if (&model.textures[i] == asset) {
                index = i;
                break;
            }
        }
    }
    std::string targetName = value;
    if (index >= 0) {
        targetName = model.textures[index].name;
    } else {
        fresh.name = uniqueTextureName(model, fresh.name.empty() ? value : fresh.name);
        targetName = fresh.name;
    }
    decodedCache.erase(logicalName);
    const QString localPathStd = localPath;
    const bool ok = ctx->commit(QStringLiteral("Перезагрузить текстуру"), [&](Model& m) -> bool {
        if (index >= 0) {
            if (index >= static_cast<int>(m.textures.size())) return false;
            TextureAsset& target = m.textures[index];
            target.data = std::move(fresh.data);
            target.format = fresh.format;
            target.width = fresh.width;
            target.height = fresh.height;
            if (target.originalPath.empty()) target.originalPath = localPathStd.toStdString();
        } else {
            m.textures.push_back(std::move(fresh));
            if (which == 1) {
                m.texture1 = targetName;
            } else {
                m.texture2 = targetName;
            }
        }
        return true;
    });
    if (!ok) refresh();
}

void TexturePanel::Impl::onSwapSlots() {
    if (busy) return;
    const Model& model = ctx->document().model();
    const std::string old1 = model.texture1;
    const std::string old2 = model.texture2;
    if (old1 == old2) return;
    const bool ok = ctx->commit(QStringLiteral("Поменять Texture1 и Texture2"), [&](Model& m) -> bool {
        std::swap(m.texture1, m.texture2);
        if (!m.materials.empty()) {
            Material& material = m.materials[0];
            if (material.colorTexture == old1) material.colorTexture = m.texture1;
            if (material.otherTexture == old2) material.otherTexture = m.texture2;
        }
        return true;
    });
    if (!ok) refresh();
}

// ===========================================================================
// Texture assets
// ===========================================================================

void TexturePanel::Impl::onTextureSelectionChanged() {
    if (refreshing) return;
    QTreeWidgetItem* item = textureTree->currentItem();
    if (!item) {
        selectedTexture = -1;
        selectedTextureName.clear();
    } else {
        selectedTextureName = item->data(0, Qt::UserRole).toString().toStdString();
        selectedTexture = -1;
        const Model& model = ctx->document().model();
        for (int i = 0; i < static_cast<int>(model.textures.size()); ++i) {
            if (model.textures[i].name == selectedTextureName) {
                selectedTexture = i;
                break;
            }
        }
    }
    updateEnabledStates();
    refreshPreview(ctx->document().model());
}

bool TexturePanel::Impl::importTextureFiles(const QStringList& paths, int assignSlotTo) {
    if (busy || paths.isEmpty()) return false;
    const Model& model = ctx->document().model();
    struct Pending {
        TextureAsset asset;
        QString sourcePath;
    };
    std::vector<Pending> pending;
    QStringList failures;
    std::vector<std::string> namesInProject;
    for (const TextureAsset& asset : model.textures) namesInProject.push_back(asset.name);

    for (const QString& rawPath : paths) {
        const QString path = QDir::cleanPath(QFileInfo(rawPath).absoluteFilePath());
        if (path.isEmpty() || !QFileInfo(path).isFile()) {
            failures << QStringLiteral("%1: файл не найден").arg(rawPath);
            continue;
        }
        bool alreadyPending = false;
        for (const Pending& entry : pending) {
            if (entry.sourcePath == path) {
                alreadyPending = true;
                break;
            }
        }
        if (alreadyPending) continue;
        bool reused = false;
        for (const TextureAsset& asset : model.textures) {
            if (asset.originalPath.empty()) continue;
            if (QDir::cleanPath(QFileInfo(QString::fromStdString(asset.originalPath)).absoluteFilePath()) == path) {
                pending.push_back({asset, path});
                reused = true;
                break;
            }
        }
        if (reused) continue;
        std::string base = sanitizeAssetName(QFileInfo(path).fileName()).toStdString();
        if (base.empty()) base = "texture.png";
        // Avoid duplicates inside this batch as well as against the project.
        std::string logical = base;
        for (int suffix = 2;; ++suffix) {
            bool taken = false;
            for (const std::string& existing : namesInProject) {
                if (existing == logical) {
                    taken = true;
                    break;
                }
            }
            if (!taken) break;
            const size_t dot = base.rfind('.');
            logical = dot == std::string::npos
                          ? base + "_" + std::to_string(suffix)
                          : base.substr(0, dot) + "_" + std::to_string(suffix) + base.substr(dot);
        }
        namesInProject.push_back(logical);
        Result<TextureAsset> loaded = loadTextureAsset(path.toStdString(), logical);
        if (!loaded) {
            failures << QStringLiteral("%1: %2").arg(path, firstErrorMessage(loaded.diagnostics));
            continue;
        }
        pending.push_back({std::move(*loaded), path});
    }

    if (pending.empty()) {
        const QString message = failures.isEmpty()
                                    ? QStringLiteral("Нечего импортировать.")
                                    : QStringLiteral("Не удалось импортировать текстуры:\n%1")
                                          .arg(failures.join(QStringLiteral("\n")));
        QMessageBox::warning(q, QStringLiteral("Импорт текстуры"), message);
        return false;
    }

    const std::string assignedName = pending.back().asset.name;
    const std::string oldSlot =
        assignSlotTo == 1 ? model.texture1 : (assignSlotTo == 2 ? model.texture2 : std::string());
    const bool ok = ctx->commit(
        pending.size() > 1 ? QStringLiteral("Импорт текстур") : QStringLiteral("Импорт текстуры"),
        [&](Model& m) -> bool {
            for (Pending& entry : pending) {
                bool already = false;
                for (const TextureAsset& existing : m.textures) {
                    if (!entry.asset.originalPath.empty() && existing.originalPath == entry.asset.originalPath) {
                        already = true;
                        break;
                    }
                }
                if (!already) m.textures.push_back(std::move(entry.asset));
            }
            if (assignSlotTo == 1 || assignSlotTo == 2) {
                std::string& slot = assignSlotTo == 2 ? m.texture2 : m.texture1;
                slot = assignedName;
                if (!m.materials.empty()) {
                    std::string& field =
                        assignSlotTo == 2 ? m.materials[0].otherTexture : m.materials[0].colorTexture;
                    if (field.empty() || field == oldSlot) field = assignedName;
                }
            }
            return true;
        });
    if (!ok) {
        refresh();
        return false;
    }
    selectedTexture = -1;
    selectedTextureName = assignedName;
    refresh();

    if (!failures.isEmpty()) {
        QMessageBox::warning(q, QStringLiteral("Импорт текстуры"),
                             QStringLiteral("Часть файлов не импортирована:\n%1").arg(failures.join(QStringLiteral("\n"))));
    }
    ctx->setStatusMessage(pending.size() > 1
                              ? QStringLiteral("Импортировано текстур: %1").arg(static_cast<int>(pending.size()))
                              : QStringLiteral("Текстура импортирована: %1").arg(QString::fromStdString(assignedName)));
    return true;
}

void TexturePanel::Impl::onImportTexture() {
    if (busy) return;
    const QStringList paths = QFileDialog::getOpenFileNames(
        q, QStringLiteral("Импорт текстур"), QString(),
        QStringLiteral("Текстуры (*.png *.jpg *.jpeg *.tga *.dds *.bmp);;Все файлы (*)"));
    if (!paths.isEmpty()) importTextureFiles(paths, 0);
}

void TexturePanel::Impl::onCreateTexture() {
    if (busy) return;
    const Model& model = ctx->document().model();
    CreateTextureDialog dialog(model, q);
    if (dialog.exec() != QDialog::Accepted) return;
    const CreateTextureRequest request = dialog.request();
    TextureImage image =
        makeSolidImage(request.width, request.height, request.r, request.g, request.b,
                       request.rgba ? request.a : 255);
    if (!image.valid()) {
        QMessageBox::warning(q, QStringLiteral("Создать текстуру"),
                             QStringLiteral("Некорректные размеры изображения."));
        return;
    }
    Result<TextureAsset> created = createTextureAsset(request.name, image, request.format);
    if (!created) {
        QMessageBox::warning(q, QStringLiteral("Создать текстуру"),
                             withDiagnostics(QStringLiteral("Не удалось создать текстуру."), created.diagnostics));
        return;
    }
    TextureAsset asset = std::move(*created);
    int existing = -1;
    for (int i = 0; i < static_cast<int>(model.textures.size()); ++i) {
        if (model.textures[i].name == asset.name) {
            existing = i;
            break;
        }
    }
    if (existing >= 0 && !request.replaceExisting) {
        const auto answer = QMessageBox::question(
            q, QStringLiteral("Создать текстуру"),
            QStringLiteral("Текстура с именем «%1» уже существует. Заменить её?")
                .arg(QString::fromStdString(asset.name)));
        if (answer != QMessageBox::Yes) return;
    }
    const std::string newName = asset.name;
    const int assignSlotTo = request.assignSlot;
    const std::string oldSlot =
        assignSlotTo == 1 ? model.texture1 : (assignSlotTo == 2 ? model.texture2 : std::string());
    const bool ok = ctx->commit(existing >= 0 ? QStringLiteral("Заменить текстуру")
                                             : QStringLiteral("Создать текстуру"),
                                [&](Model& m) -> bool {
                                    if (existing >= 0) {
                                        if (existing >= static_cast<int>(m.textures.size())) return false;
                                        asset.originalPath = m.textures[existing].originalPath;
                                        m.textures[existing] = std::move(asset);
                                    } else {
                                        m.textures.push_back(std::move(asset));
                                    }
                                    if (assignSlotTo == 1 || assignSlotTo == 2) {
                                        std::string& slot = assignSlotTo == 2 ? m.texture2 : m.texture1;
                                        slot = newName;
                                        if (!m.materials.empty()) {
                                            std::string& field = assignSlotTo == 2 ? m.materials[0].otherTexture
                                                                                  : m.materials[0].colorTexture;
                                            if (field.empty() || field == oldSlot) field = newName;
                                        }
                                    }
                                    return true;
                                });
    if (!ok) {
        refresh();
        return;
    }
    selectedTexture = -1;
    selectedTextureName = newName;
    refresh();
    ctx->setStatusMessage(QStringLiteral("Текстура создана: %1").arg(QString::fromStdString(newName)));
}

void TexturePanel::Impl::deleteTextureAt(int index) {
    if (busy) return;
    const Model& model = ctx->document().model();
    if (index < 0 || index >= static_cast<int>(model.textures.size())) return;
    const TextureAsset& asset = model.textures[index];
    const std::string name = asset.name;
    const QString nameQ = QString::fromStdString(name);

    const auto matchesAsset = [&](const std::string& reference) {
        return !reference.empty() && findTexture(model, reference) == &asset;
    };
    QStringList usedBy;
    if (matchesAsset(model.texture1)) usedBy << QStringLiteral("Texture1");
    if (matchesAsset(model.texture2)) usedBy << QStringLiteral("Texture2");
    for (const Material& material : model.materials) {
        const QString materialName = QString::fromStdString(material.name);
        if (matchesAsset(material.colorTexture)) usedBy << QStringLiteral("материал «%1» (colorTexture)").arg(materialName);
        if (matchesAsset(material.otherTexture)) usedBy << QStringLiteral("материал «%1» (otherTexture)").arg(materialName);
    }
    if (!usedBy.isEmpty()) {
        const QString message = QStringLiteral("Текстура «%1» используется: %2. Удаление отменено.")
                                    .arg(nameQ, usedBy.join(QStringLiteral(", ")));
        ctx->setStatusMessage(message, 8000);
        QMessageBox::information(q, QStringLiteral("Удаление текстуры"), message);
        return;
    }

    const bool ok = ctx->commit(QStringLiteral("Удалить текстуру"), [&](Model& m) -> bool {
        if (index < 0 || index >= static_cast<int>(m.textures.size())) return false;
        m.textures.erase(m.textures.begin() + index);
        return true;
    });
    if (!ok) {
        refresh();
        return;
    }
    selectedTexture = -1;
    selectedTextureName.clear();
    decodedCache.erase(name);
    thumbnailCache.erase(name);
    refresh();
    ctx->setStatusMessage(QStringLiteral("Текстура удалена из проекта: %1 (файл на диске не изменён).").arg(nameQ));
}

void TexturePanel::Impl::onDeleteTexture() {
    deleteTextureAt(selectedTexture);
}

void TexturePanel::Impl::exportTextureAt(int index) {
    if (busy) return;
    const Model& model = ctx->document().model();
    if (index < 0 || index >= static_cast<int>(model.textures.size())) return;
    const TextureAsset& asset = model.textures[index];

    QString suggested = QFileInfo(QString::fromStdString(asset.name)).fileName();
    if (suggested.isEmpty()) suggested = QStringLiteral("texture.png");
    QString selectedFilter = QStringLiteral("PNG (*.png)");
    QString path = QFileDialog::getSaveFileName(
        q, QStringLiteral("Экспорт текстуры"), suggested,
        QStringLiteral("PNG (*.png);;TGA (*.tga);;Все файлы (*)"), &selectedFilter);
    if (path.isEmpty()) return;

    QString extension = QFileInfo(path).suffix().toLower();
    if (extension.isEmpty()) {
        extension = selectedFilter.startsWith(QStringLiteral("TGA")) ? QStringLiteral("tga")
                                                                     : QStringLiteral("png");
        path += QLatin1Char('.') + extension;
    }

    const auto fail = [&](const QString& reason) {
        ctx->setStatusMessage(QStringLiteral("Не удалось экспортировать текстуру: %1").arg(reason), 8000);
        QMessageBox::warning(q, QStringLiteral("Экспорт текстуры"),
                             QStringLiteral("Не удалось экспортировать текстуру:\n%1").arg(reason));
    };

    TextureExportOptions options;
    options.format = extension == QStringLiteral("png") ? TextureExportFormat::Png : TextureExportFormat::Tga;
    options.colorDepth = model.exportSettings.textureColorDepth;
    options.preserveAlpha = model.exportSettings.texturePreserveAlpha;
    options.rleCompression = model.exportSettings.textureRleCompression;
    bool convert = model.exportSettings.textureConvertOnExport;
    if (extension == QStringLiteral("png") || extension == QStringLiteral("tga")) {
        // Conversion settings live in an export dialog (the panel no longer
        // hosts the old "Экспорт текстур S3O" group).
        QDialog optionsDialog(q);
        optionsDialog.setWindowTitle(QStringLiteral("Экспорт текстуры"));
        auto* optionsLayout = new QVBoxLayout(&optionsDialog);
        auto* optionsWidget = new TextureExportOptionsWidget(&optionsDialog);
        optionsWidget->setObjectName(QStringLiteral("rmeTextureExportOptions"));
        optionsWidget->setOptions(options);
        optionsWidget->setConvertOnExport(convert);
        // The file extension already fixes the output format here.
        optionsWidget->setFormatLocked(true);
        optionsLayout->addWidget(optionsWidget);
        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &optionsDialog);
        buttons->button(QDialogButtonBox::Ok)->setText(QStringLiteral("Экспортировать"));
        buttons->button(QDialogButtonBox::Cancel)->setText(QStringLiteral("Отмена"));
        connect(buttons, &QDialogButtonBox::accepted, &optionsDialog, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, &optionsDialog, &QDialog::reject);
        optionsLayout->addWidget(buttons);
        if (optionsDialog.exec() != QDialog::Accepted) return;
        options = optionsWidget->options();
        options.format = extension == QStringLiteral("png") ? TextureExportFormat::Png : TextureExportFormat::Tga;
        convert = optionsWidget->convertOnExport();
    }

    std::vector<uint8_t> bytes;
    if ((extension == QStringLiteral("png") || extension == QStringLiteral("tga")) && convert) {
        Result<TextureConversionResult> converted = convertTextureAsset(asset, options);
        if (!converted) {
            fail(withDiagnostics(QStringLiteral("не удалось преобразовать изображение."), converted.diagnostics));
            return;
        }
        bytes = std::move(converted->data);
    } else {
        if (asset.data.empty()) {
            fail(QStringLiteral("текстура не содержит данных."));
            return;
        }
        bytes = asset.data;
    }

    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        fail(QStringLiteral("не удалось открыть файл %1: %2").arg(path, file.errorString()));
        return;
    }
    const qint64 expected = static_cast<qint64>(bytes.size());
    const qint64 written = bytes.empty() ? 0 : file.write(reinterpret_cast<const char*>(bytes.data()), expected);
    if (written != expected) {
        const QString reason = file.errorString().isEmpty() ? QStringLiteral("ошибка записи.") : file.errorString();
        file.cancelWriting();
        fail(QStringLiteral("ошибка записи в %1: %2").arg(path, reason));
        return;
    }
    if (!file.commit()) {
        fail(QStringLiteral("не удалось сохранить файл %1: %2").arg(path, file.errorString()));
        return;
    }
    ctx->setStatusMessage(QStringLiteral("Текстура экспортирована: %1").arg(path));
}

void TexturePanel::Impl::onExportTexture() {
    exportTextureAt(selectedTexture);
}

void TexturePanel::Impl::assignTextureToSlot(int index, int which) {
    const Model& model = ctx->document().model();
    if (index < 0 || index >= static_cast<int>(model.textures.size())) return;
    assignSlot(which, model.textures[index].name,
               which == 1 ? QStringLiteral("Назначить Texture1") : QStringLiteral("Назначить Texture2"));
}

void TexturePanel::Impl::renameTexture(int index) {
    if (busy) return;
    const Model& model = ctx->document().model();
    if (index < 0 || index >= static_cast<int>(model.textures.size())) return;
    const QString oldName = QString::fromStdString(model.textures[index].name);
    bool accepted = false;
    const QString raw = QInputDialog::getText(q, QStringLiteral("Переименовать текстуру"), QStringLiteral("Новое имя:"),
                                             QLineEdit::Normal, oldName, &accepted);
    if (!accepted) return;
    const QString newName = raw.trimmed();
    if (newName.isEmpty() || newName == oldName) return;
    for (int i = 0; i < static_cast<int>(model.textures.size()); ++i) {
        if (i != index && QString::fromStdString(model.textures[i].name) == newName) {
            QMessageBox::warning(q, QStringLiteral("Переименовать текстуру"),
                                 QStringLiteral("Текстура с именем «%1» уже существует.").arg(newName));
            return;
        }
    }
    decodedCache.erase(oldName.toStdString());
    decodedCache.erase(newName.toStdString());
    const bool ok = ctx->commit(QStringLiteral("Переименовать текстуру"), [&](Model& m) -> bool {
        if (index >= static_cast<int>(m.textures.size())) return false;
        TextureAsset& target = m.textures[index];
        if (target.name != oldName.toStdString()) return false;
        const std::string old = target.name;
        const std::string next = newName.toStdString();
        const auto updateReference = [&](std::string& reference) {
            if (reference.empty()) return;
            if (reference == old || findTexture(m, reference) == &target) reference = next;
        };
        updateReference(m.texture1);
        updateReference(m.texture2);
        for (Material& material : m.materials) {
            updateReference(material.colorTexture);
            updateReference(material.otherTexture);
        }
        target.name = next;
        return true;
    });
    if (ok) {
        selectedTextureName = newName.toStdString();
        selectedTexture = -1;
    }
    refresh();
}

void TexturePanel::Impl::duplicateTexture(int index) {
    if (busy) return;
    const Model& model = ctx->document().model();
    if (index < 0 || index >= static_cast<int>(model.textures.size())) return;
    TextureAsset copy = model.textures[index];
    {
        const QFileInfo info(QString::fromStdString(copy.name));
        const QString stem = info.completeBaseName().isEmpty() ? QStringLiteral("texture") : info.completeBaseName();
        const QString suffix = info.suffix();
        const QString base = suffix.isEmpty() ? stem + QStringLiteral("_copy")
                                             : stem + QStringLiteral("_copy.") + suffix;
        copy.name = uniqueTextureName(model, base.toStdString());
    }
    copy.originalPath.clear(); // the duplicate is an independent project asset
    const std::string newName = copy.name;
    const bool ok = ctx->commit(QStringLiteral("Дублировать текстуру"), [&](Model& m) -> bool {
        m.textures.push_back(copy);
        return true;
    });
    if (!ok) {
        refresh();
        return;
    }
    selectedTextureName = newName;
    selectedTexture = -1;
    refresh();
    ctx->setStatusMessage(QStringLiteral("Текстура продублирована: %1").arg(QString::fromStdString(newName)));
}

void TexturePanel::Impl::onTextureContextMenu(const QPoint& pos) {
    QTreeWidgetItem* item = textureTree->itemAt(pos);
    if (!item) return;
    textureTree->setCurrentItem(item);
    const int index = selectedTexture;
    const Model& model = ctx->document().model();
    if (index < 0 || index >= static_cast<int>(model.textures.size())) return;
    const bool idle = !busy;

    QMenu menu(q);
    QAction* assign1 = menu.addAction(QStringLiteral("Назначить в Texture1"));
    QAction* assign2 = menu.addAction(QStringLiteral("Назначить в Texture2"));
    menu.addSeparator();
    QAction* rename = menu.addAction(QStringLiteral("Переименовать…"));
    QAction* duplicate = menu.addAction(QStringLiteral("Дублировать"));
    QAction* exportAction = menu.addAction(QStringLiteral("Экспортировать…"));
    QAction* optimize = menu.addAction(QStringLiteral("Оптимизировать…"));
    menu.addSeparator();
    QAction* remove = menu.addAction(QStringLiteral("Удалить"));
    for (QAction* action : {assign1, assign2, rename, duplicate, exportAction, optimize, remove}) {
        action->setEnabled(idle);
    }

    QAction* chosen = menu.exec(textureTree->mapToGlobal(pos));
    if (!chosen) return;
    if (chosen == assign1) {
        assignTextureToSlot(index, 1);
    } else if (chosen == assign2) {
        assignTextureToSlot(index, 2);
    } else if (chosen == rename) {
        renameTexture(index);
    } else if (chosen == duplicate) {
        duplicateTexture(index);
    } else if (chosen == exportAction) {
        exportTextureAt(index);
    } else if (chosen == optimize) {
        optimizeTextureAt(index);
    } else if (chosen == remove) {
        deleteTextureAt(index);
    }
}

// ===========================================================================
// Preview and Team Color
// ===========================================================================

int TexturePanel::Impl::teamColorTextureIndex(const Model& model) const {
    const TextureAsset* asset = findTexture(model, model.texture1);
    if (!asset && !model.materials.empty()) asset = findTexture(model, model.materials[0].colorTexture);
    if (!asset) return -1;
    for (int i = 0; i < static_cast<int>(model.textures.size()); ++i) {
        if (&model.textures[i] == asset) return i;
    }
    return -1;
}

void TexturePanel::Impl::refreshPreview(const Model& model) {
    const int source = previewSourceCombo->currentData().toInt();
    const int modeIndex = previewModeCombo->currentData().toInt();
    QImage image;
    QString error;

    const TextureAsset* asset = nullptr;
    if (source == 0) {
        asset = findTexture(model, model.texture1);
        if (!asset) error = QStringLiteral("Texture1 не назначена или не найдена в проекте.");
    } else if (source == 1) {
        asset = findTexture(model, model.texture2);
        if (!asset) error = QStringLiteral("Texture2 не назначена или не найдена в проекте.");
    } else if (source == 2) {
        if (selectedTexture >= 0 && selectedTexture < static_cast<int>(model.textures.size())) {
            asset = &model.textures[selectedTexture];
        } else {
            error = QStringLiteral("Текстура проекта не выбрана.");
        }
    } else {
        const TextureAsset* tex1 = findTexture(model, model.texture1);
        const TextureAsset* tex2 = findTexture(model, model.texture2);
        if (!tex1) {
            error = QStringLiteral("Texture1 не назначена — итоговый материал недоступен.");
        } else {
            const DecodedTexture& decoded1 = decodedTexture(*tex1);
            if (!decoded1.valid) {
                error = decoded1.error;
            } else if (modeIndex == 6) {
                // Team Color Mask mode is applied by the preview widget from
                // the alpha channel of the source image.
                image = qImageFromTexture(decoded1.image);
            } else {
                // Copy before decoding texture2: the cache may rehash and
                // invalidate the reference.
                const TextureImage first = decoded1.image;
                TextureImage second;
                bool hasSecond = false;
                if (tex2) {
                    const DecodedTexture& decoded2 = decodedTexture(*tex2);
                    if (decoded2.valid) {
                        second = decoded2.image;
                        hasSecond = true;
                    }
                }
                const Vec3 teamColorVec(static_cast<float>(teamColor.redF()),
                                        static_cast<float>(teamColor.greenF()),
                                        static_cast<float>(teamColor.blueF()));
                image = qImageFromTexture(
                    makeFinalMaterialPreview(first, hasSecond ? &second : nullptr, teamColorVec));
            }
        }
    }

    if (asset) {
        const DecodedTexture& decoded = decodedTexture(*asset);
        if (!decoded.valid) {
            error = decoded.error;
        } else {
            // Team Color Mask mode is applied by the preview widget from the
            // alpha channel; pass the original image so the mask is not lost.
            image = qImageFromTexture(decoded.image);
        }
    }

    TexturePreviewWidget::Mode widgetMode = TexturePreviewWidget::Mode::Rgba;
    switch (modeIndex) {
        case 0: widgetMode = TexturePreviewWidget::Mode::Rgb; break;
        case 1: widgetMode = TexturePreviewWidget::Mode::Rgba; break;
        case 2: widgetMode = TexturePreviewWidget::Mode::Red; break;
        case 3: widgetMode = TexturePreviewWidget::Mode::Green; break;
        case 4: widgetMode = TexturePreviewWidget::Mode::Blue; break;
        case 5: widgetMode = TexturePreviewWidget::Mode::Alpha; break;
        case 6: widgetMode = TexturePreviewWidget::Mode::TeamColorMask; break;
        default: break;
    }
    texturePreview->setTeamColor(teamColor);
    texturePreview->setMode(widgetMode);
    texturePreview->setImage(image);
    if (detachedPreview) {
        detachedPreview->setTeamColor(teamColor);
        detachedPreview->setMode(widgetMode);
        detachedPreview->setImage(image);
    }
    originalImage = image;
    previewError = error;
    if (previewMessage) {
        previewMessage->setText(error.isEmpty()
                                    ? (image.isNull() ? QStringLiteral("Нет изображения для предпросмотра.")
                                                     : QStringLiteral("%1×%2").arg(image.width()).arg(image.height()))
                                    : error);
    }
    updateUvPreview(model, image);
}

void TexturePanel::Impl::updateAtlasPreview(const Model& model) {
    if (!atlasPreview || !atlasStatus) return;
    // The atlas only depends on the model: skip the image copy on selection
    // changes, which share the document revision.
    const uint64_t revision = ctx->document().revision();
    if (revision == atlasPreviewRevision) return;
    atlasPreviewRevision = revision;

    const TextureAsset* asset = nullptr;
    for (const Material& material : model.materials) {
        if (material.name != "atlas") continue;
        asset = findTexture(model, material.colorTexture);
        if (asset) break;
    }
    if (!asset) {
        for (const TextureAsset& texture : model.textures) {
            if (QString::fromStdString(texture.name).contains(QStringLiteral("atlas"), Qt::CaseInsensitive)) {
                asset = &texture;
                break;
            }
        }
    }
    if (!asset) {
        atlasPreview->setImage(QImage());
        atlasStatus->setText(QStringLiteral("Атлас ещё не создан."));
        return;
    }

    const DecodedTexture& decoded = decodedTexture(*asset);
    if (!decoded.valid) {
        atlasPreview->setImage(QImage());
        atlasStatus->setText(QStringLiteral("Не удалось декодировать атлас «%1»: %2")
                                 .arg(QString::fromStdString(asset->name), decoded.error));
        return;
    }
    atlasPreview->setMode(TexturePreviewWidget::Mode::Rgba);
    atlasPreview->setCheckerboard(true);
    atlasPreview->setImage(qImageFromTexture(decoded.image));
    atlasStatus->setText(QStringLiteral("Атлас: %1, %2×%3")
                             .arg(QString::fromStdString(asset->name))
                             .arg(decoded.image.width)
                             .arg(decoded.image.height));
}

void TexturePanel::Impl::onPreviewSourceChanged() {
    if (refreshing) return;
    refreshPreview(ctx->document().model());
}

void TexturePanel::Impl::onPreviewModeChanged() {
    if (refreshing) return;
    refreshPreview(ctx->document().model());
}

void TexturePanel::Impl::openDetachedPreview() {
    if (detachedPreviewDialog) {
        detachedPreviewDialog->raise();
        detachedPreviewDialog->activateWindow();
        return;
    }
    auto* dialog = new QDialog(q);
    dialog->setObjectName(QStringLiteral("rmeDetachedPreviewDialog"));
    dialog->setWindowTitle(QStringLiteral("Предпросмотр текстуры"));
    dialog->resize(640, 520);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    auto* layout = new QVBoxLayout(dialog);
    detachedPreview = new TexturePreviewWidget(dialog);
    detachedPreview->setObjectName(QStringLiteral("rmeDetachedPreview"));
    detachedPreview->setCheckerboard(checkerCheck->isChecked());
    layout->addWidget(detachedPreview);
    detachedPreviewDialog = dialog;
    dialog->show();
    refreshPreview(ctx->document().model());
}

void TexturePanel::Impl::updateTeamColorButton() {
    const QString hex = teamColor.name(QColor::HexRgb);
    const int luminance = teamColor.red() * 299 + teamColor.green() * 587 + teamColor.blue() * 114;
    const QString foreground = luminance > 140000 ? QStringLiteral("#111111") : QStringLiteral("#f5f5f5");
    teamColorButton->setText(QStringLiteral("Цвет…"));
    teamColorButton->setStyleSheet(
        QStringLiteral("QPushButton { background-color: %1; color: %2; border: 1px solid #555; border-radius: 3px; "
                       "padding: 3px 10px; }")
            .arg(hex, foreground));
    teamColorButton->setToolTip(
        QStringLiteral("Цвет команды для предпросмотра Team Color и 3D-вьюпорта: %1 (нажмите, чтобы изменить).").arg(hex));
}

void TexturePanel::Impl::updateTeamColorControls(const Model& model) {
    const int index = teamColorTextureIndex(model);
    if (index < 0) {
        teamColorStatus->setText(
            QStringLiteral("Team Color: нет основной текстуры. Назначьте Texture1, чтобы редактировать маску."));
        teamColorStatus->setToolTip(QString());
        teamColorWarning->setVisible(false);
        disableTeamColorButton->setVisible(true);
        return;
    }
    const TextureAsset& asset = model.textures[index];
    const DecodedTexture& decoded = decodedTexture(asset);
    if (!decoded.valid) {
        teamColorStatus->setText(QStringLiteral("Team Color: не удалось декодировать «%1»: %2")
                                     .arg(QString::fromStdString(asset.name), decoded.error));
        teamColorStatus->setToolTip(QString());
        teamColorWarning->setVisible(false);
        return;
    }
    const AlphaStats stats = alphaStats(decoded.image);
    teamColorStatus->setText(QStringLiteral("Team Color: %1 (%2×%3), маска: %4/%5 пикс.")
                                 .arg(QString::fromStdString(asset.name))
                                 .arg(decoded.image.width)
                                 .arg(decoded.image.height)
                                 .arg(static_cast<qulonglong>(stats.totalPixels - stats.transparentPixels))
                                 .arg(static_cast<qulonglong>(stats.totalPixels)));
    teamColorStatus->setToolTip(
        QStringLiteral("alpha>0 у %1 из %2 пикселей; полностью прозрачных — %3, полностью непрозрачных — %4, "
                       "промежуточных — %5; средняя alpha — %6.")
            .arg(static_cast<qulonglong>(stats.totalPixels - stats.transparentPixels))
            .arg(static_cast<qulonglong>(stats.totalPixels))
            .arg(static_cast<qulonglong>(stats.transparentPixels))
            .arg(static_cast<qulonglong>(stats.opaquePixels))
            .arg(static_cast<qulonglong>(stats.partialPixels))
            .arg(stats.average, 0, 'f', 1));
    const bool fullyOpaque = stats.fullyOpaque();
    teamColorWarning->setVisible(fullyOpaque);
    disableTeamColorButton->setVisible(true);
}

void TexturePanel::Impl::onTeamColorChanged(int index) {
    QColor color = teamColor;
    switch (index) {
        case 0: color = QColor(QStringLiteral("#e04040")); break;
        case 1: color = QColor(QStringLiteral("#4060e0")); break;
        case 2: color = QColor(QStringLiteral("#40a040")); break;
        case 3: color = QColor(QStringLiteral("#e0c040")); break;
        case 4: color = QColor(QStringLiteral("#ffffff")); break;
        case 5: {
            const QColor chosen = QColorDialog::getColor(teamColor, q, QStringLiteral("Цвет команды"));
            if (!chosen.isValid()) {
                const QSignalBlocker blocker(teamColorCombo);
                int restore = teamColorCombo->count() - 1;
                for (int i = 0; i < teamColorCombo->count(); ++i) {
                    const QString data = teamColorCombo->itemData(i).toString();
                    if (!data.isEmpty() && QColor(data) == teamColor) {
                        restore = i;
                        break;
                    }
                }
                teamColorCombo->setCurrentIndex(restore);
                return;
            }
            color = chosen;
            break;
        }
        default: return;
    }
    teamColor = color;
    updateTeamColorButton();
    {
        const QSignalBlocker blocker(teamColorCombo);
        teamColorCombo->setCurrentIndex(index);
    }
    if (auto* viewport = ctx->viewport()) {
        renderer::ViewportOptions options = viewport->viewportOptions();
        options.teamColor = Vec3(static_cast<float>(color.redF()), static_cast<float>(color.greenF()),
                                 static_cast<float>(color.blueF()));
        viewport->setViewportOptions(options);
        viewport->update();
    }
    refreshPreview(ctx->document().model());
}

void TexturePanel::Impl::replaceTexturePixels(int index, const TextureImage& image, const QString& label) {
    const Model& model = ctx->document().model();
    if (index < 0 || index >= static_cast<int>(model.textures.size())) return;
    const TextureAsset& asset = model.textures[index];
    const std::string oldName = asset.name;
    Result<TextureAsset> replaced = replaceTextureAssetImage(asset, image);
    if (!replaced) {
        QMessageBox::warning(q, label,
                             withDiagnostics(QStringLiteral("Не удалось изменить изображение «%1».")
                                                 .arg(QString::fromStdString(oldName)),
                                             replaced.diagnostics));
        return;
    }
    TextureAsset updated = std::move(*replaced);
    if (updated.name != oldName) {
        // The format fallback may have changed the extension; keep names unique.
        updated.name = uniqueTextureName(model, updated.name);
    }
    const bool renamed = updated.name != oldName;
    decodedCache.erase(oldName);
    if (renamed) {
        decodedCache.erase(updated.name);
    }
    const bool ok = ctx->commit(label, [&](Model& m) -> bool {
        if (index >= static_cast<int>(m.textures.size())) return false;
        if (m.textures[index].name != oldName) return false;
        TextureAsset& target = m.textures[index];
        if (renamed) {
            const auto updateReference = [&](std::string& reference) {
                if (reference.empty()) return;
                if (reference == oldName || findTexture(m, reference) == &target) reference = updated.name;
            };
            updateReference(m.texture1);
            updateReference(m.texture2);
            for (Material& material : m.materials) {
                updateReference(material.colorTexture);
                updateReference(material.otherTexture);
            }
        }
        target = std::move(updated);
        return true;
    });
    if (!ok) {
        refresh();
        return;
    }
    ctx->setStatusMessage(QStringLiteral("%1: %2").arg(label, QString::fromStdString(oldName)));
}

void TexturePanel::Impl::applyTeamColorOperation(int op) {
    if (busy) return;
    const Model& model = ctx->document().model();
    const int index = teamColorTextureIndex(model);
    if (index < 0) {
        QMessageBox::information(q, QStringLiteral("Team Color"),
                                 QStringLiteral("Сначала назначьте основную текстуру в Texture1."));
        return;
    }
    const DecodedTexture& decoded = decodedTexture(model.textures[index]);
    if (!decoded.valid) {
        QMessageBox::warning(q, QStringLiteral("Team Color"), decoded.error);
        return;
    }
    switch (op) {
        case 0:
            replaceTexturePixels(index, fillAlpha(decoded.image, 0), QStringLiteral("Отключить Team Color"));
            break;
        case 1:
            replaceTexturePixels(index, fillAlpha(decoded.image, 255), QStringLiteral("Полный Team Color"));
            break;
        case 2:
            replaceTexturePixels(index, invertAlpha(decoded.image), QStringLiteral("Инвертировать Team Color"));
            break;
        default: break;
    }
}

void TexturePanel::Impl::importTeamColorMask() {
    if (busy) return;
    const Model& model = ctx->document().model();
    const int index = teamColorTextureIndex(model);
    if (index < 0) return;
    const DecodedTexture& decoded = decodedTexture(model.textures[index]);
    if (!decoded.valid) return;

    const QString path = QFileDialog::getOpenFileName(
        q, QStringLiteral("Импортировать маску Team Color"), QString(),
        QStringLiteral("Изображения (*.png *.jpg *.jpeg *.tga *.bmp *.dds);;Все файлы (*)"));
    if (path.isEmpty()) return;
    Result<TextureAsset> maskAsset = loadTextureAsset(path.toStdString());
    if (!maskAsset) {
        QMessageBox::warning(q, QStringLiteral("Импорт маски"),
                             withDiagnostics(QStringLiteral("Не удалось прочитать маску «%1».").arg(path),
                                             maskAsset.diagnostics));
        return;
    }
    Result<TextureImage> maskImage = decodeTextureAsset(*maskAsset);
    if (!maskImage || !maskImage->valid()) {
        QMessageBox::warning(q, QStringLiteral("Импорт маски"),
                             QStringLiteral("Не удалось декодировать маску «%1».").arg(path));
        return;
    }
    replaceTexturePixels(index, applyAlphaMask(decoded.image, *maskImage),
                         QStringLiteral("Импортировать маску Team Color"));
}

void TexturePanel::Impl::exportTeamColorMask() {
    if (busy) return;
    const Model& model = ctx->document().model();
    const int index = teamColorTextureIndex(model);
    if (index < 0) return;
    const DecodedTexture& decoded = decodedTexture(model.textures[index]);
    if (!decoded.valid) return;

    QString suggested = QString::fromStdString(model.name);
    if (suggested.isEmpty()) suggested = QStringLiteral("unit");
    suggested += QStringLiteral("_teammask.png");
    QString path = QFileDialog::getSaveFileName(q, QStringLiteral("Экспортировать маску Team Color"), suggested,
                                                QStringLiteral("PNG (*.png)"));
    if (path.isEmpty()) return;
    if (QFileInfo(path).suffix().isEmpty()) path += QStringLiteral(".png");

    Result<std::vector<uint8_t>> encoded = encodePng(alphaMaskImage(decoded.image));
    if (!encoded) {
        QMessageBox::warning(q, QStringLiteral("Экспорт маски"),
                             withDiagnostics(QStringLiteral("Не удалось закодировать маску."), encoded.diagnostics));
        return;
    }
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) ||
        file.write(reinterpret_cast<const char*>(encoded->data()), static_cast<qint64>(encoded->size())) !=
            static_cast<qint64>(encoded->size()) ||
        !file.commit()) {
        QMessageBox::warning(q, QStringLiteral("Экспорт маски"),
                             QStringLiteral("Не удалось записать «%1»: %2").arg(path, file.errorString()));
        return;
    }
    ctx->setStatusMessage(QStringLiteral("Маска Team Color экспортирована: %1").arg(path));
}

void TexturePanel::Impl::viewTeamColorMask() {
    const Model& model = ctx->document().model();
    {
        const QSignalBlocker sourceBlocker(previewSourceCombo);
        const QSignalBlocker modeBlocker(previewModeCombo);
        const int source = previewSourceCombo->findData(0);
        const int mode = previewModeCombo->findData(6);
        if (source >= 0) previewSourceCombo->setCurrentIndex(source);
        if (mode >= 0) previewModeCombo->setCurrentIndex(mode);
    }
    previewTabs->setCurrentIndex(0);
    refreshPreview(model);
}

// ===========================================================================
// Texture2 generation
// ===========================================================================

std::string TexturePanel::Impl::defaultTexture2Name(const Model& model) const {
    std::string base = model.name.empty() ? std::string("unit") : model.name;
    const size_t slash = base.find_last_of("/\\");
    if (slash != std::string::npos) base.erase(0, slash + 1);
    const size_t dot = base.rfind('.');
    if (dot != std::string::npos && dot > 0) base.erase(dot);
    std::string sanitized = sanitizeAssetName(QString::fromStdString(base)).toStdString();
    if (sanitized.empty() || sanitized == "texture.png") sanitized = "unit";
    QString format = texture2FormatCombo ? texture2FormatCombo->currentData().toString() : QStringLiteral("tga");
    if (format != QStringLiteral("png") && format != QStringLiteral("tga")) format = QStringLiteral("tga");
    return sanitized + "_tex2." + format.toStdString();
}

void TexturePanel::Impl::refreshTexture2Defaults(const Model& model) {
    const bool firstRefresh = !texture2Initialized;
    if (firstRefresh) {
        texture2Initialized = true;
        {
            const QSignalBlocker blocker(texture2FormatCombo);
            const int index = texture2FormatCombo->findData(QStringLiteral("tga"));
            if (index >= 0) texture2FormatCombo->setCurrentIndex(index);
        }
        onTexture2PresetChanged();
    }
    // Follow the project directory while the user has not chosen a custom one.
    const QString projectPath = QString::fromStdString(ctx->document().projectPath());
    const QString projectDirectory = projectPath.isEmpty() ? QString() : QFileInfo(projectPath).absolutePath();
    if (texture2FolderProjectPath != projectDirectory) {
        const QString currentFolder = texture2FolderEdit->text().trimmed();
        if (currentFolder.isEmpty() || currentFolder == texture2AutoFolder) {
            texture2FolderEdit->setText(projectDirectory);
        }
        texture2FolderProjectPath = projectDirectory;
        texture2AutoFolder = projectDirectory;
    }
    const QString autoName = QString::fromStdString(defaultTexture2Name(model));
    if (firstRefresh) {
        texture2NameEdit->setText(autoName);
    } else if (!texture2NameEdit->hasFocus() &&
               (texture2NameEdit->text().isEmpty() || texture2NameEdit->text() == texture2LastAutoName)) {
        // Only follow the model name while the user has not typed a custom one.
        texture2NameEdit->setText(autoName);
    }
    texture2LastAutoName = autoName;
}

void TexturePanel::Impl::onTexture2PresetChanged() {
    const auto preset = static_cast<Texture2Preset>(texture2PresetCombo->currentData().toInt());
    if (preset == Texture2Preset::Custom) {
        texture2PresetLabel->setText(
            QStringLiteral("Пользовательская: R=%1 G=%2 B=%3 A=%4")
                .arg(texture2RSpin->value())
                .arg(texture2GSpin->value())
                .arg(texture2BSpin->value())
                .arg(texture2ASpin->value()));
        return;
    }
    const Texture2PresetSettings settings = texture2PresetSettings(preset);
    {
        const QSignalBlocker r(texture2RSpin);
        const QSignalBlocker g(texture2GSpin);
        const QSignalBlocker b(texture2BSpin);
        const QSignalBlocker a(texture2ASpin);
        const QSignalBlocker size(texture2SizeCombo);
        texture2RSpin->setValue(settings.r);
        texture2GSpin->setValue(settings.g);
        texture2BSpin->setValue(settings.b);
        texture2ASpin->setValue(settings.a);
        texture2SizeCombo->setCurrentIndex(settings.useMainTextureSize ? 1 : 0);
    }
    onTexture2SizeChanged();
    texture2PresetLabel->setText(
        QStringLiteral("Пресет: R=%1 G=%2 B=%3 A=%4; размер %5×%6")
            .arg(settings.r)
            .arg(settings.g)
            .arg(settings.b)
            .arg(settings.a)
            .arg(texture2WidthSpin->value())
            .arg(texture2HeightSpin->value()));
}

void TexturePanel::Impl::onTexture2SizeChanged() {
    const int mode = texture2SizeCombo->currentData().toInt();
    if (mode == 2) {
        texture2WidthSpin->setEnabled(true);
        texture2HeightSpin->setEnabled(true);
        return;
    }
    texture2WidthSpin->setEnabled(false);
    texture2HeightSpin->setEnabled(false);
    int width = 16;
    int height = 16;
    if (mode == 1) {
        const Model& model = ctx->document().model();
        const TextureAsset* main = findTexture(model, model.texture1);
        if (!main && !model.materials.empty()) main = findTexture(model, model.materials[0].colorTexture);
        if (main) {
            const DecodedTexture& decoded = decodedTexture(*main);
            if (decoded.valid) {
                width = decoded.image.width;
                height = decoded.image.height;
            } else if (main->width > 0 && main->height > 0) {
                width = static_cast<int>(main->width);
                height = static_cast<int>(main->height);
            }
        }
        if (width <= 0 || height <= 0) {
            width = 256;
            height = 256;
            ctx->setStatusMessage(
                QStringLiteral("Основная текстура не найдена: для Texture2 используется 256×256."), 5000);
        }
    }
    const QSignalBlocker w(texture2WidthSpin);
    const QSignalBlocker h(texture2HeightSpin);
    texture2WidthSpin->setValue(width);
    texture2HeightSpin->setValue(height);
}

void TexturePanel::Impl::onTexture2ValueEdited() {
    const auto preset = static_cast<Texture2Preset>(texture2PresetCombo->currentData().toInt());
    if (preset != Texture2Preset::Custom) {
        const Texture2PresetSettings settings = texture2PresetSettings(preset);
        if (settings.r != texture2RSpin->value() || settings.g != texture2GSpin->value() ||
            settings.b != texture2BSpin->value() || settings.a != texture2ASpin->value()) {
            const QSignalBlocker blocker(texture2PresetCombo);
            texture2PresetCombo->setCurrentIndex(texture2PresetCombo->findData(static_cast<int>(Texture2Preset::Custom)));
        }
    }
    texture2PresetLabel->setText(
        QStringLiteral("Текущие значения: R=%1 G=%2 B=%3 A=%4; размер %5×%6")
            .arg(texture2RSpin->value())
            .arg(texture2GSpin->value())
            .arg(texture2BSpin->value())
            .arg(texture2ASpin->value())
            .arg(texture2WidthSpin->value())
            .arg(texture2HeightSpin->value()));
}

void TexturePanel::Impl::onTexture2FolderBrowse() {
    const QString directory = QFileDialog::getExistingDirectory(
        q, QStringLiteral("Папка сохранения Texture2"), texture2FolderEdit->text());
    if (!directory.isEmpty()) texture2FolderEdit->setText(QDir::toNativeSeparators(directory));
}

void TexturePanel::Impl::onGenerateTexture2() {
    if (busy) return;
    const Model& model = ctx->document().model();
    const int width = texture2WidthSpin->value();
    const int height = texture2HeightSpin->value();
    const TextureImage image = makeTexture2Image(width, height, static_cast<uint8_t>(texture2RSpin->value()),
                                                 static_cast<uint8_t>(texture2GSpin->value()),
                                                 static_cast<uint8_t>(texture2BSpin->value()),
                                                 static_cast<uint8_t>(texture2ASpin->value()));
    if (!image.valid()) {
        QMessageBox::warning(q, QStringLiteral("Создание Texture2"), QStringLiteral("Некорректное изображение."));
        return;
    }
    QString name = texture2NameEdit->text().trimmed();
    if (name.isEmpty()) name = QString::fromStdString(defaultTexture2Name(model));
    const QString format = texture2FormatCombo->currentData().toString();
    Result<TextureAsset> created = createTextureAsset(name.toStdString(), image, format.toStdString());
    if (!created) {
        QMessageBox::warning(q, QStringLiteral("Создание Texture2"),
                             withDiagnostics(QStringLiteral("Не удалось создать Texture2."), created.diagnostics));
        return;
    }
    TextureAsset asset = std::move(*created);

    int existing = -1;
    for (int i = 0; i < static_cast<int>(model.textures.size()); ++i) {
        if (model.textures[i].name == asset.name) {
            existing = i;
            break;
        }
    }
    const TextureAsset* slot2Asset = findTexture(model, model.texture2);
    if (existing < 0 && slot2Asset) {
        for (int i = 0; i < static_cast<int>(model.textures.size()); ++i) {
            if (&model.textures[i] == slot2Asset) {
                existing = i;
                break;
            }
        }
    }
    if (existing >= 0) {
        QMessageBox box(q);
        box.setWindowTitle(QStringLiteral("Создание Texture2"));
        box.setIcon(QMessageBox::Question);
        box.setText(QStringLiteral("Texture2 уже существует: «%1».")
                        .arg(QString::fromStdString(model.textures[existing].name)));
        box.setInformativeText(QStringLiteral("Заменить существующую текстуру, создать новую или отменить?"));
        QPushButton* replaceButton = box.addButton(QStringLiteral("Заменить"), QMessageBox::AcceptRole);
        QPushButton* createNewButton = box.addButton(QStringLiteral("Создать новую"), QMessageBox::ActionRole);
        QPushButton* cancelButton = box.addButton(QStringLiteral("Отменить"), QMessageBox::RejectRole);
        box.setDefaultButton(cancelButton);
        box.exec();
        if (box.clickedButton() == cancelButton || box.clickedButton() == nullptr) return;
        if (box.clickedButton() == createNewButton) {
            asset.name = uniqueTextureName(model, asset.name);
            existing = -1;
        } else if (box.clickedButton() == replaceButton) {
            const TextureAsset& target = model.textures[existing];
            bool sharedWithTexture1 =
                !model.texture1.empty() &&
                (model.texture1 == target.name || findTexture(model, model.texture1) == &target);
            if (!sharedWithTexture1) {
                for (const Material& material : model.materials) {
                    if (!material.colorTexture.empty() &&
                        (material.colorTexture == target.name ||
                         findTexture(model, material.colorTexture) == &target)) {
                        sharedWithTexture1 = true;
                        break;
                    }
                }
            }
            if (sharedWithTexture1) {
                QMessageBox::information(
                    q, QStringLiteral("Создание Texture2"),
                    QStringLiteral("Эта текстура используется как Texture1. Чтобы не повредить "
                                   "Texture1, для Texture2 будет создана новая текстура."));
                asset.name = uniqueTextureName(model, asset.name);
                existing = -1;
            } else {
                // Keep the existing reference name, but re-encode the image in the
                // format implied by that name so the header and the bytes agree.
                const std::string extension = textureNameExtension(target.name);
                std::string targetFormat = extension == "tga" ? "tga" : (extension == "png" ? "png" : target.format);
                if (targetFormat != "tga" && targetFormat != "png") targetFormat = "png";
                Result<TextureAsset> rebuilt = createTextureAsset(target.name, image, targetFormat);
                if (!rebuilt) {
                    QMessageBox::warning(q, QStringLiteral("Создание Texture2"),
                                         withDiagnostics(QStringLiteral("Не удалось перекодировать Texture2."),
                                                         rebuilt.diagnostics));
                    return;
                }
                asset = std::move(*rebuilt);
            }
        }
    }

    const std::string newName = asset.name;
    const std::string oldSlot = model.texture2;
    const int targetIndex = existing;
    const std::string targetName = targetIndex >= 0 ? model.textures[targetIndex].name : std::string();
    decodedCache.erase(newName);
    const bool ok = ctx->commit(QStringLiteral("Создать Texture2"), [&](Model& m) -> bool {
        if (targetIndex >= 0) {
            if (targetIndex >= static_cast<int>(m.textures.size())) return false;
            if (m.textures[targetIndex].name != targetName) return false;
            const std::string replacedName = m.textures[targetIndex].name;
            // Update references while findTexture still resolves the old asset.
            if (replacedName != newName) {
                const auto updateReference = [&](std::string& reference) {
                    if (reference.empty()) return;
                    if (reference == replacedName || findTexture(m, reference) == &m.textures[targetIndex]) {
                        reference = newName;
                    }
                };
                updateReference(m.texture1);
                for (Material& material : m.materials) {
                    updateReference(material.colorTexture);
                    updateReference(material.otherTexture);
                }
            }
            asset.originalPath = m.textures[targetIndex].originalPath;
            m.textures[targetIndex] = std::move(asset);
        } else {
            m.textures.push_back(std::move(asset));
        }
        m.texture2 = newName;
        if (!m.materials.empty()) {
            std::string& field = m.materials[0].otherTexture;
            if (field.empty() || field == oldSlot) field = newName;
        }
        return true;
    });
    if (!ok) {
        refresh();
        return;
    }
    selectedTextureName = newName;
    selectedTexture = -1;
    {
        const QSignalBlocker blocker(previewSourceCombo);
        const int index = previewSourceCombo->findData(1);
        if (index >= 0) previewSourceCombo->setCurrentIndex(index);
    }
    refresh();
    texture2NameEdit->setText(QString::fromStdString(newName));
    ctx->setStatusMessage(QStringLiteral("Texture2 создана: %1").arg(QString::fromStdString(newName)));

    // Write the generated file to the configured folder (if any).
    const QString folder = texture2FolderEdit->text().trimmed();
    if (!folder.isEmpty()) {
        QDir directory(folder);
        if (!directory.exists()) {
            ctx->setStatusMessage(
                QStringLiteral("Папка «%1» не существует: файл Texture2 не записан.").arg(folder), 7000);
        } else {
            const QString targetPath = directory.filePath(QFileInfo(QString::fromStdString(newName)).fileName());
            bool write = true;
            if (QFileInfo::exists(targetPath)) {
                write = QMessageBox::question(q, QStringLiteral("Создание Texture2"),
                                              QStringLiteral("Файл «%1» уже существует. Перезаписать?")
                                                  .arg(targetPath)) == QMessageBox::Yes;
            }
            if (write) {
                const std::string writeFormat = textureNameExtension(newName);
                Result<std::vector<uint8_t>> encoded = encodeTextureImage(image, writeFormat);
                if (encoded) {
                    QSaveFile file(targetPath);
                    if (file.open(QIODevice::WriteOnly) &&
                        file.write(reinterpret_cast<const char*>(encoded->data()),
                                   static_cast<qint64>(encoded->size())) == static_cast<qint64>(encoded->size()) &&
                        file.commit()) {
                        ctx->setStatusMessage(QStringLiteral("Texture2 создана и записана: %1").arg(targetPath));
                    } else {
                        ctx->setStatusMessage(
                            QStringLiteral("Texture2 создана в проекте, но файл «%1» не записан.").arg(targetPath), 7000);
                    }
                }
            }
        }
    }
}

void TexturePanel::Impl::rebuildUvLines(const Model& model, uint64_t revision, const std::vector<PieceId>& selection,
                                        PieceId active) {
    QVector<QLineF> otherLines;
    QVector<QLineF> activeLines;
    const bool allPieces = selection.empty();
    size_t shownTriangles = 0;
    int shownPieces = 0;
    bool truncated = false;

    const auto wrap = [](float value) -> qreal {
        if (!std::isfinite(value)) return 0.0;
        const qreal v = static_cast<qreal>(value);
        qreal wrapped = v - std::floor(v);
        if (wrapped < 0.0 || wrapped >= 1.0) wrapped = 0.0;
        return wrapped;
    };

    for (const Piece& piece : model.pieces) {
        if (!allPieces && std::find(selection.begin(), selection.end(), piece.id) == selection.end()) continue;
        const size_t triangleCount = piece.mesh.triangleCount();
        if (triangleCount == 0) continue;

        const size_t remaining = shownTriangles >= kMaxUvTriangles ? 0 : kMaxUvTriangles - shownTriangles;
        const size_t take = std::min(triangleCount, remaining);
        if (take < triangleCount) truncated = true;
        if (take == 0) continue;

        const bool isActive = piece.id == active;
        QVector<QLineF>& target = isActive ? activeLines : otherLines;
        target.reserve(target.size() + static_cast<qsizetype>(std::min<size_t>(take, 8192) * 3));

        const std::vector<Vertex>& vertices = piece.mesh.vertices;
        const std::vector<uint32_t>& indices = piece.mesh.indices;
        for (size_t t = 0; t < take; ++t) {
            const uint32_t i0 = indices[t * 3];
            const uint32_t i1 = indices[t * 3 + 1];
            const uint32_t i2 = indices[t * 3 + 2];
            if (i0 >= vertices.size() || i1 >= vertices.size() || i2 >= vertices.size()) continue;
            const QPointF a(wrap(vertices[i0].uv.x), wrap(vertices[i0].uv.y));
            const QPointF b(wrap(vertices[i1].uv.x), wrap(vertices[i1].uv.y));
            const QPointF c(wrap(vertices[i2].uv.x), wrap(vertices[i2].uv.y));
            target.append(QLineF(a, b));
            target.append(QLineF(b, c));
            target.append(QLineF(c, a));
        }
        shownTriangles += take;
        ++shownPieces;
    }

    uvPreview->setLines(std::move(otherLines), std::move(activeLines));
    uvPreview->setEmptyText(allPieces ? QStringLiteral("В модели нет треугольников для отображения.")
                                      : QStringLiteral("У выбранных частей нет треугольников для отображения."));

    const QString modeText = allPieces ? QStringLiteral("вся модель") : QStringLiteral("выбранные части");
    const QString suffix =
        truncated ? QStringLiteral(" (показаны первые %1)").arg(static_cast<qulonglong>(kMaxUvTriangles)) : QString();
    uvInfoLabel->setText(QStringLiteral("UV-развёртка: %1 — частей: %2, треугольников: %3%4")
                             .arg(modeText)
                             .arg(shownPieces)
                             .arg(static_cast<qulonglong>(shownTriangles))
                             .arg(suffix));

    uvCacheValid = true;
    uvCacheRevision = revision;
    uvCacheSelection = selection;
    uvCacheActive = active;
}

void TexturePanel::Impl::updateUvPreview(const Model& model, const QImage& background) {
    uvPreview->setBackground(background);
    const uint64_t revision = ctx->document().revision();
    const std::vector<PieceId>& selection = ctx->selection();
    const PieceId active = ctx->activePiece();
    if (uvCacheValid && uvCacheRevision == revision && uvCacheSelection == selection && uvCacheActive == active) {
        return;
    }
    rebuildUvLines(model, revision, selection, active);
}

void TexturePanel::Impl::refresh() {
    if (refreshing) return;
    refreshing = true;
    const Model& model = ctx->document().model();

    refreshSlotEditors(model);
    s3oWarning->setVisible(model.materials.size() > 1);

    syncTextureSelection(model);
    refreshTextureTree(model);
    refreshTexture2Defaults(model);

    syncMaterialSelection(model);
    populateMaterialList(model);
    updateMaterialEditor(model);
    updateTeamColorControls(model);
    refreshPreview(model);
    updateAtlasPreview(model);
    updateEnabledStates();
    refreshing = false;
}

void TexturePanel::Impl::onOptimizeTexture() {
    optimizeTextureAt(selectedTexture);
}

void TexturePanel::Impl::optimizeTextureAt(int index) {
    if (busy) return;
    const Model& model = ctx->document().model();
    if (index < 0 || index >= static_cast<int>(model.textures.size())) return;

    bool accepted = false;
    const int maxDimension = QInputDialog::getInt(q, QStringLiteral("Оптимизировать текстуру"),
                                                  QStringLiteral("Максимальный размер стороны (пикселей):"), 1024,
                                                  256, 8192, 256, &accepted);
    if (!accepted) return;

    const std::string oldName = model.textures[index].name;
    TextureAsset assetCopy = model.textures[index];
    setBusy(true);
    ctx->setStatusMessage(
        QStringLiteral("Оптимизация текстуры «%1»…").arg(QString::fromStdString(oldName)), 0);

    auto* watcher = new QFutureWatcher<TextureOptimizeJob>(q);
    optimizeWatcher = watcher;
    connect(watcher, &QFutureWatcher<TextureOptimizeJob>::finished, this, [this, watcher]() {
        const TextureOptimizeJob job = watcher->result();
        watcher->deleteLater();
        if (optimizeWatcher == watcher) optimizeWatcher = nullptr;
        setBusy(false);
        handleOptimizeFinished(job);
    });
    watcher->setFuture(QtConcurrent::run(
        [asset = std::move(assetCopy), maxDimension, index, oldName]() mutable -> TextureOptimizeJob {
            TextureOptimizeJob job;
            job.index = index;
            job.oldName = oldName;
            job.maxDimension = maxDimension;
            job.beforeWidth = asset.width;
            job.beforeHeight = asset.height;
            if ((job.beforeWidth == 0 || job.beforeHeight == 0) && !asset.data.empty()) {
                const Result<TextureImage> decoded = decodeTexture(asset.data, asset.name);
                if (decoded) {
                    job.beforeWidth = static_cast<uint32_t>(decoded->width);
                    job.beforeHeight = static_cast<uint32_t>(decoded->height);
                }
            }
            job.result = optimizeTextureAsset(asset, maxDimension);
            return job;
        }));
}

void TexturePanel::Impl::handleOptimizeFinished(TextureOptimizeJob job) {
    const QString oldNameQ = QString::fromStdString(job.oldName);
    if (!job.result.ok()) {
        const QString err = firstErrorMessage(job.result.diagnostics);
        ctx->setStatusMessage(
            QStringLiteral("Не удалось оптимизировать текстуру «%1»: %2").arg(oldNameQ, err), 8000);
        QMessageBox::warning(
            q, QStringLiteral("Оптимизация текстуры"),
            withDiagnostics(QStringLiteral("Не удалось оптимизировать текстуру «%1».").arg(oldNameQ),
                            job.result.diagnostics));
        return;
    }

    std::vector<Diagnostic> diagnostics = job.result.diagnostics;
    TextureAsset optimized = std::move(*job.result);
    if (optimized.name.empty()) optimized.name = job.oldName;
    const Model& current = ctx->document().model();
    int targetIndex = -1;
    if (job.index >= 0 && job.index < static_cast<int>(current.textures.size()) &&
        current.textures[job.index].name == job.oldName) {
        targetIndex = job.index;
    } else {
        for (int i = 0; i < static_cast<int>(current.textures.size()); ++i) {
            if (current.textures[i].name == job.oldName) {
                targetIndex = i;
                break;
            }
        }
    }
    if (targetIndex < 0) {
        const QString message = QStringLiteral("Текстура «%1» больше не найдена в модели; оптимизация отменена.")
                                    .arg(oldNameQ);
        ctx->setStatusMessage(message, 8000);
        QMessageBox::warning(q, QStringLiteral("Оптимизация текстуры"), message);
        return;
    }

    const uint32_t beforeWidth = job.beforeWidth > 0 ? job.beforeWidth : current.textures[targetIndex].width;
    const uint32_t beforeHeight = job.beforeHeight > 0 ? job.beforeHeight : current.textures[targetIndex].height;
    const uint32_t afterWidth = optimized.width;
    const uint32_t afterHeight = optimized.height;

    const bool ok = ctx->commit(QStringLiteral("Оптимизировать текстуру"), [&](Model& m) -> bool {
        if (targetIndex < 0 || targetIndex >= static_cast<int>(m.textures.size())) return false;
        if (m.textures[targetIndex].name != job.oldName) return false;
        TextureAsset& oldAsset = m.textures[targetIndex];
        const std::string oldName = oldAsset.name;
        if (optimized.name != oldName) {
            // The optimizer re-encoded the asset under a new logical name (e.g. .jpg -> .png);
            // keep references that pointed at the old asset valid.
            const auto updateReference = [&](std::string& reference) {
                if (reference.empty()) return;
                if (reference == oldName || findTexture(m, reference) == &oldAsset) reference = optimized.name;
            };
            updateReference(m.texture1);
            updateReference(m.texture2);
            for (Material& material : m.materials) {
                updateReference(material.colorTexture);
                updateReference(material.otherTexture);
            }
        }
        oldAsset = std::move(optimized);
        return true;
    });
    if (!ok) {
        const QString message = QStringLiteral("Не удалось применить оптимизированную текстуру «%1».").arg(oldNameQ);
        ctx->setStatusMessage(message, 8000);
        QMessageBox::warning(q, QStringLiteral("Оптимизация текстуры"), message);
        return;
    }

    const auto dimensionsText = [](uint32_t w, uint32_t h) {
        return (w > 0 && h > 0) ? QStringLiteral("%1×%2").arg(w).arg(h) : QStringLiteral("?");
    };
    const QString dims =
        QStringLiteral("%1 → %2").arg(dimensionsText(beforeWidth, beforeHeight), dimensionsText(afterWidth, afterHeight));
    const QString summary = QStringLiteral("Текстура «%1» оптимизирована: %2 (максимальная сторона %3 px).")
                                .arg(oldNameQ, dims)
                                .arg(job.maxDimension);
    ctx->setStatusMessage(summary, 8000);

    const QString diagText = diagnosticsText(diagnostics);
    if (!diagText.isEmpty()) {
        QMessageBox box(q);
        box.setWindowTitle(QStringLiteral("Оптимизация текстуры"));
        box.setIcon(hasNotableDiagnostics(diagnostics) ? QMessageBox::Warning : QMessageBox::Information);
        box.setText(summary);
        box.setInformativeText(diagText);
        box.exec();
    }
}

void TexturePanel::Impl::onMaterialRowChanged(int row) {
    if (refreshing) return;
    const Model& model = ctx->document().model();
    if (row < 0 || row >= static_cast<int>(model.materials.size())) {
        const QSignalBlocker blocker(materialList);
        materialList->setCurrentRow(selectedMaterial);
        return;
    }
    selectedMaterial = row;
    updateMaterialEditor(model);
    updateEnabledStates();
}

void TexturePanel::Impl::onMaterialNameEdited() {
    if (refreshing || busy) return;
    const Model& model = ctx->document().model();
    if (selectedMaterial < 0 || selectedMaterial >= static_cast<int>(model.materials.size())) return;

    const QString raw = materialNameEdit->text().trimmed();
    const std::string current = model.materials[selectedMaterial].name;
    if (raw.isEmpty()) {
        ctx->setStatusMessage(QStringLiteral("Имя материала не может быть пустым."), 5000);
        refresh();
        return;
    }
    const std::string newName = raw.toStdString();
    if (newName == current) {
        if (raw != QString::fromStdString(current)) {
            // Normalize whitespace in the editor.
            const QSignalBlocker blocker(materialNameEdit);
            materialNameEdit->setText(QString::fromStdString(current));
        }
        return;
    }
    for (int i = 0; i < static_cast<int>(model.materials.size()); ++i) {
        if (i != selectedMaterial && model.materials[i].name == newName) {
            ctx->setStatusMessage(
                QStringLiteral("Материал с именем «%1» уже существует.").arg(QString::fromStdString(newName)), 6000);
            refresh();
            return;
        }
    }
    const int index = selectedMaterial;
    const bool ok = ctx->commit(QStringLiteral("Переименовать материал"), [&](Model& m) -> bool {
        if (index < 0 || index >= static_cast<int>(m.materials.size())) return false;
        if (m.materials[index].name == newName) return false;
        m.materials[index].name = newName;
        return true;
    });
    if (ok) {
        ctx->setStatusMessage(
            QStringLiteral("Материал переименован: «%1» → «%2»").arg(QString::fromStdString(current), raw));
    } else {
        refresh();
    }
}

void TexturePanel::Impl::onMaterialTextureChanged(bool other) {
    if (refreshing || busy) return;
    const Model& model = ctx->document().model();
    if (selectedMaterial < 0 || selectedMaterial >= static_cast<int>(model.materials.size())) return;
    QComboBox* combo = other ? materialOtherCombo : materialColorCombo;
    const std::string value = combo->currentData().toString().toStdString();
    const Material& material = model.materials[selectedMaterial];
    const std::string oldValue = other ? material.otherTexture : material.colorTexture;
    if (value == oldValue) return;

    const int index = selectedMaterial;
    const bool ok = ctx->commit(other ? QStringLiteral("Изменить other-текстуру материала")
                                      : QStringLiteral("Изменить текстуру материала"),
                                [&](Model& m) -> bool {
                                    if (index < 0 || index >= static_cast<int>(m.materials.size())) return false;
                                    if (other) {
                                        m.materials[index].otherTexture = value;
                                    } else {
                                        m.materials[index].colorTexture = value;
                                    }
                                    return true;
                                });
    if (!ok) refresh();
}

void TexturePanel::Impl::onDiffuseClicked() {
    if (busy) return;
    const Model& model = ctx->document().model();
    if (selectedMaterial < 0 || selectedMaterial >= static_cast<int>(model.materials.size())) return;
    const Material& material = model.materials[selectedMaterial];
    const QColor chosen =
        QColorDialog::getColor(diffuseToQColor(material.diffuse), q, QStringLiteral("Диффузный цвет материала"));
    if (!chosen.isValid()) return;
    const Vec3 rgb(static_cast<float>(chosen.redF()), static_cast<float>(chosen.greenF()),
                   static_cast<float>(chosen.blueF()));
    if (std::fabs(material.diffuse.r - rgb.r) < 1e-4f && std::fabs(material.diffuse.g - rgb.g) < 1e-4f &&
        std::fabs(material.diffuse.b - rgb.b) < 1e-4f) {
        return;
    }
    const int index = selectedMaterial;
    const bool ok = ctx->commit(QStringLiteral("Изменить диффузный цвет материала"), [&](Model& m) -> bool {
        if (index < 0 || index >= static_cast<int>(m.materials.size())) return false;
        m.materials[index].diffuse = rgb;
        return true;
    });
    if (!ok) refresh();
}

void TexturePanel::Impl::onOpacityChanged(double value) {
    if (refreshing || busy) return;
    const Model& model = ctx->document().model();
    if (selectedMaterial < 0 || selectedMaterial >= static_cast<int>(model.materials.size())) return;
    const float opacity = static_cast<float>(std::clamp(value, 0.0, 1.0));
    if (std::fabs(model.materials[selectedMaterial].opacity - opacity) < 1e-4f) return;
    const int index = selectedMaterial;
    const bool ok = ctx->commit(QStringLiteral("Изменить непрозрачность материала"), [&](Model& m) -> bool {
        if (index < 0 || index >= static_cast<int>(m.materials.size())) return false;
        m.materials[index].opacity = opacity;
        return true;
    });
    if (!ok) refresh();
}

void TexturePanel::Impl::onAssignMaterial() {
    if (busy) return;
    const Model& model = ctx->document().model();
    if (selectedMaterial < 0 || selectedMaterial >= static_cast<int>(model.materials.size())) return;
    const int materialIndex = selectedMaterial;
    const std::string materialName = model.materials[materialIndex].name;
    const std::vector<PieceId> selection = ctx->selection();
    if (selection.empty()) {
        ctx->setStatusMessage(QStringLiteral("Нет выбранных частей для назначения материала."), 5000);
        return;
    }

    int assignable = 0;
    int lockedCount = 0;
    int alreadyCount = 0;
    for (PieceId id : selection) {
        const Piece* piece = model.findPiece(id);
        if (!piece) continue;
        if (piece->locked) {
            ++lockedCount;
            continue;
        }
        if (piece->material == materialIndex) {
            ++alreadyCount;
            continue;
        }
        ++assignable;
    }
    if (assignable == 0) {
        QString reason;
        if (lockedCount > 0 && alreadyCount == 0) {
            reason = QStringLiteral("все выбранные части заблокированы.");
        } else if (alreadyCount > 0 && lockedCount == 0) {
            reason = QStringLiteral("материал уже назначен выбранным частям.");
        } else {
            reason = QStringLiteral("нет частей, которым можно назначить материал.");
        }
        ctx->setStatusMessage(QStringLiteral("Материал «%1» не назначен: %2")
                                  .arg(QString::fromStdString(materialName), reason),
                              6000);
        return;
    }

    const bool ok = ctx->commit(QStringLiteral("Назначить материал частям"), [&](Model& m) -> bool {
        int changed = 0;
        for (PieceId id : selection) {
            Piece* piece = m.findPiece(id);
            if (!piece || piece->locked) continue;
            if (piece->material != materialIndex) {
                piece->material = materialIndex;
                ++changed;
            }
        }
        return changed > 0;
    });
    if (!ok) return;

    QString message = QStringLiteral("Материал «%1» назначен частям: %2")
                          .arg(QString::fromStdString(materialName))
                          .arg(assignable);
    if (lockedCount > 0) {
        message += QStringLiteral("; пропущено заблокированных: %1").arg(lockedCount);
    }
    if (alreadyCount > 0) {
        message += QStringLiteral("; уже был назначен: %1").arg(alreadyCount);
    }
    ctx->setStatusMessage(message, 6000);
}

void TexturePanel::Impl::onAddMaterial() {
    if (busy) return;
    const Model& model = ctx->document().model();
    std::string name;
    for (int suffix = 1;; ++suffix) {
        name = "material_" + std::to_string(suffix);
        bool taken = false;
        for (const Material& material : model.materials) {
            if (material.name == name) {
                taken = true;
                break;
            }
        }
        if (!taken) break;
    }
    const int newIndex = static_cast<int>(model.materials.size());
    const std::string newName = name;
    selectedMaterial = newIndex;
    const bool ok = ctx->commit(QStringLiteral("Добавить материал"), [&](Model& m) -> bool {
        Material material;
        material.name = newName;
        m.materials.push_back(std::move(material));
        return true;
    });
    if (!ok) {
        selectedMaterial = -1;
        refresh();
        return;
    }
    refresh();
    ctx->setStatusMessage(QStringLiteral("Добавлен материал: %1").arg(QString::fromStdString(newName)));
}

void TexturePanel::Impl::onRemoveMaterial() {
    if (busy) return;
    const Model& model = ctx->document().model();
    if (selectedMaterial < 0 || selectedMaterial >= static_cast<int>(model.materials.size())) return;
    const int index = selectedMaterial;
    const std::string name = model.materials[index].name;
    const QString nameQ = QString::fromStdString(name);
    if (model.materials.size() <= 1) {
        ctx->setStatusMessage(QStringLiteral("Нельзя удалить единственный материал модели («%1»).").arg(nameQ), 6000);
        return;
    }

    QStringList users;
    for (const Piece& piece : model.pieces) {
        if (piece.material == index) users << QString::fromStdString(piece.name);
    }
    if (!users.isEmpty()) {
        QString shown = users.mid(0, 5).join(QStringLiteral(", "));
        if (users.size() > 5) shown += QStringLiteral(", …");
        ctx->setStatusMessage(QStringLiteral("Материал «%1» используется частями (%2). Удаление отменено.")
                                  .arg(nameQ, shown),
                              8000);
        return;
    }

    const bool ok = ctx->commit(QStringLiteral("Удалить материал"), [&](Model& m) -> bool {
        if (index < 0 || index >= static_cast<int>(m.materials.size()) || m.materials.size() <= 1) return false;
        for (const Piece& piece : m.pieces) {
            if (piece.material == index) return false;
        }
        m.materials.erase(m.materials.begin() + index);
        // Material references are indices: shift pieces that pointed past the removed one.
        for (Piece& piece : m.pieces) {
            if (piece.material > index) --piece.material;
        }
        return true;
    });
    if (!ok) {
        refresh();
        return;
    }
    const int count = static_cast<int>(ctx->document().model().materials.size());
    selectedMaterial = std::clamp(index, 0, std::max(0, count - 1));
    refresh();
    ctx->setStatusMessage(QStringLiteral("Материал удалён: %1").arg(nameQ));
}

void TexturePanel::Impl::onCreateAtlas() {
    if (busy) return;

    AtlasOptions options;
    QDialog dialog(q);
    dialog.setWindowTitle(QStringLiteral("Создать текстурный атлас"));
    auto* dialogLayout = new QVBoxLayout(&dialog);
    auto* form = new QFormLayout;
    auto* sizeCombo = new QComboBox(&dialog);
    for (int size : {512, 1024, 2048, 4096}) {
        sizeCombo->addItem(QStringLiteral("%1×%1").arg(size), size);
    }
    const int defaultSizeIndex = sizeCombo->findData(options.maxSize);
    sizeCombo->setCurrentIndex(defaultSizeIndex >= 0 ? defaultSizeIndex : 2);
    auto* paddingSpin = new QSpinBox(&dialog);
    paddingSpin->setRange(0, 32);
    paddingSpin->setValue(options.padding);
    auto* potCheck = new QCheckBox(QStringLiteral("Края атласа — степень двойки (power of two)"), &dialog);
    potCheck->setChecked(options.powerOfTwo);
    form->addRow(QStringLiteral("Максимальный размер:"), sizeCombo);
    form->addRow(QStringLiteral("Отступ между фрагментами (px):"), paddingSpin);
    form->addRow(QString(), potCheck);
    dialogLayout->addLayout(form);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    if (QPushButton* okButton = buttons->button(QDialogButtonBox::Ok)) okButton->setText(QStringLiteral("Создать"));
    if (QPushButton* cancelButton = buttons->button(QDialogButtonBox::Cancel)) {
        cancelButton->setText(QStringLiteral("Отмена"));
    }
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    dialogLayout->addWidget(buttons);
    if (dialog.exec() != QDialog::Accepted) return;

    options.maxSize = sizeCombo->currentData().toInt();
    options.padding = paddingSpin->value();
    options.powerOfTwo = potCheck->isChecked();

    Model modelCopy = ctx->document().model();
    setBusy(true);
    ctx->setStatusMessage(QStringLiteral("Построение текстурного атласа…"), 0);

    auto* watcher = new QFutureWatcher<TextureAtlasJob>(q);
    atlasWatcher = watcher;
    connect(watcher, &QFutureWatcher<TextureAtlasJob>::finished, this, [this, watcher]() {
        TextureAtlasJob job = watcher->result();
        watcher->deleteLater();
        if (atlasWatcher == watcher) atlasWatcher = nullptr;
        setBusy(false);
        handleAtlasFinished(std::move(job));
    });
    watcher->setFuture(QtConcurrent::run([model = std::move(modelCopy), options]() mutable -> TextureAtlasJob {
        // Runs on a worker thread with a private model copy; no Document/UI access here.
        TextureAtlasJob job;
        job.result = buildTextureAtlas(model, options);
        if (job.result.ok()) job.model = std::move(model);
        return job;
    }));
}

void TexturePanel::Impl::handleAtlasFinished(TextureAtlasJob job) {
    if (!job.result.ok()) {
        const QString err = firstErrorMessage(job.result.diagnostics);
        ctx->setStatusMessage(QStringLiteral("Не удалось создать текстурный атлас: %1").arg(err), 8000);
        QMessageBox::warning(q, QStringLiteral("Текстурный атлас"),
                             withDiagnostics(QStringLiteral("Не удалось создать текстурный атлас."),
                                             job.result.diagnostics));
        return;
    }

    const AtlasBuildResult& info = *job.result;
    std::vector<Diagnostic> allDiagnostics = job.result.diagnostics;
    allDiagnostics.insert(allDiagnostics.end(), info.diagnostics.begin(), info.diagnostics.end());

    const QString summary =
        QStringLiteral("Атлас «%1» создан: материалов объединено — %2, частей пересчитано — %3, исходных текстур — %4.")
            .arg(info.texture.name.empty() ? QStringLiteral("(без имени)") : QString::fromStdString(info.texture.name))
            .arg(static_cast<qulonglong>(info.materialsMerged))
            .arg(static_cast<qulonglong>(info.piecesRemapped))
            .arg(static_cast<qulonglong>(info.sourceTextures));

    Model replacement = std::move(job.model);
    const bool applied = ctx->commit(QStringLiteral("Создать текстурный атлас"), [&](Model& m) -> bool {
        m = std::move(replacement);
        return true;
    });
    if (!applied) {
        const QString message = QStringLiteral("Не удалось применить текстурный атлас к модели.");
        ctx->setStatusMessage(message, 8000);
        QMessageBox::warning(q, QStringLiteral("Текстурный атлас"), message);
        return;
    }

    const bool notable = hasNotableDiagnostics(allDiagnostics);
    QString status = summary;
    if (notable) status += QStringLiteral(" Есть предупреждения — подробности в диалоге.");
    ctx->setStatusMessage(status, 9000);

    const QString diagText = diagnosticsText(allDiagnostics);
    QMessageBox box(q);
    box.setWindowTitle(QStringLiteral("Текстурный атлас"));
    box.setIcon(notable ? QMessageBox::Warning : QMessageBox::Information);
    box.setText(summary);
    if (!diagText.isEmpty()) box.setInformativeText(diagText);
    box.exec();
}

TexturePanel::TexturePanel(EditorContext* context, QWidget* parent)
    : QWidget(parent), impl_(std::make_unique<Impl>(this, context)) {
    impl_->buildUi();
    Impl* d = impl_.get();
    if (context) {
        connect(context, &EditorContext::modelChanged, d, [d]() { d->refresh(); });
        connect(context, &EditorContext::selectionChanged, d, [d]() { d->refresh(); });
    }
    impl_->refresh();
    // Push the initial team colour into the 3D viewport so its TeamColor mode
    // matches the preview colour shown by this panel.
    impl_->onTeamColorChanged(impl_->teamColorCombo->currentIndex());
}

TexturePanel::~TexturePanel() = default;

void TexturePanel::refresh() {
    if (impl_) impl_->refresh();
}

bool TexturePanel::convertSelectedTextureToFile(const QString& targetPath, QString* error) {
    if (!impl_) {
        if (error) *error = QStringLiteral("TexturePanel не инициализирован.");
        return false;
    }
    return impl_->convertSelectedTextureToFile(targetPath, error);
}

} // namespace rme::ui
