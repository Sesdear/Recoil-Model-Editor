#include "app/InspectorPanel.h"

#include "app/CollisionPanel.h"
#include "app/TexturePanel.h"
#include "core/Geometry.h"
#include "core/Model.h"
#include "core/Primitives.h"
#include "core/Transform.h"
#include "optimization/Optimizer.h"
#include "scene/SceneOps.h"
#include "scene/TransformOps.h"

#include <QAbstractItemView>
#include <QBrush>
#include <QCheckBox>
#include <QColor>
#include <QColorDialog>
#include <QComboBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFont>
#include <QFormLayout>
#include <QFrame>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPalette>
#include <QPushButton>
#include <QScopedValueRollback>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSizePolicy>
#include <QSpinBox>
#include <QVBoxLayout>
#include <QVariant>

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>
#include <vector>

namespace rme::ui {

namespace {

constexpr double kVecLimit = 1.0e6;
constexpr double kScaleLimit = 1000.0;
constexpr double kRotationLimit = 360.0;

QString qs(const std::string& value) { return QString::fromStdString(value); }

QString fmtNum(float value, int decimals = 4) {
    double d = static_cast<double>(value);
    if (!std::isfinite(d)) return QStringLiteral("—");
    const double epsilon = 0.5 * std::pow(10.0, -decimals);
    if (std::fabs(d) < epsilon) d = 0.0;
    return QString::number(d, 'f', decimals);
}

QString fmtMoveStep(float value) {
    QString text = fmtNum(value, 3);
    if (text.endsWith(QLatin1Char('0'))) text.chop(1);
    return text;
}

QString fmtVec(const Vec3& v, int decimals = 4) {
    return QStringLiteral("(%1; %2; %3)").arg(fmtNum(v.x, decimals), fmtNum(v.y, decimals), fmtNum(v.z, decimals));
}

bool sameVec(const Vec3& a, const Vec3& b, float epsilon = 1e-6f) {
    return std::fabs(a.x - b.x) <= epsilon && std::fabs(a.y - b.y) <= epsilon && std::fabs(a.z - b.z) <= epsilon;
}

QString firstError(const std::vector<Diagnostic>& diagnostics) {
    for (const Diagnostic& d : diagnostics) {
        if (d.severity == Severity::Error && !d.message.empty()) return qs(d.message);
    }
    if (!diagnostics.empty()) return qs(diagnostics.back().message);
    return {};
}

template <typename Widget, typename Fn>
void withBlocked(Widget* widget, Fn&& fn) {
    const QSignalBlocker blocker(widget);
    fn();
}

struct Section {
    QGroupBox* box = nullptr;
    QWidget* body = nullptr;
    QVBoxLayout* layout = nullptr;
};

Section addSection(QWidget* parent, QVBoxLayout* rootLayout, const QString& title) {
    auto* box = new QGroupBox(title, parent);
    box->setCheckable(true);
    box->setChecked(true);
    const QFont baseFont = box->font();
    QFont titleFont = baseFont;
    titleFont.setBold(true);
    box->setFont(titleFont);

    auto* boxLayout = new QVBoxLayout(box);
    boxLayout->setContentsMargins(8, 8, 8, 8);
    boxLayout->setSpacing(6);

    auto* body = new QWidget(box);
    // Only the group box title should be bold; content keeps the regular font.
    body->setFont(baseFont);
    auto* bodyLayout = new QVBoxLayout(body);
    bodyLayout->setContentsMargins(0, 0, 0, 0);
    bodyLayout->setSpacing(6);
    boxLayout->addWidget(body);
    rootLayout->addWidget(box);

    QObject::connect(box, &QGroupBox::toggled, body, &QWidget::setVisible);
    return Section{box, body, bodyLayout};
}

QFormLayout* createForm(QWidget* host) {
    auto* form = new QFormLayout(host);
    form->setContentsMargins(0, 0, 0, 0);
    form->setSpacing(6);
    form->setHorizontalSpacing(8);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    form->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    return form;
}

void addFormRow(QFormLayout* form, const QString& text, QWidget* field, const QString& tooltip = {}) {
    auto* label = new QLabel(text);
    if (!tooltip.isEmpty()) {
        label->setToolTip(tooltip);
        if (field->toolTip().isEmpty()) field->setToolTip(tooltip);
    }
    form->addRow(label, field);
}

void setBold(QLabel* label) {
    QFont f = label->font();
    f.setBold(true);
    label->setFont(f);
}

void setItalic(QLabel* label) {
    QFont f = label->font();
    f.setItalic(true);
    label->setFont(f);
}

QDoubleSpinBox* makeSpin(QWidget* parent, double min, double max, int decimals, double step,
                         const QString& suffix = {}, bool shrinkable = false) {
    auto* spin = new QDoubleSpinBox(parent);
    spin->setDecimals(decimals);
    spin->setRange(min, max);
    spin->setSingleStep(step);
    spin->setKeyboardTracking(false);
    spin->setAccelerated(true);
    if (!suffix.isEmpty()) spin->setSuffix(suffix);
    if (shrinkable) {
        spin->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        spin->setMinimumWidth(64);
    } else {
        spin->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        spin->setMinimumWidth(80);
    }
    return spin;
}

struct VecEditor {
    QWidget* widget = nullptr;
    QDoubleSpinBox* x = nullptr;
    QDoubleSpinBox* y = nullptr;
    QDoubleSpinBox* z = nullptr;
};

VecEditor makeVecEditor(QWidget* parent, double min, double max, int decimals, double step,
                        const QString& suffix = {}) {
    VecEditor editor;
    editor.widget = new QWidget(parent);
    auto* layout = new QHBoxLayout(editor.widget);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(4);
    auto addAxis = [&](const QString& axis, QDoubleSpinBox*& spin) {
        auto* label = new QLabel(axis, editor.widget);
        label->setAlignment(Qt::AlignCenter);
        label->setMinimumWidth(12);
        spin = makeSpin(editor.widget, min, max, decimals, step, suffix, true);
        layout->addWidget(label);
        layout->addWidget(spin, 1);
    };
    addAxis(QStringLiteral("X"), editor.x);
    addAxis(QStringLiteral("Y"), editor.y);
    addAxis(QStringLiteral("Z"), editor.z);
    return editor;
}

void setVecToolTip(const VecEditor& editor, const QString& text) {
    editor.widget->setToolTip(text);
    editor.x->setToolTip(text);
    editor.y->setToolTip(text);
    editor.z->setToolTip(text);
}

void setVecEnabled(const VecEditor& editor, bool enabled) {
    editor.x->setEnabled(enabled);
    editor.y->setEnabled(enabled);
    editor.z->setEnabled(enabled);
}

void setVecBlocked(const VecEditor& editor, const Vec3& value) {
    withBlocked(editor.x, [&] { editor.x->setValue(static_cast<double>(value.x)); });
    withBlocked(editor.y, [&] { editor.y->setValue(static_cast<double>(value.y)); });
    withBlocked(editor.z, [&] { editor.z->setValue(static_cast<double>(value.z)); });
}

Vec3 readVec(const VecEditor& editor) {
    return Vec3(static_cast<float>(editor.x->value()), static_cast<float>(editor.y->value()),
                static_cast<float>(editor.z->value()));
}

struct ComboItem {
    QString text;
    QVariant data;
};

void setComboItems(QComboBox* combo, const std::vector<ComboItem>& items, const QVariant& currentData) {
    bool same = combo->count() == static_cast<int>(items.size());
    if (same) {
        for (int i = 0; i < combo->count(); ++i) {
            const ComboItem& item = items[static_cast<size_t>(i)];
            if (combo->itemText(i) != item.text || combo->itemData(i) != item.data) {
                same = false;
                break;
            }
        }
    }
    if (!same) {
        const QSignalBlocker blocker(combo);
        combo->clear();
        for (const ComboItem& item : items) combo->addItem(item.text, item.data);
    }
    const QSignalBlocker blocker(combo);
    int index = combo->findData(currentData);
    if (index < 0) index = items.empty() ? -1 : 0;
    combo->setCurrentIndex(index);
}

QColor diffuseColor(const Vec3& color) {
    const auto clamp01 = [](float v) { return static_cast<double>(std::clamp(v, 0.0f, 1.0f)); };
    return QColor::fromRgbF(clamp01(color.x), clamp01(color.y), clamp01(color.z));
}

void styleColorButton(QPushButton* button, const QColor& color) {
    const int luma = (color.red() * 299 + color.green() * 587 + color.blue() * 114) / 1000;
    const QString foreground = luma > 150 ? QStringLiteral("#111111") : QStringLiteral("#ffffff");
    button->setStyleSheet(
        QStringLiteral("QPushButton { background-color: %1; color: %2; border: 1px solid #666; "
                       "border-radius: 3px; padding: 4px 8px; } QPushButton:hover { border-color: #222; }")
            .arg(color.name(), foreground));
    button->setText(QStringLiteral("Цвет: %1").arg(color.name().toUpper()));
}

} // namespace

struct InspectorPanel::Impl {
    struct ModelWidgets {
        QLineEdit* nameEdit = nullptr;
        QLineEdit* sourceFormatEdit = nullptr;
        QLineEdit* texture1Edit = nullptr;
        QLineEdit* texture2Edit = nullptr;
        QLabel* statsLabel = nullptr;
        QDoubleSpinBox* radiusSpin = nullptr;
        QDoubleSpinBox* heightSpin = nullptr;
        VecEditor mid;
        QCheckBox* autoFitCheck = nullptr;
        QPushButton* autoFitButton = nullptr;
        QLabel* boundsLabel = nullptr;
        QLabel* autoValuesLabel = nullptr;
    };

    struct TransformWidgets {
        QLabel* selectionLabel = nullptr;
        QLabel* moveStepLabel = nullptr;
        VecEditor position;
        VecEditor rotation;
        VecEditor scale;
        VecEditor pivot;
        QLabel* selectedVertexLabel = nullptr;
        QLabel* bakeNote = nullptr;
        QPushButton* pivotGeometryCenterButton = nullptr;
        QPushButton* pivotBoundsButton = nullptr;
        QPushButton* pivotWorldButton = nullptr;
        QPushButton* pivotVertexButton = nullptr;
        QPushButton* pivotParentButton = nullptr;
        QPushButton* pivotResetButton = nullptr;
        QPushButton* pivotCopyButton = nullptr;
        QPushButton* pivotPasteButton = nullptr;
        QPushButton* applyTransformButton = nullptr;
        QPushButton* resetTransformButton = nullptr;
        QPushButton* mirrorXButton = nullptr;
        QPushButton* mirrorYButton = nullptr;
        QPushButton* mirrorZButton = nullptr;
    };

    struct MeshWidgets {
        QLabel* verticesLabel = nullptr;
        QLabel* trianglesLabel = nullptr;
        QLabel* boundsLabel = nullptr;
        QLabel* materialLabel = nullptr;
        QLabel* emptyLabel = nullptr;
        QPushButton* recomputeNormalsButton = nullptr;
        QPushButton* cleanupMeshButton = nullptr;
    };

    struct PrimitiveWidgets {
        QGroupBox* box = nullptr;
        QSpinBox* segmentsSpin = nullptr;
        QSpinBox* polygonsSpin = nullptr;
    };

    struct PieceWidgets {
        QLabel* activeLabel = nullptr;
        QComboBox* parentCombo = nullptr;
        QCheckBox* visibleCheck = nullptr;
        QCheckBox* lockedCheck = nullptr;
        QCheckBox* markerCheck = nullptr;
        QLabel* childrenLabel = nullptr;
        QPushButton* duplicateButton = nullptr;
        QPushButton* deleteButton = nullptr;
        QPushButton* addChildButton = nullptr;
        QPushButton* addMarkerButton = nullptr;
    };

    struct AppearanceWidgets {
        QPushButton* colorButton = nullptr;
        QDoubleSpinBox* opacitySpin = nullptr;
        QCheckBox* wireframeCheck = nullptr;
        QCheckBox* excludeFromExportCheck = nullptr;
    };

    struct MaterialWidgets {
        QListWidget* list = nullptr;
        QLabel* activeMaterialLabel = nullptr;
        QLabel* multiWarning = nullptr;
        QLineEdit* nameEdit = nullptr;
        QComboBox* colorTextureCombo = nullptr;
        QComboBox* otherTextureCombo = nullptr;
        QPushButton* diffuseButton = nullptr;
        QDoubleSpinBox* opacitySpin = nullptr;
        QPushButton* assignButton = nullptr;
        QPushButton* addButton = nullptr;
        QPushButton* deleteButton = nullptr;
    };

    struct AnimationWidgets {
        QListWidget* list = nullptr;
        QPushButton* stopPreviewButton = nullptr;
    };

    struct ExportWidgets {
        QLineEdit* unitNameEdit = nullptr;
        QLineEdit* sideEdit = nullptr;
        QLineEdit* objectNameEdit = nullptr;
        QLineEdit* scriptNameEdit = nullptr;
        QLineEdit* outputDirectoryEdit = nullptr;
        QPushButton* browseButton = nullptr;
        QCheckBox* exportTexturesCheck = nullptr;
        QCheckBox* exportCollisionLuaCheck = nullptr;
        QCheckBox* exportAnimationLuaCheck = nullptr;
        QCheckBox* useExistingScriptsCheck = nullptr;
        QLabel* overwriteNote = nullptr;
        QPushButton* exportS3OButton = nullptr;
        QPushButton* exportPackageButton = nullptr;
    };

    InspectorPanel* owner_ = nullptr;
    EditorContext* context_ = nullptr;
    QScrollArea* scroll_ = nullptr;
    QWidget* content_ = nullptr;

    ModelWidgets m_;
    TransformWidgets t_;
    MeshWidgets mesh_;
    PrimitiveWidgets prim_;
    PieceWidgets p_;
    AppearanceWidgets app_;
    MaterialWidgets mat_;
    AnimationWidgets a_;
    ExportWidgets e_;

    int selectedMaterial_ = -1;
    bool loading_ = false;

    Impl(InspectorPanel* owner, EditorContext* context) : owner_(owner), context_(context) {
        buildUi();
        connectSignals();
        if (context_) {
            QObject::connect(context_, &EditorContext::modelChanged, owner_, [this] { refresh(); });
            QObject::connect(context_, &EditorContext::selectionChanged, owner_, [this] { refresh(); });
            QObject::connect(context_, &EditorContext::pivotPreviewChanged, owner_, [this] { onPivotPreviewChanged(); });
            QObject::connect(context_, &EditorContext::selectedVertexChanged, owner_, [this] {
                syncPivotUiFromContext();
            });
            QObject::connect(context_, &EditorContext::moveSnapChanged, owner_,
                [this](renderer::MoveSnapMode, float) { updateMoveStepLabel(); });
            QObject::connect(context_, &EditorContext::settingsChanged, owner_,
                [this] { updateMoveStepLabel(); });
        }
        refresh();
    }

    ~Impl() {
        if (!owner_) return;
        if (context_) QObject::disconnect(context_, nullptr, owner_, nullptr);
        const auto children = owner_->findChildren<QObject*>();
        for (QObject* child : children) QObject::disconnect(child, nullptr, owner_, nullptr);
    }

    template <typename Fn>
    bool commit(const QString& label, Fn&& fn, const QString& failureMessage = {}) {
        if (!context_) return false;
        const bool ok = context_->commit(label, fn);
        if (!ok) {
            if (!failureMessage.isEmpty()) context_->setStatusMessage(failureMessage, 5000);
            refresh();
        }
        return ok;
    }

    template <typename Fn>
    void connectVec(const VecEditor& editor, Fn&& fn) {
        for (QDoubleSpinBox* spin : {editor.x, editor.y, editor.z}) {
            QObject::connect(spin, qOverload<double>(&QDoubleSpinBox::valueChanged), owner_, [this, fn](double) {
                if (loading_ || !context_) return;
                fn();
            });
        }
    }

    void updateSelectedVertexLabel(const Model& model) {
        if (!context_ || !t_.selectedVertexLabel) return;
        const auto& selectedVertex = context_->selectedVertex();
        if (selectedVertex && selectedVertex->isValid()) {
            const Piece* piece = model.findPiece(selectedVertex->piece);
            const QString pieceName = piece
                ? qs(piece->name)
                : QStringLiteral("#%1").arg(static_cast<qulonglong>(selectedVertex->piece));
            t_.selectedVertexLabel->setText(QStringLiteral("Selected vertex: %1 #%2")
                                                .arg(pieceName)
                                                .arg(static_cast<qulonglong>(selectedVertex->vertexIndex)));
        } else {
            t_.selectedVertexLabel->setText(
                QStringLiteral("Selected vertex: none — Edit Pivot + Ctrl+Click a vertex in viewport"));
        }
    }

    void updatePivotActionStates(const Piece* active, bool editable) {
        if (!context_ || !t_.pivotGeometryCenterButton) return;
        const bool hasActive = active != nullptr;
        const bool hasSelection = !context_->selection().empty();
        const bool canPivotSelection = hasActive && hasSelection;
        const auto& selectedVertex = context_->selectedVertex();
        const bool hasSelectedVertex = selectedVertex && selectedVertex->isValid();

        t_.pivotGeometryCenterButton->setEnabled(canPivotSelection);
        t_.pivotBoundsButton->setEnabled(canPivotSelection);
        t_.pivotWorldButton->setEnabled(canPivotSelection);
        t_.pivotVertexButton->setEnabled(editable || hasSelectedVertex);
        t_.pivotParentButton->setEnabled(canPivotSelection);
        t_.pivotResetButton->setEnabled(canPivotSelection);
        t_.pivotCopyButton->setEnabled(hasActive);
        t_.pivotPasteButton->setEnabled(canPivotSelection && context_->hasClipboardPivot());
    }

    void syncPivotUiFromContext() {
        if (!context_) return;
        const Model& model = context_->document().model();
        const Piece* active = model.findPiece(context_->activePiece());
        const bool editable = active && !active->locked && !context_->selection().empty();
        updateSelectedVertexLabel(model);
        updatePivotActionStates(active, editable);
    }

    void onPivotPreviewChanged() {
        if (loading_ || !context_ || !t_.pivot.x) return;
        const PieceId activeId = context_->activePiece();
        if (activeId == kInvalidPiece || !context_->document().model().findPiece(activeId)) return;
        if (t_.pivot.x->hasFocus() || t_.pivot.y->hasFocus() || t_.pivot.z->hasFocus()) return;
        setVecBlocked(t_.pivot, context_->displayWorldPivot(activeId));
    }

    // ---------------------------------------------------------------- UI ---

    void buildUi() {
        auto* outer = new QVBoxLayout(owner_);
        outer->setContentsMargins(0, 0, 0, 0);
        outer->setSpacing(0);

        scroll_ = new QScrollArea(owner_);
        scroll_->setWidgetResizable(true);
        scroll_->setFrameShape(QFrame::NoFrame);
        scroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);

        content_ = new QWidget(scroll_);
        auto* rootLayout = new QVBoxLayout(content_);
        rootLayout->setContentsMargins(8, 8, 8, 8);
        rootLayout->setSpacing(8);
        scroll_->setWidget(content_);
        outer->addWidget(scroll_);

        buildModelSection(rootLayout);
        buildTransformSection(rootLayout);
        buildAppearanceSection(rootLayout);
        buildMeshSection(rootLayout);
        buildPrimitiveSection(rootLayout);
        buildPieceSection(rootLayout);
        buildMaterialSection(rootLayout);
        buildTextureSection(rootLayout);
        buildCollisionSection(rootLayout);
        buildAnimationSection(rootLayout);
        buildExportSection(rootLayout);

        rootLayout->addStretch(1);
    }

    void buildModelSection(QVBoxLayout* rootLayout) {
        Section sec = addSection(content_, rootLayout, QStringLiteral("Модель"));

        auto* formHost = new QWidget(sec.body);
        QFormLayout* form = createForm(formHost);

        m_.nameEdit = new QLineEdit(formHost);
        m_.nameEdit->setPlaceholderText(QStringLiteral("unit"));
        m_.nameEdit->setToolTip(QStringLiteral(
            "Имя модели. При переименовании UnitName в разделе «Экспорт» обновляется, "
            "если совпадал со старым именем или был пуст."));
        addFormRow(form, QStringLiteral("Имя модели:"), m_.nameEdit, m_.nameEdit->toolTip());

        m_.sourceFormatEdit = new QLineEdit(formHost);
        m_.sourceFormatEdit->setReadOnly(true);
        m_.sourceFormatEdit->setToolTip(QStringLiteral("Формат исходного файла (только чтение)."));
        addFormRow(form, QStringLiteral("Формат источника:"), m_.sourceFormatEdit, m_.sourceFormatEdit->toolTip());

        m_.texture1Edit = new QLineEdit(formHost);
        m_.texture1Edit->setPlaceholderText(QStringLiteral("unittextures/unit_tex1.png"));
        m_.texture1Edit->setToolTip(QStringLiteral(
            "Ссылка на первую текстуру S3O (например, unittextures/foo.png). Пусто — без текстуры."));
        addFormRow(form, QStringLiteral("Текстура 1:"), m_.texture1Edit, m_.texture1Edit->toolTip());

        m_.texture2Edit = new QLineEdit(formHost);
        m_.texture2Edit->setPlaceholderText(QStringLiteral("unittextures/unit_tex2.png"));
        m_.texture2Edit->setToolTip(QStringLiteral(
            "Ссылка на вторую текстуру S3O (например, team color / glow). Пусто — без второй текстуры."));
        addFormRow(form, QStringLiteral("Текстура 2:"), m_.texture2Edit, m_.texture2Edit->toolTip());

        m_.statsLabel = new QLabel(formHost);
        m_.statsLabel->setWordWrap(true);
        addFormRow(form, QStringLiteral("Статистика:"), m_.statsLabel);
        sec.layout->addWidget(formHost);

        auto* s3oTitle = new QLabel(QStringLiteral("Заголовок S3O"), sec.body);
        setBold(s3oTitle);
        sec.layout->addWidget(s3oTitle);

        auto* s3oHost = new QWidget(sec.body);
        QFormLayout* s3oForm = createForm(s3oHost);

        m_.radiusSpin = makeSpin(s3oHost, 0.0, kVecLimit, 4, 0.1);
        m_.radiusSpin->setToolTip(QStringLiteral(
            "Радиус ограничивающей сферы S3O (мин. 0). Ручное изменение отключает авто-расчёт."));
        addFormRow(s3oForm, QStringLiteral("Радиус:"), m_.radiusSpin, m_.radiusSpin->toolTip());

        m_.heightSpin = makeSpin(s3oHost, 0.0, kVecLimit, 4, 0.1);
        m_.heightSpin->setToolTip(QStringLiteral(
            "Высота S3O (мин. 0). Ручное изменение отключает авто-расчёт."));
        addFormRow(s3oForm, QStringLiteral("Высота:"), m_.heightSpin, m_.heightSpin->toolTip());

        m_.mid = makeVecEditor(s3oHost, -kVecLimit, kVecLimit, 4, 0.1);
        setVecToolTip(m_.mid, QStringLiteral(
            "Центр (Mid) ограничивающей сферы S3O. Ручное изменение отключает авто-расчёт."));
        addFormRow(s3oForm, QStringLiteral("Mid (центр):"), m_.mid.widget, m_.mid.widget->toolTip());
        sec.layout->addWidget(s3oHost);

        m_.autoFitCheck = new QCheckBox(QStringLiteral("Авто-расчёт S3O"), sec.body);
        m_.autoFitCheck->setToolTip(QStringLiteral(
            "Автоматически рассчитывать радиус, высоту и Mid по геометрии модели "
            "(применяется при экспорте и по кнопке «Авто-расчёт»)."));
        sec.layout->addWidget(m_.autoFitCheck);

        auto* buttonRow = new QHBoxLayout();
        buttonRow->setContentsMargins(0, 0, 0, 0);
        m_.autoFitButton = new QPushButton(QStringLiteral("Авто-расчёт"), sec.body);
        m_.autoFitButton->setToolTip(QStringLiteral(
            "Рассчитать радиус, высоту и Mid по геометрическим границам модели и включить авто-расчёт."));
        buttonRow->addWidget(m_.autoFitButton);
        buttonRow->addStretch(1);
        sec.layout->addLayout(buttonRow);

        m_.boundsLabel = new QLabel(sec.body);
        m_.boundsLabel->setWordWrap(true);
        m_.boundsLabel->setToolTip(QStringLiteral("Геометрические границы модели в мировых координатах."));
        setItalic(m_.boundsLabel);
        sec.layout->addWidget(m_.boundsLabel);

        m_.autoValuesLabel = new QLabel(sec.body);
        m_.autoValuesLabel->setWordWrap(true);
        m_.autoValuesLabel->setToolTip(QStringLiteral(
            "Значения, которые будут рассчитаны автоматически по текущей геометрии модели."));
        setItalic(m_.autoValuesLabel);
        sec.layout->addWidget(m_.autoValuesLabel);
    }

    void buildTransformSection(QVBoxLayout* rootLayout) {
        Section sec = addSection(content_, rootLayout, QStringLiteral("Трансформация"));

        t_.selectionLabel = new QLabel(sec.body);
        t_.selectionLabel->setWordWrap(true);
        sec.layout->addWidget(t_.selectionLabel);

        t_.moveStepLabel = new QLabel(sec.body);
        t_.moveStepLabel->setObjectName(QStringLiteral("rmeInspectorMoveStep"));
        t_.moveStepLabel->setWordWrap(true);
        t_.moveStepLabel->setToolTip(QStringLiteral(
            "Активный шаг перемещения. Ctrl — стандартный шаг, Shift — точный шаг "
            "(Shift имеет приоритет над Ctrl), Grid — шаг сетки при включённой привязке."));
        sec.layout->addWidget(t_.moveStepLabel);

        auto* formHost = new QWidget(sec.body);
        QFormLayout* form = createForm(formHost);

        t_.position = makeVecEditor(formHost, -kVecLimit, kVecLimit, 4, 0.1);
        setVecToolTip(t_.position, QStringLiteral("Позиция (локальное смещение) части относительно родителя."));
        addFormRow(form, QStringLiteral("Позиция:"), t_.position.widget, t_.position.widget->toolTip());

        t_.rotation = makeVecEditor(formHost, -kRotationLimit, kRotationLimit, 2, 1.0, QStringLiteral("°"));
        setVecToolTip(t_.rotation, QStringLiteral("Вращение Эйлера в градусах относительно родителя."));
        addFormRow(form, QStringLiteral("Вращение:"), t_.rotation.widget, t_.rotation.widget->toolTip());

        t_.scale = makeVecEditor(formHost, -kScaleLimit, kScaleLimit, 4, 0.1);
        setVecToolTip(t_.scale, QStringLiteral("Масштаб части относительно родителя. 0 недопустим."));
        addFormRow(form, QStringLiteral("Масштаб:"), t_.scale.widget, t_.scale.widget->toolTip());

        t_.pivot = makeVecEditor(formHost, -kVecLimit, kVecLimit, 4, 0.1);
        setVecToolTip(t_.pivot, QStringLiteral(
            "Мировая позиция Pivot (начала части). При изменении геометрия остаётся на месте."));
        addFormRow(form, QStringLiteral("Pivot (мир):"), t_.pivot.widget, t_.pivot.widget->toolTip());
        sec.layout->addWidget(formHost);

        t_.bakeNote = new QLabel(
            QStringLiteral("В S3O вращение и масштаб запекаются в геометрию при экспорте."), sec.body);
        t_.bakeNote->setWordWrap(true);
        t_.bakeNote->setStyleSheet(QStringLiteral("color: #c07000;"));
        sec.layout->addWidget(t_.bakeNote);

        auto makeButton = [&](const QString& text, const QString& tooltip) {
            auto* button = new QPushButton(text, sec.body);
            button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
            button->setToolTip(tooltip);
            return button;
        };

        auto* pivotGrid = new QGridLayout();
        pivotGrid->setContentsMargins(0, 0, 0, 0);
        pivotGrid->setHorizontalSpacing(6);
        pivotGrid->setVerticalSpacing(6);
        t_.pivotGeometryCenterButton = makeButton(QStringLiteral("Set Pivot to Geometry Center"),
            QStringLiteral("Перенести Pivot в геометрический центр (центр тяжести поверхности) каждой выбранной части. "
                           "Геометрия остаётся на месте."));
        t_.pivotBoundsButton = makeButton(QStringLiteral("Set Pivot to Bounding Box Center"),
            QStringLiteral("Перенести Pivot в центр ограничивающего прямоугольника (Bounds) каждой выбранной части. "
                           "Геометрия остаётся на месте."));
        t_.pivotWorldButton = makeButton(QStringLiteral("Set Pivot to World Origin"),
            QStringLiteral("Перенести Pivot всех выбранных частей в мировую точку (0; 0; 0). "
                           "Геометрия остаётся на месте."));
        t_.pivotVertexButton = makeButton(QStringLiteral("Set Pivot to Selected Vertex"),
            QStringLiteral("Перенести Pivot в выбранную вершину. Выберите Edit Pivot и Ctrl+Click по вершине "
                           "во вьюпорте; если вершина не выбрана, будет показано сообщение."));
        t_.pivotParentButton = makeButton(QStringLiteral("Set Pivot to Parent Origin"),
            QStringLiteral("Перенести Pivot каждой выбранной части в начало её родителя в мировых координатах. "
                           "Геометрия остаётся на месте."));
        t_.pivotResetButton = makeButton(QStringLiteral("Reset Pivot"),
            QStringLiteral("Сбросить Pivot выбранных частей к исходному положению, сохранив геометрию на месте."));
        t_.pivotCopyButton = makeButton(QStringLiteral("Copy Pivot"),
            QStringLiteral("Скопировать мировой Pivot активной части в буфер обмена."));
        t_.pivotPasteButton = makeButton(QStringLiteral("Paste Pivot"),
            QStringLiteral("Установить Pivot всех выбранных частей в мировую позицию из буфера обмена. "
                           "Геометрия остаётся на месте. Сначала скопируйте Pivot."));
        pivotGrid->addWidget(t_.pivotGeometryCenterButton, 0, 0);
        pivotGrid->addWidget(t_.pivotBoundsButton, 0, 1);
        pivotGrid->addWidget(t_.pivotWorldButton, 1, 0);
        pivotGrid->addWidget(t_.pivotVertexButton, 1, 1);
        pivotGrid->addWidget(t_.pivotParentButton, 2, 0);
        pivotGrid->addWidget(t_.pivotResetButton, 2, 1);
        pivotGrid->addWidget(t_.pivotCopyButton, 3, 0);
        pivotGrid->addWidget(t_.pivotPasteButton, 3, 1);
        sec.layout->addLayout(pivotGrid);

        t_.selectedVertexLabel = new QLabel(
            QStringLiteral("Selected vertex: none — Edit Pivot + Ctrl+Click a vertex in viewport"), sec.body);
        t_.selectedVertexLabel->setWordWrap(true);
        t_.selectedVertexLabel->setToolTip(QStringLiteral(
            "Выбранная вершина для кнопки «Set Pivot to Selected Vertex». "
            "Активируйте инструмент Edit Pivot и выполните Ctrl+Click по вершине во вьюпорте."));
        sec.layout->addWidget(t_.selectedVertexLabel);

        auto* actionGrid = new QGridLayout();
        actionGrid->setContentsMargins(0, 0, 0, 0);
        actionGrid->setHorizontalSpacing(6);
        actionGrid->setVerticalSpacing(6);
        t_.applyTransformButton = makeButton(QStringLiteral("Применить трансформацию"),
            QStringLiteral("Запечь вращение и масштаб части в её геометрию, сохранив видимый результат."));
        t_.resetTransformButton = makeButton(QStringLiteral("Сбросить трансформацию"),
            QStringLiteral("Сбросить позицию в 0, вращение в 0° и масштаб в 1."));
        actionGrid->addWidget(t_.applyTransformButton, 0, 0);
        actionGrid->addWidget(t_.resetTransformButton, 0, 1);
        sec.layout->addLayout(actionGrid);

        auto* mirrorGrid = new QGridLayout();
        mirrorGrid->setContentsMargins(0, 0, 0, 0);
        mirrorGrid->setHorizontalSpacing(6);
        mirrorGrid->setVerticalSpacing(6);
        t_.mirrorXButton = makeButton(QStringLiteral("Отразить X"),
            QStringLiteral("Отразить геометрию части относительно локальной оси X (через Pivot). "
                           "Доступно для незаблокированной части с непустой сеткой."));
        t_.mirrorYButton = makeButton(QStringLiteral("Отразить Y"),
            QStringLiteral("Отразить геометрию части относительно локальной оси Y (через Pivot). "
                           "Доступно для незаблокированной части с непустой сеткой."));
        t_.mirrorZButton = makeButton(QStringLiteral("Отразить Z"),
            QStringLiteral("Отразить геометрию части относительно локальной оси Z (через Pivot). "
                           "Доступно для незаблокированной части с непустой сеткой."));
        mirrorGrid->addWidget(t_.mirrorXButton, 0, 0);
        mirrorGrid->addWidget(t_.mirrorYButton, 0, 1);
        mirrorGrid->addWidget(t_.mirrorZButton, 0, 2);
        sec.layout->addLayout(mirrorGrid);
    }

    void buildAppearanceSection(QVBoxLayout* rootLayout) {
        Section sec = addSection(content_, rootLayout, QStringLiteral("Appearance"));

        auto* formHost = new QWidget(sec.body);
        QFormLayout* form = createForm(formHost);

        app_.colorButton = new QPushButton(formHost);
        app_.colorButton->setObjectName(QStringLiteral("rmeAppearanceColor"));
        app_.colorButton->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        app_.colorButton->setToolTip(QStringLiteral(
            "Цвет части только для предпросмотра в редакторе (не экспортируется в S3O). "
            "Нажмите, чтобы выбрать цвет."));
        addFormRow(form, QStringLiteral("Color (цвет):"), app_.colorButton, app_.colorButton->toolTip());

        app_.opacitySpin = makeSpin(formHost, 0.0, 100.0, 1, 1.0, QStringLiteral(" %"));
        app_.opacitySpin->setObjectName(QStringLiteral("rmeAppearanceOpacity"));
        app_.opacitySpin->setToolTip(QStringLiteral(
            "Прозрачность части только для предпросмотра в редакторе (0–100 %). "
            "Не экспортируется в S3O: в S3O нет непрозрачности отдельных объектов; "
            "непрозрачность материала настраивается отдельно в разделе «Материалы»."));
        addFormRow(form, QStringLiteral("Opacity (прозрачность):"), app_.opacitySpin, app_.opacitySpin->toolTip());
        sec.layout->addWidget(formHost);

        app_.wireframeCheck = new QCheckBox(QStringLiteral("Wireframe (каркас)"), sec.body);
        app_.wireframeCheck->setObjectName(QStringLiteral("rmeAppearanceWireframe"));
        app_.wireframeCheck->setToolTip(QStringLiteral(
            "Показывать часть в режиме каркаса (wireframe) в области просмотра. "
            "Только предпросмотр в редакторе — не экспортируется в S3O."));
        sec.layout->addWidget(app_.wireframeCheck);

        p_.visibleCheck = new QCheckBox(QStringLiteral("Visible (видима)"), sec.body);
        p_.visibleCheck->setObjectName(QStringLiteral("rmeAppearanceVisible"));
        p_.visibleCheck->setToolTip(QStringLiteral("Показывать часть в области просмотра."));
        sec.layout->addWidget(p_.visibleCheck);

        app_.excludeFromExportCheck = new QCheckBox(
            QStringLiteral("Вспомогательная (не экспортировать)"), sec.body);
        app_.excludeFromExportCheck->setObjectName(QStringLiteral("rmeAppearanceExcludeFromExport"));
        app_.excludeFromExportCheck->setToolTip(QStringLiteral(
            "Вспомогательная геометрия: часть не экспортируется в S3O и пакет Recoil "
            "(пропускается при экспорте)."));
        sec.layout->addWidget(app_.excludeFromExportCheck);
    }

    void buildMeshSection(QVBoxLayout* rootLayout) {
        Section sec = addSection(content_, rootLayout, QStringLiteral("Сетка"));

        auto* formHost = new QWidget(sec.body);
        QFormLayout* form = createForm(formHost);

        mesh_.verticesLabel = new QLabel(formHost);
        addFormRow(form, QStringLiteral("Вершин:"), mesh_.verticesLabel);
        mesh_.trianglesLabel = new QLabel(formHost);
        addFormRow(form, QStringLiteral("Треугольников:"), mesh_.trianglesLabel);
        mesh_.boundsLabel = new QLabel(formHost);
        mesh_.boundsLabel->setWordWrap(true);
        addFormRow(form, QStringLiteral("Границы (локально):"), mesh_.boundsLabel);
        mesh_.materialLabel = new QLabel(formHost);
        mesh_.materialLabel->setWordWrap(true);
        addFormRow(form, QStringLiteral("Материал:"), mesh_.materialLabel);
        sec.layout->addWidget(formHost);

        mesh_.emptyLabel = new QLabel(QStringLiteral("Маркер / пустая часть"), sec.body);
        mesh_.emptyLabel->setStyleSheet(QStringLiteral("color: #c07000;"));
        sec.layout->addWidget(mesh_.emptyLabel);

        mesh_.recomputeNormalsButton = new QPushButton(QStringLiteral("Пересчитать нормали"), sec.body);
        mesh_.recomputeNormalsButton->setToolTip(QStringLiteral(
            "Пересчитать сглаженные нормали вершин детали по её треугольникам. "
            "Доступно для незаблокированной части с непустой сеткой."));
        sec.layout->addWidget(mesh_.recomputeNormalsButton);

        mesh_.cleanupMeshButton = new QPushButton(QStringLiteral("Очистить сетку (сварка/вырожденные)"), sec.body);
        mesh_.cleanupMeshButton->setToolTip(QStringLiteral(
            "Сварить одинаковые вершины (позиция, нормаль, UV) и удалить вырожденные треугольники. "
            "Доступно для незаблокированной части с непустой сеткой."));
        sec.layout->addWidget(mesh_.cleanupMeshButton);
    }

    void buildPrimitiveSection(QVBoxLayout* rootLayout) {
        Section sec = addSection(content_, rootLayout, QStringLiteral("Примитив"));
        prim_.box = sec.box;

        auto* formHost = new QWidget(sec.body);
        QFormLayout* form = createForm(formHost);

        prim_.segmentsSpin = new QSpinBox(formHost);
        prim_.segmentsSpin->setObjectName(QStringLiteral("rmePrimitiveSegments"));
        prim_.segmentsSpin->setRange(3, 256);
        prim_.segmentsSpin->setKeyboardTracking(false);
        prim_.segmentsSpin->setAccelerated(true);
        prim_.segmentsSpin->setToolTip(QStringLiteral(
            "Число сегментов примитива вокруг основной оси (3–256). "
            "Изменение перестраивает сетку с сохранением размера и признака вспомогательной геометрии."));
        addFormRow(form, QStringLiteral("Segments (сегменты):"), prim_.segmentsSpin, prim_.segmentsSpin->toolTip());

        prim_.polygonsSpin = new QSpinBox(formHost);
        prim_.polygonsSpin->setObjectName(QStringLiteral("rmePrimitivePolygons"));
        prim_.polygonsSpin->setRange(2, 128);
        prim_.polygonsSpin->setKeyboardTracking(false);
        prim_.polygonsSpin->setAccelerated(true);
        prim_.polygonsSpin->setToolTip(QStringLiteral(
            "Число колец/слоёв/подразделений примитива вдоль вторичной оси (2–128). "
            "Изменение перестраивает сетку с сохранением размера и признака вспомогательной геометрии."));
        addFormRow(form, QStringLiteral("Polygons (полигоны):"), prim_.polygonsSpin, prim_.polygonsSpin->toolTip());
        sec.layout->addWidget(formHost);

        auto* note = new QLabel(
            QStringLiteral("Параметры активного примитива: сетка перестраивается, размер и признак "
                           "«Вспомогательная» сохраняются."),
            sec.body);
        note->setWordWrap(true);
        setItalic(note);
        sec.layout->addWidget(note);
    }

    void buildPieceSection(QVBoxLayout* rootLayout) {
        Section sec = addSection(content_, rootLayout, QStringLiteral("Части"));

        auto* formHost = new QWidget(sec.body);
        QFormLayout* form = createForm(formHost);

        p_.activeLabel = new QLabel(formHost);
        p_.activeLabel->setWordWrap(true);
        addFormRow(form, QStringLiteral("Активная часть:"), p_.activeLabel);

        p_.parentCombo = new QComboBox(formHost);
        p_.parentCombo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        p_.parentCombo->setMinimumContentsLength(10);
        p_.parentCombo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        addFormRow(form, QStringLiteral("Родитель:"), p_.parentCombo,
            QStringLiteral("Сменить родителя всех выбранных частей с сохранением положения в мире."));
        sec.layout->addWidget(formHost);

        p_.lockedCheck = new QCheckBox(QStringLiteral("Заблокирована"), sec.body);
        p_.lockedCheck->setToolTip(QStringLiteral(
            "Заблокированная часть защищена от трансформаций, операций с сеткой, "
            "смены родителя и удаления. Снимите флажок, чтобы разблокировать."));
        sec.layout->addWidget(p_.lockedCheck);

        p_.markerCheck = new QCheckBox(QStringLiteral("Маркер"), sec.body);
        p_.markerCheck->setEnabled(false);
        p_.markerCheck->setToolTip(QStringLiteral(
            "Маркер — пустая часть без геометрии (только для чтения; тип задаётся при создании)."));
        sec.layout->addWidget(p_.markerCheck);

        p_.childrenLabel = new QLabel(sec.body);
        p_.childrenLabel->setWordWrap(true);
        sec.layout->addWidget(p_.childrenLabel);

        auto* buttonGrid = new QGridLayout();
        buttonGrid->setContentsMargins(0, 0, 0, 0);
        buttonGrid->setHorizontalSpacing(6);
        buttonGrid->setVerticalSpacing(6);
        auto makeButton = [&](const QString& text, const QString& tooltip) {
            auto* button = new QPushButton(text, sec.body);
            button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
            button->setToolTip(tooltip);
            return button;
        };
        p_.addChildButton = makeButton(QStringLiteral("Добавить дочернюю часть"),
            QStringLiteral("Добавить пустую дочернюю часть к активной. Недоступно для заблокированной части."));
        p_.addMarkerButton = makeButton(QStringLiteral("Добавить маркер"),
            QStringLiteral("Добавить пустую часть-маркер с уникальным именем marker к активной. "
                           "Недоступно для заблокированной части."));
        p_.duplicateButton = makeButton(QStringLiteral("Дублировать"),
            QStringLiteral("Создать копию части со всеми потомками (копия станет соседом в дереве). "
                           "Недоступно для корня и заблокированных частей."));
        p_.deleteButton = makeButton(QStringLiteral("Удалить"),
            QStringLiteral("Удалить часть вместе с потомками. Недоступно для корня и заблокированных частей; "
                           "части с заблокированными потомками не удаляются."));
        buttonGrid->addWidget(p_.addChildButton, 0, 0);
        buttonGrid->addWidget(p_.addMarkerButton, 0, 1);
        buttonGrid->addWidget(p_.duplicateButton, 1, 0);
        buttonGrid->addWidget(p_.deleteButton, 1, 1);
        sec.layout->addLayout(buttonGrid);
    }

    void buildMaterialSection(QVBoxLayout* rootLayout) {
        Section sec = addSection(content_, rootLayout, QStringLiteral("Материалы"));

        mat_.activeMaterialLabel = new QLabel(sec.body);
        mat_.activeMaterialLabel->setWordWrap(true);
        sec.layout->addWidget(mat_.activeMaterialLabel);

        mat_.list = new QListWidget(sec.body);
        mat_.list->setSelectionMode(QAbstractItemView::SingleSelection);
        mat_.list->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
        mat_.list->setToolTip(QStringLiteral("Выберите материал для редактирования."));
        sec.layout->addWidget(mat_.list);

        mat_.multiWarning = new QLabel(
            QStringLiteral("S3O поддерживает один материал; объедините текстуры в атлас."), sec.body);
        mat_.multiWarning->setWordWrap(true);
        mat_.multiWarning->setStyleSheet(QStringLiteral("color: #c07000;"));
        sec.layout->addWidget(mat_.multiWarning);

        auto* formHost = new QWidget(sec.body);
        QFormLayout* form = createForm(formHost);

        mat_.nameEdit = new QLineEdit(formHost);
        mat_.nameEdit->setPlaceholderText(QStringLiteral("Имя материала"));
        mat_.nameEdit->setToolTip(QStringLiteral("Уникальное имя материала."));
        addFormRow(form, QStringLiteral("Имя:"), mat_.nameEdit, mat_.nameEdit->toolTip());

        mat_.colorTextureCombo = new QComboBox(formHost);
        mat_.colorTextureCombo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        mat_.colorTextureCombo->setMinimumContentsLength(10);
        mat_.colorTextureCombo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        addFormRow(form, QStringLiteral("Цветовая текстура:"), mat_.colorTextureCombo,
            QStringLiteral("Цветовая текстура материала (Texture 1). «(нет)» — без текстуры."));

        mat_.otherTextureCombo = new QComboBox(formHost);
        mat_.otherTextureCombo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        mat_.otherTextureCombo->setMinimumContentsLength(10);
        mat_.otherTextureCombo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        addFormRow(form, QStringLiteral("Другая текстура:"), mat_.otherTextureCombo,
            QStringLiteral("Дополнительная текстура материала (Texture 2 / team color / glow)."));

        mat_.diffuseButton = new QPushButton(formHost);
        mat_.diffuseButton->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        mat_.diffuseButton->setToolTip(QStringLiteral("Цвет диффузии материала. Нажмите, чтобы выбрать цвет."));
        addFormRow(form, QStringLiteral("Диффузия:"), mat_.diffuseButton, mat_.diffuseButton->toolTip());

        mat_.opacitySpin = makeSpin(formHost, 0.0, 1.0, 3, 0.05);
        mat_.opacitySpin->setToolTip(QStringLiteral("Непрозрачность материала: 0 — прозрачный, 1 — непрозрачный."));
        addFormRow(form, QStringLiteral("Непрозрачность:"), mat_.opacitySpin, mat_.opacitySpin->toolTip());
        sec.layout->addWidget(formHost);

        mat_.assignButton = new QPushButton(QStringLiteral("Назначить выбранный материал"), sec.body);
        mat_.assignButton->setToolTip(QStringLiteral(
            "Назначить выбранный материал всем выбранным незаблокированным частям."));
        sec.layout->addWidget(mat_.assignButton);

        auto* buttonRow = new QHBoxLayout();
        buttonRow->setContentsMargins(0, 0, 0, 0);
        buttonRow->setSpacing(6);
        mat_.addButton = new QPushButton(QStringLiteral("Добавить материал"), sec.body);
        mat_.addButton->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        mat_.addButton->setToolTip(QStringLiteral("Добавить новый материал с уникальным именем."));
        mat_.deleteButton = new QPushButton(QStringLiteral("Удалить материал"), sec.body);
        mat_.deleteButton->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        buttonRow->addWidget(mat_.addButton);
        buttonRow->addWidget(mat_.deleteButton);
        sec.layout->addLayout(buttonRow);
    }

    void buildTextureSection(QVBoxLayout* rootLayout) {
        Section sec = addSection(content_, rootLayout, QStringLiteral("Текстуры"));
        auto* description = new QLabel(
            QStringLiteral("Слоты S3O, импорт и предпросмотр текстур, каналы RGBA/Team Color, "
                           "UV-развёртка, атлас и редактор материалов открываются на вкладке "
                           "«Текстуры» в правой панели (рядом с «Инспектор» и «Коллизии»)."),
            sec.body);
        description->setWordWrap(true);
        sec.layout->addWidget(description);
    }

    void buildCollisionSection(QVBoxLayout* rootLayout) {
        Section sec = addSection(content_, rootLayout, QStringLiteral("Коллизии"));
        auto* description = new QLabel(
            QStringLiteral("Редактор общей коллизии юнита, Selection Volume, коллизий частей, "
                           "Bounding Volumes и параметров S3O открывается на вкладке «Коллизии» "
                           "в правой панели."),
            sec.body);
        description->setWordWrap(true);
        sec.layout->addWidget(description);
    }

    void buildAnimationSection(QVBoxLayout* rootLayout) {
        Section sec = addSection(content_, rootLayout, QStringLiteral("Анимация"));

        a_.list = new QListWidget(sec.body);
        a_.list->setSelectionMode(QAbstractItemView::NoSelection);
        a_.list->setEditTriggers(QAbstractItemView::NoEditTriggers);
        a_.list->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
        a_.list->setToolTip(QStringLiteral("Список анимаций модели (только чтение)."));
        sec.layout->addWidget(a_.list);

        auto* note = new QLabel(
            QStringLiteral("Таймлайн и ключевые кадры — на панели «Анимации» внизу."), sec.body);
        note->setWordWrap(true);
        setItalic(note);
        sec.layout->addWidget(note);

        a_.stopPreviewButton = new QPushButton(QStringLiteral("Остановить предпросмотр"), sec.body);
        a_.stopPreviewButton->setToolTip(QStringLiteral(
            "Сбросить позу предпросмотра анимации (не изменяет модель и не создаёт шаг отмены)."));
        sec.layout->addWidget(a_.stopPreviewButton);
    }

    void buildExportSection(QVBoxLayout* rootLayout) {
        Section sec = addSection(content_, rootLayout, QStringLiteral("Экспорт"));

        auto* formHost = new QWidget(sec.body);
        QFormLayout* form = createForm(formHost);

        e_.unitNameEdit = new QLineEdit(formHost);
        e_.unitNameEdit->setPlaceholderText(QStringLiteral("unit"));
        e_.unitNameEdit->setToolTip(QStringLiteral(
            "Имя юнита (UnitName) для UnitDef и имён файлов по умолчанию."));
        addFormRow(form, QStringLiteral("Имя юнита:"), e_.unitNameEdit, e_.unitNameEdit->toolTip());

        e_.sideEdit = new QLineEdit(formHost);
        e_.sideEdit->setPlaceholderText(QStringLiteral("ARM"));
        e_.sideEdit->setToolTip(QStringLiteral("Сторона юнита для UnitDef (например, ARM или CORE)."));
        addFormRow(form, QStringLiteral("Сторона:"), e_.sideEdit, e_.sideEdit->toolTip());

        e_.objectNameEdit = new QLineEdit(formHost);
        e_.objectNameEdit->setToolTip(QStringLiteral(
            "Имя объекта (S3O без расширения). Пусто — <unit>.s3o. "
            "Путь по умолчанию: objects3d/<object>.s3o."));
        addFormRow(form, QStringLiteral("Имя объекта:"), e_.objectNameEdit, e_.objectNameEdit->toolTip());

        e_.scriptNameEdit = new QLineEdit(formHost);
        e_.scriptNameEdit->setToolTip(QStringLiteral(
            "Имя скрипта (без расширения). Пусто — <unit>.lua. "
            "Путь по умолчанию: scripts/<unit>.lua."));
        addFormRow(form, QStringLiteral("Имя скрипта:"), e_.scriptNameEdit, e_.scriptNameEdit->toolTip());

        auto* dirRow = new QWidget(formHost);
        auto* dirLayout = new QHBoxLayout(dirRow);
        dirLayout->setContentsMargins(0, 0, 0, 0);
        dirLayout->setSpacing(4);
        e_.outputDirectoryEdit = new QLineEdit(dirRow);
        e_.outputDirectoryEdit->setPlaceholderText(QStringLiteral("Пусто — выбрать при экспорте"));
        e_.outputDirectoryEdit->setToolTip(QStringLiteral(
            "Каталог, в который записываются S3O и пакет Recoil. Пусто — каталог будет выбран при экспорте."));
        e_.browseButton = new QPushButton(QStringLiteral("Обзор..."), dirRow);
        e_.browseButton->setToolTip(QStringLiteral("Выбрать каталог экспорта."));
        dirLayout->addWidget(e_.outputDirectoryEdit, 1);
        dirLayout->addWidget(e_.browseButton);
        addFormRow(form, QStringLiteral("Каталог:"), dirRow, e_.outputDirectoryEdit->toolTip());
        sec.layout->addWidget(formHost);

        e_.exportTexturesCheck = new QCheckBox(QStringLiteral("Экспортировать текстуры"), sec.body);
        e_.exportTexturesCheck->setToolTip(QStringLiteral(
            "Копировать текстуры модели в unittextures/ при экспорте пакета."));
        sec.layout->addWidget(e_.exportTexturesCheck);

        e_.exportCollisionLuaCheck = new QCheckBox(QStringLiteral("Генерировать Lua коллизий"), sec.body);
        e_.exportCollisionLuaCheck->setToolTip(QStringLiteral(
            "Записывать scripts/generated/<unit>_collision.lua с данными коллизий."));
        sec.layout->addWidget(e_.exportCollisionLuaCheck);

        e_.exportAnimationLuaCheck = new QCheckBox(QStringLiteral("Генерировать Lua анимации"), sec.body);
        e_.exportAnimationLuaCheck->setToolTip(QStringLiteral(
            "Записывать Lua-описание анимаций (если анимации есть)."));
        sec.layout->addWidget(e_.exportAnimationLuaCheck);

        e_.useExistingScriptsCheck = new QCheckBox(
            QStringLiteral("Не перезаписывать существующие Lua-скрипты"), sec.body);
        e_.useExistingScriptsCheck->setToolTip(QStringLiteral(
            "Экспорт пакета откажется перезаписывать существующие Lua-файлы "
            "(units/<unit>.lua, scripts/<unit>.lua и сгенерированные скрипты)."));
        sec.layout->addWidget(e_.useExistingScriptsCheck);

        e_.overwriteNote = new QLabel(
            QStringLiteral("Существующие Lua-скрипты не перезаписываются без подтверждения."), sec.body);
        e_.overwriteNote->setWordWrap(true);
        setItalic(e_.overwriteNote);
        sec.layout->addWidget(e_.overwriteNote);

        e_.exportS3OButton = new QPushButton(QStringLiteral("Экспорт S3O..."), sec.body);
        e_.exportS3OButton->setToolTip(QStringLiteral(
            "Экспортировать только бинарный S3O-файл (диалог выбора файла откроет главное окно)."));
        sec.layout->addWidget(e_.exportS3OButton);

        e_.exportPackageButton = new QPushButton(QStringLiteral("Экспорт пакета Recoil..."), sec.body);
        e_.exportPackageButton->setToolTip(QStringLiteral(
            "Экспортировать S3O, текстуры, UnitDef и Lua-скрипты в выбранный каталог."));
        sec.layout->addWidget(e_.exportPackageButton);
    }

    // ---------------------------------------------------------- handlers ---

    void connectSignals() {
        connectModelSignals();
        connectTransformSignals();
        connectAppearanceSignals();
        connectMeshSignals();
        connectPrimitiveSignals();
        connectPieceSignals();
        connectMaterialSignals();
        connectAnimationSignals();
        connectExportSignals();
    }

    void connectModelSignals() {
        QObject::connect(m_.nameEdit, &QLineEdit::editingFinished, owner_, [this] {
            if (loading_ || !context_) return;
            const QString trimmed = m_.nameEdit->text().trimmed();
            const Model& model = context_->document().model();
            if (trimmed.isEmpty()) {
                context_->setStatusMessage(QStringLiteral("Имя модели не может быть пустым."), 4000);
                refresh();
                return;
            }
            const std::string next = trimmed.toStdString();
            if (next == model.name) {
                if (m_.nameEdit->text() != trimmed) refresh();
                return;
            }
            commit(QStringLiteral("Переименовать модель"), [&](Model& m) {
                const std::string oldName = m.name;
                m.name = next;
                // Keep UnitName in sync only when it was derived from the old model name.
                if (m.exportSettings.unitName.empty() || m.exportSettings.unitName == oldName) {
                    m.exportSettings.unitName = next;
                }
                return true;
            }, QStringLiteral("Не удалось переименовать модель."));
        });

        auto connectTextureEdit = [this](QLineEdit* edit, std::string Model::* member, const QString& label) {
            QObject::connect(edit, &QLineEdit::editingFinished, owner_, [this, edit, member, label] {
                if (loading_ || !context_) return;
                const QString trimmed = edit->text().trimmed();
                const std::string next = trimmed.toStdString();
                const Model& model = context_->document().model();
                if (next == model.*member) {
                    if (edit->text() != trimmed) refresh();
                    return;
                }
                commit(label, [&](Model& m) {
                    m.*member = next;
                    return true;
                }, QStringLiteral("Не удалось изменить параметр модели."));
            });
        };
        connectTextureEdit(m_.texture1Edit, &Model::texture1, QStringLiteral("Текстура 1"));
        connectTextureEdit(m_.texture2Edit, &Model::texture2, QStringLiteral("Текстура 2"));

        auto connectS3OSpin = [this](QDoubleSpinBox* spin, const QString& label, float S3OProperties::* member) {
            QObject::connect(spin, qOverload<double>(&QDoubleSpinBox::valueChanged), owner_,
                [this, spin, label, member](double) {
                    if (loading_ || !context_) return;
                    const float value = static_cast<float>(spin->value());
                    commit(label, [&](Model& m) {
                        m.s3o.*member = value;
                        m.s3o.autoFit = false;
                        return true;
                    }, QStringLiteral("Не удалось изменить параметр S3O."));
                });
        };
        connectS3OSpin(m_.radiusSpin, QStringLiteral("Радиус S3O"), &S3OProperties::radius);
        connectS3OSpin(m_.heightSpin, QStringLiteral("Высота S3O"), &S3OProperties::height);

        connectVec(m_.mid, [this] {
            const Vec3 value = readVec(m_.mid);
            commit(QStringLiteral("Mid S3O"), [&](Model& m) {
                m.s3o.mid = value;
                m.s3o.autoFit = false;
                return true;
            }, QStringLiteral("Не удалось изменить параметр S3O."));
        });

        QObject::connect(m_.autoFitCheck, &QCheckBox::toggled, owner_, [this](bool checked) {
            if (loading_ || !context_) return;
            if (checked) {
                commit(QStringLiteral("Авто-расчёт S3O"), [](Model& m) {
                    applyAutoS3O(m);
                    return true;
                }, QStringLiteral("Не удалось выполнить авто-расчёт S3O."));
            } else {
                commit(QStringLiteral("Отключить авто-расчёт S3O"), [](Model& m) {
                    if (!m.s3o.autoFit) return false;
                    m.s3o.autoFit = false;
                    return true;
                }, QStringLiteral("Не удалось отключить авто-расчёт S3O."));
            }
        });

        QObject::connect(m_.autoFitButton, &QPushButton::clicked, owner_, [this] {
            if (loading_ || !context_) return;
            const Model& model = context_->document().model();
            const S3OProperties fit = computeAutoS3O(model);
            const S3OProperties& current = model.s3o;
            if (current.autoFit && sameVec(current.mid, fit.mid) &&
                std::fabs(current.radius - fit.radius) < 1e-6f &&
                std::fabs(current.height - fit.height) < 1e-6f) {
                context_->setStatusMessage(QStringLiteral("Параметры S3O уже соответствуют авто-расчёту."), 3000);
                refresh();
                return;
            }
            commit(QStringLiteral("Авто-расчёт S3O"), [](Model& m) {
                applyAutoS3O(m);
                return true;
            }, QStringLiteral("Не удалось выполнить авто-расчёт S3O."));
        });
    }

    void connectTransformSignals() {
        connectVec(t_.position, [this] {
            const PieceId id = context_->activePiece();
            if (id == kInvalidPiece) {
                refresh();
                return;
            }
            const Vec3 value = readVec(t_.position);
            commit(QStringLiteral("Позиция части"), [&](Model& m) {
                return setPiecePosition(m, id, value);
            }, QStringLiteral("Не удалось изменить позицию части (часть заблокирована)."));
        });

        connectVec(t_.rotation, [this] {
            const PieceId id = context_->activePiece();
            if (id == kInvalidPiece) {
                refresh();
                return;
            }
            const Vec3 value = readVec(t_.rotation);
            commit(QStringLiteral("Вращение части"), [&](Model& m) {
                return setPieceRotationEuler(m, id, value);
            }, QStringLiteral("Не удалось изменить вращение части (часть заблокирована)."));
        });

        connectVec(t_.scale, [this] {
            const PieceId id = context_->activePiece();
            if (id == kInvalidPiece) {
                refresh();
                return;
            }
            const Vec3 value = readVec(t_.scale);
            // Core rejects zero scale; commit fails, status is shown and refresh restores the value.
            commit(QStringLiteral("Масштаб части"), [&](Model& m) {
                return setPieceScale(m, id, value);
            }, QStringLiteral("Не удалось изменить масштаб части (часть заблокирована или масштаб равен 0)."));
        });

        connectVec(t_.pivot, [this] {
            const PieceId id = context_->activePiece();
            if (id == kInvalidPiece) {
                refresh();
                return;
            }
            const Vec3 value = readVec(t_.pivot);
            commit(QStringLiteral("Переместить Pivot"), [&](Model& m) {
                return setWorldPivotKeepGeometry(m, id, value);
            }, QStringLiteral("Не удалось переместить Pivot (часть заблокирована, сетка пуста или масштаб равен нулю)."));
        });

        auto connectPivotPreset = [this](QPushButton* button, PivotPreset preset) {
            QObject::connect(button, &QPushButton::clicked, owner_, [this, preset] {
                if (loading_ || !context_) return;
                context_->applyPivotPresetToSelection(preset);
            });
        };
        connectPivotPreset(t_.pivotGeometryCenterButton, PivotPreset::GeometryCenter);
        connectPivotPreset(t_.pivotBoundsButton, PivotPreset::BoundsCenter);
        connectPivotPreset(t_.pivotWorldButton, PivotPreset::WorldOrigin);
        connectPivotPreset(t_.pivotParentButton, PivotPreset::ParentOrigin);

        QObject::connect(t_.pivotVertexButton, &QPushButton::clicked, owner_, [this] {
            if (loading_ || !context_) return;
            context_->setPivotToSelectedVertex();
        });

        QObject::connect(t_.pivotResetButton, &QPushButton::clicked, owner_, [this] {
            if (loading_ || !context_) return;
            context_->resetPivotSelection();
        });

        QObject::connect(t_.pivotCopyButton, &QPushButton::clicked, owner_, [this] {
            if (loading_ || !context_) return;
            if (context_->copyPivotFromActive()) {
                syncPivotUiFromContext();
            }
        });

        QObject::connect(t_.pivotPasteButton, &QPushButton::clicked, owner_, [this] {
            if (loading_ || !context_) return;
            context_->pastePivotToSelection();
        });

        QObject::connect(t_.applyTransformButton, &QPushButton::clicked, owner_, [this] {
            if (loading_ || !context_) return;
            const PieceId id = context_->activePiece();
            if (id == kInvalidPiece) {
                refresh();
                return;
            }
            bool alreadyApplied = false;
            QString error;
            const bool ok = commit(QStringLiteral("Применить трансформацию"), [&](Model& m) {
                Piece* piece = m.findPiece(id);
                if (!piece || piece->locked) return false;
                if (isIdentityRotation(piece->transform.rotation) && isIdentityScale(piece->transform.scale)) {
                    alreadyApplied = true;
                    return false;
                }
                const TransformEditResult result = applyPieceTransform(m, id);
                if (!result.ok) {
                    error = qs(result.error);
                    return false;
                }
                return true;
            });
            if (!ok) {
                if (alreadyApplied) {
                    context_->setStatusMessage(
                        QStringLiteral("Трансформация уже применена: вращение и масштаб единичные."), 4000);
                } else if (!error.isEmpty()) {
                    context_->setStatusMessage(
                        QStringLiteral("Не удалось применить трансформацию: %1").arg(error), 6000);
                } else {
                    context_->setStatusMessage(QStringLiteral("Не удалось применить трансформацию части."), 5000);
                }
                refresh();
            }
        });

        QObject::connect(t_.resetTransformButton, &QPushButton::clicked, owner_, [this] {
            if (loading_ || !context_) return;
            const PieceId id = context_->activePiece();
            const Model& model = context_->document().model();
            const Piece* piece = model.findPiece(id);
            if (!piece) {
                refresh();
                return;
            }
            const Transform identity;
            if (sameVec(piece->transform.position, identity.position) &&
                isIdentityRotation(piece->transform.rotation) &&
                isIdentityScale(piece->transform.scale)) {
                context_->setStatusMessage(QStringLiteral("Трансформация уже сброшена."), 3000);
                refresh();
                return;
            }
            commit(QStringLiteral("Сбросить трансформацию"), [&](Model& m) {
                return resetPieceTransform(m, id);
            }, QStringLiteral("Не удалось сбросить трансформацию части (часть заблокирована)."));
        });

        auto connectMirror = [this](QPushButton* button, Axis axis, const QString& label) {
            QObject::connect(button, &QPushButton::clicked, owner_, [this, axis, label] {
                if (loading_ || !context_) return;
                const PieceId id = context_->activePiece();
                if (id == kInvalidPiece) {
                    refresh();
                    return;
                }
                commit(label, [&](Model& m) {
                    return mirrorPieceGeometry(m, id, axis);
                }, QStringLiteral("Не удалось отразить геометрию (часть заблокирована или сетка пуста)."));
            });
        };
        connectMirror(t_.mirrorXButton, Axis::X, QStringLiteral("Отразить X"));
        connectMirror(t_.mirrorYButton, Axis::Y, QStringLiteral("Отразить Y"));
        connectMirror(t_.mirrorZButton, Axis::Z, QStringLiteral("Отразить Z"));
    }

    void connectAppearanceSignals() {
        QObject::connect(app_.colorButton, &QPushButton::clicked, owner_, [this] {
            if (loading_ || !context_) return;
            const PieceId id = context_->activePiece();
            const Piece* piece = context_->document().model().findPiece(id);
            if (!piece) {
                refresh();
                return;
            }
            if (piece->locked) return;
            const QColor chosen = QColorDialog::getColor(
                diffuseColor(piece->editorColor), owner_, QStringLiteral("Цвет объекта"));
            if (!chosen.isValid()) return;
            const Vec3 color(std::clamp(chosen.redF(), 0.0f, 1.0f),
                             std::clamp(chosen.greenF(), 0.0f, 1.0f),
                             std::clamp(chosen.blueF(), 0.0f, 1.0f));
            const Piece* latest = context_->document().model().findPiece(id);
            if (!latest) {
                refresh();
                return;
            }
            if (sameVec(latest->editorColor, color, 1e-4f)) return;
            commit(QStringLiteral("Цвет объекта"), [&](Model& m) {
                Piece* target = m.findPiece(id);
                if (!target || target->locked) return false;
                target->editorColor = color;
                return true;
            }, QStringLiteral("Не удалось изменить цвет части (часть заблокирована)."));
        });

        QObject::connect(app_.opacitySpin, qOverload<double>(&QDoubleSpinBox::valueChanged), owner_,
            [this](double value) {
                if (loading_ || !context_) return;
                const PieceId id = context_->activePiece();
                if (id == kInvalidPiece) {
                    refresh();
                    return;
                }
                const float opacity = static_cast<float>(std::clamp(value / 100.0, 0.0, 1.0));
                commit(QStringLiteral("Прозрачность объекта"), [&](Model& m) {
                    Piece* target = m.findPiece(id);
                    if (!target || target->locked) return false;
                    target->editorOpacity = opacity;
                    return true;
                }, QStringLiteral("Не удалось изменить прозрачность части (часть заблокирована)."));
            });

        QObject::connect(app_.wireframeCheck, &QCheckBox::toggled, owner_, [this](bool checked) {
            if (loading_ || !context_) return;
            const PieceId id = context_->activePiece();
            if (id == kInvalidPiece) {
                refresh();
                return;
            }
            commit(QStringLiteral("Каркас части"), [&](Model& m) {
                Piece* target = m.findPiece(id);
                if (!target || target->locked) return false;
                target->editorWireframe = checked;
                return true;
            }, QStringLiteral("Не удалось изменить режим каркаса части (часть заблокирована)."));
        });

        QObject::connect(app_.excludeFromExportCheck, &QCheckBox::toggled, owner_, [this](bool checked) {
            if (loading_ || !context_) return;
            const PieceId id = context_->activePiece();
            if (id == kInvalidPiece) {
                refresh();
                return;
            }
            commit(QStringLiteral("Вспомогательная геометрия"), [&](Model& m) {
                Piece* target = m.findPiece(id);
                if (!target || target->locked) return false;
                target->excludedFromExport = checked;
                return true;
            }, QStringLiteral("Не удалось изменить признак вспомогательной геометрии (часть заблокирована)."));
        });
    }

    void connectMeshSignals() {
        QObject::connect(mesh_.recomputeNormalsButton, &QPushButton::clicked, owner_, [this] {
            if (loading_ || !context_) return;
            const PieceId id = context_->activePiece();
            if (id == kInvalidPiece) {
                refresh();
                return;
            }
            commit(QStringLiteral("Пересчитать нормали"), [&](Model& m) {
                const Piece* piece = m.findPiece(id);
                if (!piece || piece->locked || piece->mesh.empty()) return false;
                recomputePieceNormals(m, id);
                return true;
            }, QStringLiteral("Не удалось пересчитать нормали (часть заблокирована или сетка пуста)."));
        });

        QObject::connect(mesh_.cleanupMeshButton, &QPushButton::clicked, owner_, [this] {
            if (loading_ || !context_) return;
            const PieceId id = context_->activePiece();
            if (id == kInvalidPiece) {
                refresh();
                return;
            }
            bool processed = false;
            bool changed = false;
            size_t beforeVertices = 0;
            size_t beforeTriangles = 0;
            size_t afterVertices = 0;
            size_t afterTriangles = 0;
            size_t removedDegenerate = 0;
            const bool ok = commit(QStringLiteral("Очистить сетку"), [&](Model& m) {
                Piece* piece = m.findPiece(id);
                if (!piece || piece->locked || piece->mesh.empty()) return false;
                processed = true;
                beforeVertices = piece->mesh.vertices.size();
                beforeTriangles = piece->mesh.triangleCount();
                weldMeshVertices(piece->mesh, &removedDegenerate);
                afterVertices = piece->mesh.vertices.size();
                afterTriangles = piece->mesh.triangleCount();
                changed = afterVertices != beforeVertices || afterTriangles != beforeTriangles || removedDegenerate > 0;
                return changed;
            });
            if (ok) {
                context_->setStatusMessage(
                    QStringLiteral("Сетка очищена: вершин %1 → %2, треугольников %3 → %4, удалено вырожденных: %5.")
                        .arg(static_cast<qulonglong>(beforeVertices))
                        .arg(static_cast<qulonglong>(afterVertices))
                        .arg(static_cast<qulonglong>(beforeTriangles))
                        .arg(static_cast<qulonglong>(afterTriangles))
                        .arg(static_cast<qulonglong>(removedDegenerate)),
                    5000);
            } else {
                if (!processed) {
                    context_->setStatusMessage(
                        QStringLiteral("Не удалось очистить сетку (часть заблокирована или сетка пуста)."), 5000);
                } else if (changed) {
                    context_->setStatusMessage(QStringLiteral("Не удалось очистить сетку части."), 5000);
                } else {
                    context_->setStatusMessage(QStringLiteral("Сетка уже очищена: изменений нет."), 4000);
                }
                refresh();
            }
        });
    }

    void connectPrimitiveSignals() {
        auto connectSpin = [this](QSpinBox* spin, bool segments) {
            QObject::connect(spin, qOverload<int>(&QSpinBox::valueChanged), owner_, [this, segments](int value) {
                if (loading_ || !context_) return;
                const PieceId id = context_->activePiece();
                if (id == kInvalidPiece) {
                    refresh();
                    return;
                }
                commit(QStringLiteral("Параметры примитива"), [&](Model& m) {
                    Piece* piece = m.findPiece(id);
                    if (!piece || piece->locked) return false;
                    PrimitiveType type = PrimitiveType::Cube;
                    if (!primitiveTypeFromName(piece->primitiveType, &type) || !primitiveIsRounded(type)) {
                        return false;
                    }
                    PrimitiveParams params = primitiveParamsForPiece(*piece);
                    if (segments) {
                        if (params.segments == value) return false;
                        params.segments = value;
                    } else {
                        if (params.polygons == value) return false;
                        params.polygons = value;
                    }
                    return regeneratePrimitiveMesh(m, id, params);
                }, QStringLiteral("Не удалось изменить параметры примитива."));
            });
        };
        connectSpin(prim_.segmentsSpin, true);
        connectSpin(prim_.polygonsSpin, false);
    }

    void connectPieceSignals() {
        QObject::connect(p_.parentCombo, &QComboBox::currentIndexChanged, owner_, [this](int index) {
            if (loading_ || !context_ || index < 0) return;
            const Model& model = context_->document().model();
            const PieceId id = context_->activePiece();
            const Piece* piece = model.findPiece(id);
            if (!piece) {
                refresh();
                return;
            }
            const PieceId newParent = static_cast<PieceId>(p_.parentCombo->itemData(index).toUInt());
            if (newParent == kInvalidPiece || newParent == piece->parent) return;
            const std::vector<PieceId> selected = context_->selection();
            commit(QStringLiteral("Сменить родителя"), [&](Model& m) {
                return reparentPieces(m, selected, newParent, true);
            }, QStringLiteral("Не удалось сменить родителя выбранных частей (возможно, часть или новый родитель "
                              "заблокированы, либо образуется цикл)."));
        });

        QObject::connect(p_.visibleCheck, &QCheckBox::toggled, owner_, [this](bool checked) {
            if (loading_ || !context_) return;
            const PieceId id = context_->activePiece();
            if (id == kInvalidPiece) {
                refresh();
                return;
            }
            commit(QStringLiteral("Видимость части"), [&](Model& m) {
                return setPieceVisible(m, id, checked);
            }, QStringLiteral("Не удалось изменить видимость части."));
        });

        QObject::connect(p_.lockedCheck, &QCheckBox::toggled, owner_, [this](bool checked) {
            if (loading_ || !context_) return;
            const PieceId id = context_->activePiece();
            if (id == kInvalidPiece) {
                refresh();
                return;
            }
            commit(checked ? QStringLiteral("Заблокировать часть") : QStringLiteral("Разблокировать часть"),
                [&](Model& m) {
                    return setPieceLocked(m, id, checked);
                }, QStringLiteral("Не удалось изменить блокировку части."));
        });

        QObject::connect(p_.duplicateButton, &QPushButton::clicked, owner_, [this] {
            if (loading_ || !context_) return;
            const PieceId id = context_->activePiece();
            if (id == kInvalidPiece) {
                refresh();
                return;
            }
            PieceId newId = kInvalidPiece;
            QString error;
            const bool ok = commit(QStringLiteral("Дублировать часть"), [&](Model& m) {
                const Piece* source = m.findPiece(id);
                if (!source || source->isRoot() || source->locked) return false;
                const Result<PieceId> result = duplicatePiece(m, id, true, kInvalidPiece, true);
                if (!result) {
                    error = firstError(result.diagnostics);
                    return false;
                }
                newId = *result;
                return true;
            });
            if (ok) {
                context_->setSelection({newId}, newId);
            } else {
                context_->setStatusMessage(
                    QStringLiteral("Не удалось дублировать часть%1")
                        .arg(error.isEmpty() ? QStringLiteral(" (корень или часть заблокированы).")
                                             : QStringLiteral(": ") + error + QStringLiteral(".")),
                    6000);
                refresh();
            }
        });

        QObject::connect(p_.deleteButton, &QPushButton::clicked, owner_, [this] {
            if (loading_ || !context_) return;
            const PieceId id = context_->activePiece();
            if (id == kInvalidPiece) {
                refresh();
                return;
            }
            PieceId parent = kInvalidPiece;
            const bool ok = commit(QStringLiteral("Удалить часть"), [&](Model& m) {
                const Piece* piece = m.findPiece(id);
                if (!piece || piece->isRoot() || piece->locked) return false;
                parent = piece->parent;
                return removePiece(m, id);
            });
            if (ok) {
                if (parent != kInvalidPiece && context_->document().model().findPiece(parent)) {
                    context_->setSelection({parent}, parent);
                } else {
                    context_->clearSelection();
                }
            } else {
                context_->setStatusMessage(
                    QStringLiteral("Не удалось удалить часть: возможно, она или её потомки заблокированы."), 5000);
                refresh();
            }
        });

        QObject::connect(p_.addChildButton, &QPushButton::clicked, owner_, [this] {
            if (loading_ || !context_) return;
            const PieceId parentId = context_->activePiece();
            if (parentId == kInvalidPiece) {
                refresh();
                return;
            }
            PieceId newId = kInvalidPiece;
            QString error;
            const bool ok = commit(QStringLiteral("Добавить дочернюю часть"), [&](Model& m) {
                const Result<PieceId> result = addPiece(m, parentId);
                if (!result) {
                    error = firstError(result.diagnostics);
                    return false;
                }
                newId = *result;
                return true;
            });
            if (ok) {
                context_->setSelection({newId}, newId);
            } else {
                context_->setStatusMessage(
                    QStringLiteral("Не удалось добавить дочернюю часть%1")
                        .arg(error.isEmpty() ? QStringLiteral(".") : QStringLiteral(": ") + error + QStringLiteral(".")),
                    6000);
                refresh();
            }
        });

        QObject::connect(p_.addMarkerButton, &QPushButton::clicked, owner_, [this] {
            if (loading_ || !context_) return;
            const PieceId parentId = context_->activePiece();
            if (parentId == kInvalidPiece) {
                refresh();
                return;
            }
            PieceId newId = kInvalidPiece;
            QString error;
            const bool ok = commit(QStringLiteral("Добавить маркер"), [&](Model& m) {
                const std::string name = uniquePieceName(m, "marker");
                const Result<PieceId> result = addMarker(m, parentId, name, Vec3(0.0f));
                if (!result) {
                    error = firstError(result.diagnostics);
                    return false;
                }
                newId = *result;
                return true;
            });
            if (ok) {
                context_->setSelection({newId}, newId);
            } else {
                context_->setStatusMessage(
                    QStringLiteral("Не удалось добавить маркер%1")
                        .arg(error.isEmpty() ? QStringLiteral(".") : QStringLiteral(": ") + error + QStringLiteral(".")),
                    6000);
                refresh();
            }
        });
    }

    void connectMaterialSignals() {
        QObject::connect(mat_.list, &QListWidget::currentRowChanged, owner_, [this](int row) {
            if (loading_ || !context_) return;
            const int materialCount = static_cast<int>(context_->document().model().materials.size());
            if (row < 0 || row >= materialCount) return;
            selectedMaterial_ = row;
            loadMaterialEditors();
        });

        QObject::connect(mat_.nameEdit, &QLineEdit::editingFinished, owner_, [this] {
            if (loading_ || !context_) return;
            const Model& model = context_->document().model();
            const int materialCount = static_cast<int>(model.materials.size());
            if (selectedMaterial_ < 0 || selectedMaterial_ >= materialCount) {
                refresh();
                return;
            }
            const QString trimmed = mat_.nameEdit->text().trimmed();
            if (trimmed.isEmpty()) {
                context_->setStatusMessage(QStringLiteral("Имя материала не может быть пустым."), 4000);
                refresh();
                return;
            }
            const std::string next = trimmed.toStdString();
            if (next == model.materials[static_cast<size_t>(selectedMaterial_)].name) {
                if (mat_.nameEdit->text() != trimmed) refresh();
                return;
            }
            for (int i = 0; i < materialCount; ++i) {
                if (i != selectedMaterial_ && model.materials[static_cast<size_t>(i)].name == next) {
                    context_->setStatusMessage(
                        QStringLiteral("Материал с именем «%1» уже существует.").arg(qs(next)), 5000);
                    refresh();
                    return;
                }
            }
            const int index = selectedMaterial_;
            commit(QStringLiteral("Переименовать материал"), [&](Model& m) {
                if (index < 0 || index >= static_cast<int>(m.materials.size())) return false;
                if (m.findMaterial(next) >= 0) return false;
                m.materials[static_cast<size_t>(index)].name = next;
                return true;
            }, QStringLiteral("Не удалось переименовать материал."));
        });

        auto connectTextureCombo = [this](QComboBox* combo, std::string Material::* member, const QString& label) {
            QObject::connect(combo, &QComboBox::currentIndexChanged, owner_, [this, combo, member, label](int) {
                if (loading_ || !context_) return;
                const Model& model = context_->document().model();
                const int index = selectedMaterial_;
                if (index < 0 || index >= static_cast<int>(model.materials.size())) {
                    refresh();
                    return;
                }
                const std::string next = combo->currentData().toString().toStdString();
                if (next == model.materials[static_cast<size_t>(index)].*member) return;
                commit(label, [&](Model& m) {
                    if (index < 0 || index >= static_cast<int>(m.materials.size())) return false;
                    m.materials[static_cast<size_t>(index)].*member = next;
                    return true;
                }, QStringLiteral("Не удалось изменить текстуру материала."));
            });
        };
        connectTextureCombo(mat_.colorTextureCombo, &Material::colorTexture,
            QStringLiteral("Цветовая текстура материала"));
        connectTextureCombo(mat_.otherTextureCombo, &Material::otherTexture,
            QStringLiteral("Дополнительная текстура материала"));

        QObject::connect(mat_.diffuseButton, &QPushButton::clicked, owner_, [this] {
            if (loading_ || !context_) return;
            const Model& model = context_->document().model();
            const int index = selectedMaterial_;
            if (index < 0 || index >= static_cast<int>(model.materials.size())) return;
            const QColor chosen = QColorDialog::getColor(
                diffuseColor(model.materials[static_cast<size_t>(index)].diffuse), owner_,
                QStringLiteral("Цвет диффузии материала"));
            if (!chosen.isValid()) return;
            const Vec3 color(static_cast<float>(chosen.redF()), static_cast<float>(chosen.greenF()),
                             static_cast<float>(chosen.blueF()));
            const Model& latest = context_->document().model();
            if (index >= static_cast<int>(latest.materials.size())) {
                refresh();
                return;
            }
            if (sameVec(latest.materials[static_cast<size_t>(index)].diffuse, color, 1e-4f)) return;
            commit(QStringLiteral("Цвет материала"), [&](Model& m) {
                if (index < 0 || index >= static_cast<int>(m.materials.size())) return false;
                m.materials[static_cast<size_t>(index)].diffuse = color;
                return true;
            }, QStringLiteral("Не удалось изменить цвет материала."));
        });

        QObject::connect(mat_.opacitySpin, qOverload<double>(&QDoubleSpinBox::valueChanged), owner_,
            [this](double value) {
                if (loading_ || !context_) return;
                const Model& model = context_->document().model();
                const int index = selectedMaterial_;
                if (index < 0 || index >= static_cast<int>(model.materials.size())) {
                    refresh();
                    return;
                }
                const float next = static_cast<float>(value);
                if (std::fabs(model.materials[static_cast<size_t>(index)].opacity - next) < 1e-6f) return;
                commit(QStringLiteral("Непрозрачность материала"), [&](Model& m) {
                    if (index < 0 || index >= static_cast<int>(m.materials.size())) return false;
                    m.materials[static_cast<size_t>(index)].opacity = next;
                    return true;
                }, QStringLiteral("Не удалось изменить непрозрачность материала."));
            });

        QObject::connect(mat_.assignButton, &QPushButton::clicked, owner_, [this] {
            if (loading_ || !context_) return;
            const int index = selectedMaterial_;
            const std::vector<PieceId> selection = context_->selection();
            if (index < 0 || index >= static_cast<int>(context_->document().model().materials.size())) return;
            if (selection.empty()) {
                context_->setStatusMessage(QStringLiteral("Не выбрано ни одной части."), 4000);
                refresh();
                return;
            }
            int lockedCount = 0;
            bool anyChanged = false;
            const bool ok = commit(QStringLiteral("Назначить материал"), [&](Model& m) {
                if (index < 0 || index >= static_cast<int>(m.materials.size())) return false;
                lockedCount = 0;
                anyChanged = false;
                for (PieceId pieceId : selection) {
                    Piece* piece = m.findPiece(pieceId);
                    if (!piece) continue;
                    if (piece->locked) {
                        ++lockedCount;
                        continue;
                    }
                    if (piece->material != index) {
                        piece->material = index;
                        anyChanged = true;
                    }
                }
                return anyChanged;
            });
            if (ok) {
                if (lockedCount > 0) {
                    context_->setStatusMessage(
                        QStringLiteral("Материал назначен; пропущено заблокированных частей: %1.").arg(lockedCount),
                        4000);
                }
            } else {
                if (lockedCount > 0 && !anyChanged) {
                    context_->setStatusMessage(
                        QStringLiteral("Материал не назначен: все выбранные части заблокированы."), 5000);
                } else if (!anyChanged) {
                    context_->setStatusMessage(
                        QStringLiteral("У выбранных частей уже назначен этот материал."), 4000);
                } else {
                    context_->setStatusMessage(QStringLiteral("Не удалось назначить материал."), 5000);
                }
                refresh();
            }
        });

        QObject::connect(mat_.addButton, &QPushButton::clicked, owner_, [this] {
            if (loading_ || !context_) return;
            int newIndex = -1;
            const bool ok = commit(QStringLiteral("Добавить материал"), [&](Model& m) {
                Material material;
                std::string name = "material";
                for (int suffix = 2; m.findMaterial(name) >= 0; ++suffix) {
                    name = "material_" + std::to_string(suffix);
                }
                material.name = name;
                material.colorTexture = m.texture1;
                material.otherTexture = m.texture2;
                m.materials.push_back(std::move(material));
                newIndex = static_cast<int>(m.materials.size()) - 1;
                return true;
            }, QStringLiteral("Не удалось добавить материал."));
            if (ok && newIndex >= 0) {
                selectedMaterial_ = newIndex;
                refresh();
            }
        });

        QObject::connect(mat_.deleteButton, &QPushButton::clicked, owner_, [this] {
            if (loading_ || !context_) return;
            const Model& model = context_->document().model();
            const int index = selectedMaterial_;
            const int materialCount = static_cast<int>(model.materials.size());
            if (index < 0 || index >= materialCount) return;
            if (materialCount <= 1) {
                context_->setStatusMessage(QStringLiteral("Нельзя удалить единственный материал."), 4000);
                refresh();
                return;
            }
            const int referenced = materialReferenceCount(model, index);
            if (referenced > 0) {
                context_->setStatusMessage(
                    QStringLiteral("Материал «%1» используется частями (%2) — сначала назначьте им другой материал.")
                        .arg(qs(model.materials[static_cast<size_t>(index)].name)).arg(referenced),
                    6000);
                refresh();
                return;
            }
            const bool ok = commit(QStringLiteral("Удалить материал"), [&](Model& m) {
                if (index < 0 || index >= static_cast<int>(m.materials.size())) return false;
                if (m.materials.size() <= 1) return false;
                for (const Piece& piece : m.pieces) {
                    if (piece.material == index) return false;
                }
                m.materials.erase(m.materials.begin() + index);
                for (Piece& piece : m.pieces) {
                    if (piece.material > index) --piece.material;
                }
                return true;
            }, QStringLiteral("Не удалось удалить материал."));
            if (ok) {
                const int count = static_cast<int>(context_->document().model().materials.size());
                selectedMaterial_ = std::min(index, std::max(0, count - 1));
                refresh();
            }
        });
    }

    void connectAnimationSignals() {
        QObject::connect(a_.stopPreviewButton, &QPushButton::clicked, owner_, [this] {
            if (loading_ || !context_) return;
            context_->clearAnimationPose();
            context_->setStatusMessage(QStringLiteral("Предпросмотр анимации остановлен."), 2500);
        });
    }

    void connectExportSignals() {
        auto connectExportLine = [this](QLineEdit* edit, const QString& label, std::string ExportSettings::* member,
                                        bool allowEmpty, const QString& emptyError) {
            QObject::connect(edit, &QLineEdit::editingFinished, owner_,
                [this, edit, label, member, allowEmpty, emptyError] {
                    if (loading_ || !context_) return;
                    const QString trimmed = edit->text().trimmed();
                    const std::string next = trimmed.toStdString();
                    if (next.empty() && !allowEmpty) {
                        context_->setStatusMessage(emptyError, 4000);
                        refresh();
                        return;
                    }
                    const ExportSettings& settings = context_->document().model().exportSettings;
                    if (next == settings.*member) {
                        if (edit->text() != trimmed) refresh();
                        return;
                    }
                    commit(label, [&](Model& m) {
                        m.exportSettings.*member = next;
                        return true;
                    }, QStringLiteral("Не удалось изменить параметр экспорта."));
                });
        };
        connectExportLine(e_.unitNameEdit, QStringLiteral("Имя юнита"), &ExportSettings::unitName, false,
            QStringLiteral("Имя юнита не может быть пустым."));
        connectExportLine(e_.sideEdit, QStringLiteral("Сторона юнита"), &ExportSettings::side, false,
            QStringLiteral("Сторона юнита не может быть пустой (например, ARM или CORE)."));
        connectExportLine(e_.objectNameEdit, QStringLiteral("Имя объекта"), &ExportSettings::objectName, true, {});
        connectExportLine(e_.scriptNameEdit, QStringLiteral("Имя скрипта"), &ExportSettings::scriptName, true, {});
        connectExportLine(e_.outputDirectoryEdit, QStringLiteral("Каталог экспорта"),
            &ExportSettings::outputDirectory, true, {});

        QObject::connect(e_.browseButton, &QPushButton::clicked, owner_, [this] {
            if (loading_ || !context_) return;
            QString start = qs(context_->document().model().exportSettings.outputDirectory).trimmed();
            if (start.isEmpty() || !QDir(start).exists()) start = QDir::currentPath();
            const QString dir = QFileDialog::getExistingDirectory(
                owner_, QStringLiteral("Выберите каталог экспорта"), start);
            if (dir.isEmpty()) return;
            const std::string next = dir.toStdString();
            if (next == context_->document().model().exportSettings.outputDirectory) return;
            commit(QStringLiteral("Каталог экспорта"), [&](Model& m) {
                m.exportSettings.outputDirectory = next;
                return true;
            }, QStringLiteral("Не удалось изменить каталог экспорта."));
        });

        auto connectExportCheck = [this](QCheckBox* check, const QString& label, bool ExportSettings::* member) {
            QObject::connect(check, &QCheckBox::toggled, owner_, [this, label, member](bool checked) {
                if (loading_ || !context_) return;
                commit(label, [&](Model& m) {
                    m.exportSettings.*member = checked;
                    return true;
                }, QStringLiteral("Не удалось изменить параметр экспорта."));
            });
        };
        connectExportCheck(e_.exportTexturesCheck, QStringLiteral("Экспорт текстур"), &ExportSettings::exportTextures);
        connectExportCheck(e_.exportCollisionLuaCheck, QStringLiteral("Экспорт Lua коллизий"),
            &ExportSettings::exportCollisionLua);
        connectExportCheck(e_.exportAnimationLuaCheck, QStringLiteral("Экспорт Lua анимации"),
            &ExportSettings::exportAnimationLua);
        connectExportCheck(e_.useExistingScriptsCheck, QStringLiteral("Защита существующих скриптов"),
            &ExportSettings::useExistingScripts);

        QObject::connect(e_.exportS3OButton, &QPushButton::clicked, owner_, [this] {
            emit owner_->exportS3ORequested();
        });
        QObject::connect(e_.exportPackageButton, &QPushButton::clicked, owner_, [this] {
            emit owner_->exportPackageRequested();
        });
    }

    // ----------------------------------------------------------- helpers ---

    static int materialReferenceCount(const Model& model, int materialIndex) {
        int count = 0;
        for (const Piece& piece : model.pieces) {
            if (piece.material == materialIndex) ++count;
        }
        return count;
    }

    static std::vector<ComboItem> textureComboItems(const Model& model, const std::string& current) {
        std::vector<ComboItem> items;
        const QString noneData = QStringLiteral("");
        items.push_back({QStringLiteral("(нет)"), noneData});
        for (const TextureAsset& asset : model.textures) {
            if (asset.name.empty()) continue;
            const QString name = qs(asset.name);
            items.push_back({name, name});
        }
        const QString currentName = qs(current);
        if (!currentName.isEmpty()) {
            bool found = false;
            for (const ComboItem& item : items) {
                if (item.data.toString() == currentName) {
                    found = true;
                    break;
                }
            }
            if (!found) items.push_back({currentName, currentName});
        }
        return items;
    }

    void setPieceControlsEnabled(bool enabled) {
        setVecEnabled(t_.position, enabled);
        setVecEnabled(t_.rotation, enabled);
        setVecEnabled(t_.scale, enabled);
        setVecEnabled(t_.pivot, enabled);
        if (context_) {
            const Model& model = context_->document().model();
            const Piece* active = model.findPiece(context_->activePiece());
            updatePivotActionStates(active, enabled);
        }
        t_.applyTransformButton->setEnabled(enabled);
        t_.resetTransformButton->setEnabled(enabled);
        t_.mirrorXButton->setEnabled(enabled);
        t_.mirrorYButton->setEnabled(enabled);
        t_.mirrorZButton->setEnabled(enabled);

        mesh_.recomputeNormalsButton->setEnabled(enabled);
        mesh_.cleanupMeshButton->setEnabled(enabled);

        p_.parentCombo->setEnabled(enabled);
        p_.visibleCheck->setEnabled(enabled);
        p_.duplicateButton->setEnabled(enabled);
        p_.deleteButton->setEnabled(enabled);
        p_.addChildButton->setEnabled(enabled);
        p_.addMarkerButton->setEnabled(enabled);

        app_.colorButton->setEnabled(enabled);
        app_.opacitySpin->setEnabled(enabled);
        app_.wireframeCheck->setEnabled(enabled);
        app_.excludeFromExportCheck->setEnabled(enabled);
    }

    void loadMaterialEditors() {
        const QScopedValueRollback<bool> guard(loading_, true);
        if (!context_) return;
        const Model& model = context_->document().model();
        const Piece* active = model.findPiece(context_->activePiece());
        const int materialCount = static_cast<int>(model.materials.size());
        const bool valid = selectedMaterial_ >= 0 && selectedMaterial_ < materialCount;

        if (!active) {
            mat_.activeMaterialLabel->setText(QStringLiteral("Материал активной части: часть не выбрана"));
        } else if (active->material >= 0 && active->material < materialCount) {
            mat_.activeMaterialLabel->setText(
                QStringLiteral("Материал активной части: %1 (#%2)")
                    .arg(qs(model.materials[static_cast<size_t>(active->material)].name))
                    .arg(active->material));
        } else {
            mat_.activeMaterialLabel->setText(QStringLiteral("Материал активной части: не назначен"));
        }

        auto setEditorsEnabled = [&](bool enabled) {
            mat_.nameEdit->setEnabled(enabled);
            mat_.colorTextureCombo->setEnabled(enabled);
            mat_.otherTextureCombo->setEnabled(enabled);
            mat_.diffuseButton->setEnabled(enabled);
            mat_.opacitySpin->setEnabled(enabled);
        };

        if (!valid) {
            withBlocked(mat_.nameEdit, [&] { mat_.nameEdit->clear(); });
            setComboItems(mat_.colorTextureCombo, {}, QString());
            setComboItems(mat_.otherTextureCombo, {}, QString());
            styleColorButton(mat_.diffuseButton, QColor(128, 128, 128));
            withBlocked(mat_.opacitySpin, [&] { mat_.opacitySpin->setValue(0.0); });
            setEditorsEnabled(false);
            mat_.assignButton->setEnabled(false);
            mat_.deleteButton->setEnabled(false);
            mat_.deleteButton->setToolTip(QStringLiteral("Нет материалов для удаления."));
            return;
        }

        const Material& material = model.materials[static_cast<size_t>(selectedMaterial_)];
        withBlocked(mat_.nameEdit, [&] { mat_.nameEdit->setText(qs(material.name)); });
        setComboItems(mat_.colorTextureCombo, textureComboItems(model, material.colorTexture),
            qs(material.colorTexture));
        setComboItems(mat_.otherTextureCombo, textureComboItems(model, material.otherTexture),
            qs(material.otherTexture));
        styleColorButton(mat_.diffuseButton, diffuseColor(material.diffuse));
        withBlocked(mat_.opacitySpin, [&] {
            mat_.opacitySpin->setValue(static_cast<double>(std::clamp(material.opacity, 0.0f, 1.0f)));
        });
        setEditorsEnabled(true);
        mat_.assignButton->setEnabled(!context_->selection().empty());

        const int referenced = materialReferenceCount(model, selectedMaterial_);
        const bool canDelete = materialCount > 1 && referenced == 0;
        mat_.deleteButton->setEnabled(canDelete);
        if (materialCount <= 1) {
            mat_.deleteButton->setToolTip(QStringLiteral("Нельзя удалить единственный материал."));
        } else if (referenced > 0) {
            mat_.deleteButton->setToolTip(
                QStringLiteral("Материал используется частями (%1) — сначала переназначьте их.").arg(referenced));
        } else {
            mat_.deleteButton->setToolTip(QStringLiteral("Удалить выбранный материал."));
        }
    }

    // ----------------------------------------------------------- refresh ---

    void updateMoveStepLabel() {
        if (!t_.moveStepLabel) return;
        if (!context_) {
            t_.moveStepLabel->clear();
            return;
        }
        const renderer::MoveSnapMode mode = context_->moveSnapMode();
        const renderer::MoveSnapSettings settings = context_->moveSnapSettings();
        switch (mode) {
            case renderer::MoveSnapMode::Free:
                t_.moveStepLabel->setText(
                    QStringLiteral("Шаг перемещения: свободно (Ctrl: %1, Shift: %2)")
                        .arg(fmtMoveStep(settings.standardStep), fmtMoveStep(settings.fineStep)));
                break;
            case renderer::MoveSnapMode::Standard:
                t_.moveStepLabel->setText(
                    QStringLiteral("Шаг перемещения: %1 (Ctrl)").arg(fmtMoveStep(context_->moveSnapStep())));
                break;
            case renderer::MoveSnapMode::Fine:
                t_.moveStepLabel->setText(
                    QStringLiteral("Шаг перемещения: %1 (Shift)").arg(fmtMoveStep(context_->moveSnapStep())));
                break;
            case renderer::MoveSnapMode::Grid:
                t_.moveStepLabel->setText(
                    QStringLiteral("Шаг перемещения: %1 (Grid)").arg(fmtMoveStep(context_->moveSnapStep())));
                break;
        }
    }

    void refresh() {
        if (!context_) return;
        const QScopedValueRollback<bool> guard(loading_, true);
        const Model& model = context_->document().model();
        const PieceId activeId = context_->activePiece();
        const Piece* active = model.findPiece(activeId);
        const bool hasPiece = active != nullptr;
        const bool locked = hasPiece && active->locked;
        const bool editable = hasPiece && !locked;
        const size_t selectedCount = context_->selection().size();

        updateMoveStepLabel();
        refreshModelSection(model);
        refreshTransformSection(model, active, activeId, selectedCount, editable);
        refreshAppearanceSection(model, active, editable);
        refreshMeshSection(model, active, editable);
        refreshPrimitiveSection(model, active, editable);
        refreshPieceSection(model, active, editable);
        refreshMaterialSection(model, active);
        refreshAnimationSection(model);
        refreshExportSection(model);
    }

    void refreshModelSection(const Model& model) {
        withBlocked(m_.nameEdit, [&] { m_.nameEdit->setText(qs(model.name)); });
        withBlocked(m_.sourceFormatEdit, [&] { m_.sourceFormatEdit->setText(qs(model.sourceFormat)); });
        m_.sourceFormatEdit->setPlaceholderText(QStringLiteral("—"));
        withBlocked(m_.texture1Edit, [&] { m_.texture1Edit->setText(qs(model.texture1)); });
        withBlocked(m_.texture2Edit, [&] { m_.texture2Edit->setText(qs(model.texture2)); });

        const ModelStats stats = computeStats(model);
        m_.statsLabel->setText(
            QStringLiteral("Частей: %1 · вершин: %2 · треугольников: %3")
                .arg(static_cast<qulonglong>(stats.pieces))
                .arg(static_cast<qulonglong>(stats.vertices))
                .arg(static_cast<qulonglong>(stats.triangles)));

        withBlocked(m_.radiusSpin, [&] { m_.radiusSpin->setValue(static_cast<double>(model.s3o.radius)); });
        withBlocked(m_.heightSpin, [&] { m_.heightSpin->setValue(static_cast<double>(model.s3o.height)); });
        setVecBlocked(m_.mid, model.s3o.mid);
        withBlocked(m_.autoFitCheck, [&] { m_.autoFitCheck->setChecked(model.s3o.autoFit); });

        const BoundingBox bounds = modelBounds(model, true);
        if (bounds.valid) {
            m_.boundsLabel->setText(
                QStringLiteral("Границы геометрии: min %1 · max %2 · размер %3")
                    .arg(fmtVec(bounds.min, 3), fmtVec(bounds.max, 3), fmtVec(bounds.size(), 3)));
        } else {
            m_.boundsLabel->setText(QStringLiteral("Границы геометрии: нет геометрии"));
        }

        const S3OProperties fit = computeAutoS3O(model);
        m_.autoValuesLabel->setText(
            QStringLiteral("Авто-расчёт: радиус %1 · высота %2 · центр %3")
                .arg(fmtNum(fit.radius, 3), fmtNum(fit.height, 3), fmtVec(fit.mid, 3)));
    }

    void refreshTransformSection(const Model& model, const Piece* active, PieceId activeId,
                                 size_t selectedCount, bool editable) {
        QString selection = QStringLiteral("Выбрано частей: %1").arg(static_cast<qulonglong>(selectedCount));
        if (active) {
            selection += QStringLiteral(" · активная: %1").arg(qs(active->name));
            if (active->locked) selection += QStringLiteral(" (заблокирована)");
        } else {
            selection += QStringLiteral(" · часть не выбрана");
        }
        t_.selectionLabel->setText(selection);

        setPieceControlsEnabled(editable);
        updateSelectedVertexLabel(model);
        updatePivotActionStates(active, editable);

        const QString disabledHint = !active
            ? QStringLiteral(" Сначала выберите часть.")
            : (active->locked ? QStringLiteral(" Часть заблокирована — снимите флажок «Заблокирована» в разделе «Части».")
                              : QString());
        setVecToolTip(t_.position,
            QStringLiteral("Позиция (локальное смещение) части относительно родителя.") + disabledHint);
        setVecToolTip(t_.rotation,
            QStringLiteral("Вращение Эйлера в градусах относительно родителя.") + disabledHint);
        setVecToolTip(t_.scale,
            QStringLiteral("Масштаб части относительно родителя. 0 недопустим.") + disabledHint);
        setVecToolTip(t_.pivot,
            QStringLiteral("Мировая позиция Pivot (начала части). При изменении геометрия остаётся на месте.") +
                disabledHint);

        if (active) {
            setVecBlocked(t_.position, active->transform.position);
            setVecBlocked(t_.rotation, toEulerDegrees(active->transform.rotation));
            setVecBlocked(t_.scale, active->transform.scale);
            setVecBlocked(t_.pivot, context_->displayWorldPivot(activeId));
        } else {
            const Vec3 zero(0.0f);
            setVecBlocked(t_.position, zero);
            setVecBlocked(t_.rotation, zero);
            setVecBlocked(t_.scale, Vec3(1.0f));
            setVecBlocked(t_.pivot, zero);
        }

        const bool nonIdentity = active && (!isIdentityRotation(active->transform.rotation) ||
                                            !isIdentityScale(active->transform.scale));
        t_.bakeNote->setVisible(nonIdentity);
    }

    void refreshAppearanceSection(const Model&, const Piece* active, bool editable) {
        const QColor defaultColor = diffuseColor(Vec3(0.72f, 0.74f, 0.78f));
        if (!active) {
            styleColorButton(app_.colorButton, defaultColor);
            app_.colorButton->setEnabled(false);
            withBlocked(app_.opacitySpin, [&] { app_.opacitySpin->setValue(100.0); });
            app_.opacitySpin->setEnabled(false);
            withBlocked(app_.wireframeCheck, [&] { app_.wireframeCheck->setChecked(false); });
            app_.wireframeCheck->setEnabled(false);
            withBlocked(app_.excludeFromExportCheck, [&] { app_.excludeFromExportCheck->setChecked(false); });
            app_.excludeFromExportCheck->setEnabled(false);
            return;
        }

        styleColorButton(app_.colorButton, diffuseColor(active->editorColor));
        app_.colorButton->setEnabled(editable);

        const double opacity = std::isfinite(active->editorOpacity)
            ? std::clamp(static_cast<double>(active->editorOpacity), 0.0, 1.0)
            : 1.0;
        withBlocked(app_.opacitySpin, [&] { app_.opacitySpin->setValue(opacity * 100.0); });
        app_.opacitySpin->setEnabled(editable);

        withBlocked(app_.wireframeCheck, [&] { app_.wireframeCheck->setChecked(active->editorWireframe); });
        app_.wireframeCheck->setEnabled(editable);

        withBlocked(app_.excludeFromExportCheck, [&] {
            app_.excludeFromExportCheck->setChecked(active->excludedFromExport);
        });
        app_.excludeFromExportCheck->setEnabled(editable);
    }

    void refreshMeshSection(const Model& model, const Piece* active, bool editable) {
        if (!active) {
            mesh_.verticesLabel->setText(QStringLiteral("—"));
            mesh_.trianglesLabel->setText(QStringLiteral("—"));
            mesh_.boundsLabel->setText(QStringLiteral("—"));
            mesh_.materialLabel->setText(QStringLiteral("—"));
            mesh_.emptyLabel->setVisible(false);
            mesh_.recomputeNormalsButton->setEnabled(false);
            mesh_.cleanupMeshButton->setEnabled(false);
            return;
        }

        const Mesh& mesh = active->mesh;
        mesh_.verticesLabel->setText(QString::number(static_cast<qulonglong>(mesh.vertices.size())));
        mesh_.trianglesLabel->setText(QString::number(static_cast<qulonglong>(mesh.triangleCount())));

        const BoundingBox bounds = localBounds(mesh);
        if (bounds.valid) {
            mesh_.boundsLabel->setText(
                QStringLiteral("min %1\nmax %2\nразмер %3")
                    .arg(fmtVec(bounds.min, 3), fmtVec(bounds.max, 3), fmtVec(bounds.size(), 3)));
        } else {
            mesh_.boundsLabel->setText(QStringLiteral("—"));
        }

        const int materialCount = static_cast<int>(model.materials.size());
        if (active->material >= 0 && active->material < materialCount) {
            mesh_.materialLabel->setText(
                QStringLiteral("%1 (#%2)")
                    .arg(qs(model.materials[static_cast<size_t>(active->material)].name))
                    .arg(active->material));
        } else {
            mesh_.materialLabel->setText(QStringLiteral("— (не назначен)"));
        }

        const bool empty = mesh.empty();
        mesh_.emptyLabel->setVisible(empty);
        const bool canEditMesh = editable && !empty;
        mesh_.recomputeNormalsButton->setEnabled(canEditMesh);
        mesh_.cleanupMeshButton->setEnabled(canEditMesh);
        t_.mirrorXButton->setEnabled(canEditMesh);
        t_.mirrorYButton->setEnabled(canEditMesh);
        t_.mirrorZButton->setEnabled(canEditMesh);
    }

    void refreshPrimitiveSection(const Model&, const Piece* active, bool editable) {
        PrimitiveType type = PrimitiveType::Cube;
        const bool rounded =
            active && primitiveTypeFromName(active->primitiveType, &type) && primitiveIsRounded(type);
        prim_.box->setVisible(rounded);
        if (!rounded) {
            const PrimitiveParams defaults;
            withBlocked(prim_.segmentsSpin, [&] { prim_.segmentsSpin->setValue(defaults.segments); });
            prim_.segmentsSpin->setEnabled(false);
            withBlocked(prim_.polygonsSpin, [&] { prim_.polygonsSpin->setValue(defaults.polygons); });
            prim_.polygonsSpin->setEnabled(false);
            return;
        }

        const PrimitiveParams params = primitiveParamsForPiece(*active);
        withBlocked(prim_.segmentsSpin, [&] { prim_.segmentsSpin->setValue(params.segments); });
        prim_.segmentsSpin->setEnabled(editable);
        withBlocked(prim_.polygonsSpin, [&] { prim_.polygonsSpin->setValue(params.polygons); });
        prim_.polygonsSpin->setEnabled(editable);
    }

    void refreshPieceSection(const Model& model, const Piece* active, bool editable) {
        const bool hasPiece = active != nullptr;
        const bool locked = hasPiece && active->locked;

        if (active) {
            p_.activeLabel->setText(QStringLiteral("%1 (ID %2)").arg(qs(active->name)).arg(active->id));
        } else {
            p_.activeLabel->setText(QStringLiteral("—"));
        }

        std::vector<ComboItem> parentItems;
        QVariant currentParent;
        if (active && !active->isRoot()) {
            for (PieceId candidate : preorderPieces(model)) {
                if (!canReparentPiece(model, active->id, candidate)) continue;
                const Piece* candidatePiece = model.findPiece(candidate);
                const QString name = candidatePiece ? qs(candidatePiece->name) : QStringLiteral("?");
                parentItems.push_back({QStringLiteral("%1 (ID %2)").arg(name).arg(candidate),
                                       QVariant::fromValue<uint>(candidate)});
            }
            bool foundCurrent = false;
            for (const ComboItem& item : parentItems) {
                if (item.data.toUInt() == active->parent) {
                    foundCurrent = true;
                    break;
                }
            }
            if (!foundCurrent && active->parent != kInvalidPiece) {
                const Piece* parentPiece = model.findPiece(active->parent);
                const QString name = parentPiece ? qs(parentPiece->name) : QStringLiteral("?");
                parentItems.push_back({QStringLiteral("%1 (ID %2)").arg(name).arg(active->parent),
                                       QVariant::fromValue<uint>(active->parent)});
            }
            currentParent = QVariant::fromValue<uint>(active->parent);
        } else if (active) {
            parentItems.push_back({QStringLiteral("— (корень)"), QVariant::fromValue<uint>(kInvalidPiece)});
            currentParent = QVariant::fromValue<uint>(kInvalidPiece);
        }
        setComboItems(p_.parentCombo, parentItems, currentParent);
        const bool canReparent = editable && active && !active->isRoot();
        p_.parentCombo->setEnabled(canReparent);
        if (!active) {
            p_.parentCombo->setToolTip(QStringLiteral("Нет активной части."));
        } else if (active->isRoot()) {
            p_.parentCombo->setToolTip(QStringLiteral("Активная часть — корень; корень нельзя переместить к другому родителю."));
        } else if (locked) {
            p_.parentCombo->setToolTip(QStringLiteral("Активная часть заблокирована — смена родителя выбранных частей недоступна."));
        } else {
            p_.parentCombo->setToolTip(
                QStringLiteral("Сменить родителя всех выбранных частей с сохранением положения в мире."));
        }

        withBlocked(p_.visibleCheck, [&] { p_.visibleCheck->setChecked(hasPiece && active->visible); });
        p_.visibleCheck->setEnabled(editable);
        if (!hasPiece) {
            p_.visibleCheck->setToolTip(QStringLiteral("Нет активной части."));
        } else if (locked) {
            p_.visibleCheck->setToolTip(
                QStringLiteral("Часть заблокирована — снимите флажок «Заблокирована», чтобы изменить видимость."));
        } else {
            p_.visibleCheck->setToolTip(QStringLiteral("Показывать часть в области просмотра."));
        }

        withBlocked(p_.lockedCheck, [&] { p_.lockedCheck->setChecked(locked); });
        p_.lockedCheck->setEnabled(hasPiece);
        p_.lockedCheck->setToolTip(locked
            ? QStringLiteral("Снимите флажок, чтобы разблокировать часть и вернуть возможность редактирования.")
            : QStringLiteral("Заблокированная часть защищена от трансформаций, операций с сеткой, "
                             "смены родителя и удаления."));

        withBlocked(p_.markerCheck, [&] { p_.markerCheck->setChecked(hasPiece && active->marker); });
        p_.markerCheck->setEnabled(false);

        if (active) {
            p_.childrenLabel->setText(
                QStringLiteral("Дочерних частей: %1").arg(static_cast<qulonglong>(active->children.size())));
        } else {
            p_.childrenLabel->setText(QStringLiteral("Дочерних частей: —"));
        }

        const bool canEditTree = editable && active && !active->isRoot();
        p_.duplicateButton->setEnabled(canEditTree);
        p_.deleteButton->setEnabled(canEditTree);
        p_.addChildButton->setEnabled(editable);
        p_.addMarkerButton->setEnabled(editable);
    }

    void refreshMaterialSection(const Model& model, const Piece* active) {
        const int materialCount = static_cast<int>(model.materials.size());
        if (materialCount == 0) {
            selectedMaterial_ = -1;
        } else if (selectedMaterial_ < 0 || selectedMaterial_ >= materialCount) {
            selectedMaterial_ = 0;
            if (active && active->material >= 0 && active->material < materialCount) {
                selectedMaterial_ = active->material;
            }
        }

        mat_.multiWarning->setVisible(materialCount > 1);

        {
            const QSignalBlocker blocker(mat_.list);
            mat_.list->clear();
            for (int i = 0; i < materialCount; ++i) {
                const Material& material = model.materials[static_cast<size_t>(i)];
                QString text = qs(material.name);
                text += material.colorTexture.empty() ? QStringLiteral(" — без текстуры")
                                                      : QStringLiteral(" — ") + qs(material.colorTexture);
                if (!material.otherTexture.empty()) text += QStringLiteral(" + ") + qs(material.otherTexture);
                auto* item = new QListWidgetItem(text, mat_.list);
                item->setToolTip(text);
            }
            if (selectedMaterial_ >= 0 && selectedMaterial_ < materialCount) {
                mat_.list->setCurrentRow(selectedMaterial_);
            }
        }
        const int rows = std::clamp(materialCount, 1, 5);
        mat_.list->setFixedHeight(rows * (mat_.list->fontMetrics().height() + 6) + 10);

        loadMaterialEditors();
    }

    void refreshAnimationSection(const Model& model) {
        {
            const QSignalBlocker blocker(a_.list);
            a_.list->clear();
            if (model.animations.empty()) {
                auto* item = new QListWidgetItem(QStringLiteral("Анимаций нет"), a_.list);
                item->setFlags(Qt::NoItemFlags);
                item->setForeground(a_.list->palette().brush(QPalette::Disabled, QPalette::Text));
            } else {
                for (const Animation& animation : model.animations) {
                    size_t keyCount = 0;
                    for (const AnimationTrack& track : animation.tracks) keyCount += track.keyframes.size();
                    const QString text =
                        QStringLiteral("%1 — %2 с, %3, треков: %4, ключей: %5")
                            .arg(qs(animation.name))
                            .arg(QString::number(animation.duration, 'f', 2))
                            .arg(animation.loop ? QStringLiteral("цикл") : QStringLiteral("без цикла"))
                            .arg(static_cast<qulonglong>(animation.tracks.size()))
                            .arg(static_cast<qulonglong>(keyCount));
                    auto* item = new QListWidgetItem(text, a_.list);
                    item->setFlags(Qt::ItemIsEnabled);
                    item->setToolTip(text);
                }
            }
        }
        const int rows = std::clamp(static_cast<int>(model.animations.size()), 1, 6);
        a_.list->setFixedHeight(rows * (a_.list->fontMetrics().height() + 6) + 10);
    }

    void refreshExportSection(const Model& model) {
        const ExportSettings& settings = model.exportSettings;
        withBlocked(e_.unitNameEdit, [&] { e_.unitNameEdit->setText(qs(settings.unitName)); });
        withBlocked(e_.sideEdit, [&] { e_.sideEdit->setText(qs(settings.side)); });
        withBlocked(e_.objectNameEdit, [&] { e_.objectNameEdit->setText(qs(settings.objectName)); });
        withBlocked(e_.scriptNameEdit, [&] { e_.scriptNameEdit->setText(qs(settings.scriptName)); });
        withBlocked(e_.outputDirectoryEdit, [&] { e_.outputDirectoryEdit->setText(qs(settings.outputDirectory)); });

        withBlocked(e_.exportTexturesCheck, [&] { e_.exportTexturesCheck->setChecked(settings.exportTextures); });
        withBlocked(e_.exportCollisionLuaCheck, [&] {
            e_.exportCollisionLuaCheck->setChecked(settings.exportCollisionLua);
        });
        withBlocked(e_.exportAnimationLuaCheck, [&] {
            e_.exportAnimationLuaCheck->setChecked(settings.exportAnimationLua);
        });
        withBlocked(e_.useExistingScriptsCheck, [&] {
            e_.useExistingScriptsCheck->setChecked(settings.useExistingScripts);
        });

        const QString unit = settings.unitName.empty() ? QStringLiteral("unit") : qs(settings.unitName);
        e_.objectNameEdit->setPlaceholderText(QStringLiteral("objects3d/%1.s3o").arg(unit));
        e_.scriptNameEdit->setPlaceholderText(QStringLiteral("scripts/%1.lua").arg(unit));
    }
};

InspectorPanel::InspectorPanel(EditorContext* context, QWidget* parent)
    : QWidget(parent), impl_(std::make_unique<Impl>(this, context)) {}

InspectorPanel::~InspectorPanel() = default;

void InspectorPanel::refresh() {
    if (impl_) impl_->refresh();
}

} // namespace rme::ui
