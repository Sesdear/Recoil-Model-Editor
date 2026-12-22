#include "app/CollisionPanel.h"

#include "collision/CollisionVolumes.h"
#include "core/Geometry.h"
#include "renderer/ViewportWidget.h"

#include <QAbstractSpinBox>
#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QSignalBlocker>
#include <QVBoxLayout>
#include <QWidget>

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <vector>

namespace rme::ui {

namespace {

using renderer::CollisionEditTarget;

constexpr double kMinScale = 0.01;
constexpr double kMaxScale = 100000.0;
constexpr double kMaxOffset = 100000.0;
constexpr double kMaxS3OExtent = 1000000.0;

enum class VolumeRole { Unit, Selection, Piece };

int comboIndexForVolume(const CollisionVolume& volume) {
    switch (volume.type) {
        case CollisionType::Disabled: return 0;
        case CollisionType::Box: return 1;
        case CollisionType::Sphere: return 2;
        case CollisionType::Ellipsoid: return 3;
        case CollisionType::Cylinder:
            switch (volume.axis) {
                case Axis::X: return 4;
                case Axis::Y: return 5;
                case Axis::Z: return 6;
            }
            return 5;
    }
    return 0;
}

CollisionType comboTypeForIndex(int index) {
    switch (index) {
        case 0: return CollisionType::Disabled;
        case 1: return CollisionType::Box;
        case 2: return CollisionType::Sphere;
        case 3: return CollisionType::Ellipsoid;
        case 4:
        case 5:
        case 6: return CollisionType::Cylinder;
        default: return CollisionType::Disabled;
    }
}

Axis comboAxisForIndex(int index) {
    switch (index) {
        case 4: return Axis::X;
        case 6: return Axis::Z;
        case 5:
        default: return Axis::Y;
    }
}

QString formatVec(const Vec3& value, int decimals = 3) {
    return QStringLiteral("(%1, %2, %3)")
        .arg(static_cast<double>(value.x), 0, 'f', decimals)
        .arg(static_cast<double>(value.y), 0, 'f', decimals)
        .arg(static_cast<double>(value.z), 0, 'f', decimals);
}

void setVecComponent(Vec3& value, int index, float component) {
    switch (index) {
        case 0: value.x = component; break;
        case 1: value.y = component; break;
        case 2: value.z = component; break;
        default: break;
    }
}

QString typeCommitLabel(VolumeRole role) {
    switch (role) {
        case VolumeRole::Unit: return QStringLiteral("Тип коллизии юнита");
        case VolumeRole::Selection: return QStringLiteral("Тип Selection Volume");
        case VolumeRole::Piece: return QStringLiteral("Тип коллизии части");
    }
    return QStringLiteral("Тип коллизии");
}

QString scaleCommitLabel(VolumeRole role) {
    switch (role) {
        case VolumeRole::Unit: return QStringLiteral("Размер коллизии юнита");
        case VolumeRole::Selection: return QStringLiteral("Размер Selection Volume");
        case VolumeRole::Piece: return QStringLiteral("Размер коллизии части");
    }
    return QStringLiteral("Размер коллизии");
}

QString offsetCommitLabel(VolumeRole role) {
    switch (role) {
        case VolumeRole::Unit: return QStringLiteral("Смещение коллизии юнита");
        case VolumeRole::Selection: return QStringLiteral("Смещение Selection Volume");
        case VolumeRole::Piece: return QStringLiteral("Смещение коллизии части");
    }
    return QStringLiteral("Смещение коллизии");
}

void configureSpin(QDoubleSpinBox* spin, double minimum, double maximum, const QString& tooltip) {
    spin->setDecimals(3);
    spin->setRange(minimum, maximum);
    spin->setSingleStep(0.1);
    spin->setKeyboardTracking(false);
    spin->setCorrectionMode(QAbstractSpinBox::CorrectToNearestValue);
    // Allow the seven-column collision grids to shrink inside a narrow dock:
    // the spin boxes stay usable at 64 px and expand when space is available.
    spin->setMinimumWidth(64);
    spin->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    spin->setToolTip(tooltip);
}

QDoubleSpinBox* makeScaleSpin(QWidget* parent, const QString& axis) {
    auto* spin = new QDoubleSpinBox(parent);
    configureSpin(spin, kMinScale, kMaxScale,
                  QStringLiteral("Масштаб %1: полный размер объёма (extents), а не полуразмер. "
                                 "Recoil обрезает масштабы ниже 1 для unit-объёмов. Минимум 0.01.")
                      .arg(axis));
    return spin;
}

QDoubleSpinBox* makeOffsetSpin(QWidget* parent, const QString& axis) {
    auto* spin = new QDoubleSpinBox(parent);
    configureSpin(spin, -kMaxOffset, kMaxOffset,
                  QStringLiteral("Смещение %1 центра объёма в локальных координатах.").arg(axis));
    return spin;
}

QWidget* makeVecField(QWidget* parent, std::array<QDoubleSpinBox*, 3>& spins,
                      double minimum, double maximum, const QString& tooltipBase) {
    auto* field = new QWidget(parent);
    auto* row = new QHBoxLayout(field);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(3);
    static const char* const axisNames[3] = {"X", "Y", "Z"};
    for (int i = 0; i < 3; ++i) {
        const QString axis = QString::fromLatin1(axisNames[i]);
        auto* label = new QLabel(axis, field);
        row->addWidget(label);
        auto* spin = new QDoubleSpinBox(field);
        configureSpin(spin, minimum, maximum, QStringLiteral("%1 — ось %2.").arg(tooltipBase, axis));
        spins[i] = spin;
        row->addWidget(spin, 1);
    }
    return field;
}

} // namespace

struct CollisionPanel::Impl {
    struct VolumeWidgets {
        QComboBox* type = nullptr;
        std::array<QDoubleSpinBox*, 3> scale{};
        std::array<QDoubleSpinBox*, 3> offset{};
    };

    CollisionPanel* panel = nullptr;
    EditorContext* context = nullptr;
    bool refreshing = false;

    VolumeWidgets unit;
    QCheckBox* usePieceCollisions = nullptr;
    QCheckBox* usePieceSelections = nullptr;
    QPushButton* unitAutoBtn = nullptr;
    QPushButton* unitResetBtn = nullptr;
    QPushButton* unitCopySelectionBtn = nullptr;
    QPushButton* unitGizmoBtn = nullptr;

    VolumeWidgets selection;
    QPushButton* selectionAutoBtn = nullptr;
    QPushButton* selectionCopyUnitBtn = nullptr;
    QPushButton* selectionGizmoBtn = nullptr;

    QLabel* pieceStatusLabel = nullptr;
    VolumeWidgets piece;
    QPushButton* pieceAutoBtn = nullptr;
    QPushButton* pieceCopyUnitBtn = nullptr;
    QPushButton* pieceCopySelectedBtn = nullptr;
    QPushButton* pieceResetBtn = nullptr;
    QPushButton* pieceGizmoBtn = nullptr;

    QPushButton* allAutoBtn = nullptr;
    QPushButton* allDisableBtn = nullptr;
    QPushButton* fullAutoBtn = nullptr;

    QDoubleSpinBox* s3oRadius = nullptr;
    QDoubleSpinBox* s3oHeight = nullptr;
    std::array<QDoubleSpinBox*, 3> s3oMid{};
    QCheckBox* s3oAutoFit = nullptr;
    QPushButton* s3oAutoBtn = nullptr;
    QLabel* s3oAutoLabel = nullptr;
    QLabel* s3oStoredLabel = nullptr;

    QLabel* geomMinLabel = nullptr;
    QLabel* geomMaxLabel = nullptr;
    QLabel* geomSizeLabel = nullptr;
    QCheckBox* manualBoundsCheck = nullptr;
    std::array<QDoubleSpinBox*, 3> boundsMin{};
    std::array<QDoubleSpinBox*, 3> boundsMax{};
    QPushButton* boundsFromGeometryBtn = nullptr;

    Impl(CollisionPanel* panelWidget, EditorContext* ctx) : panel(panelWidget), context(ctx) {
        buildUi();
        connectSignals();
    }

    void buildVolumeGrid(QGridLayout* grid, VolumeWidgets& widgets, QWidget* parent) {
        grid->setContentsMargins(0, 0, 0, 0);
        grid->setHorizontalSpacing(4);
        grid->setVerticalSpacing(4);

        widgets.type = new QComboBox(parent);
        widgets.type->addItem(QStringLiteral("Disabled"));
        widgets.type->addItem(QStringLiteral("Box"));
        widgets.type->addItem(QStringLiteral("Sphere"));
        widgets.type->addItem(QStringLiteral("Ellipsoid"));
        widgets.type->addItem(QStringLiteral("Cylinder X"));
        widgets.type->addItem(QStringLiteral("Cylinder Y"));
        widgets.type->addItem(QStringLiteral("Cylinder Z"));
        widgets.type->setToolTip(QStringLiteral("Тип объёма коллизии Recoil. Disabled отключает объём, сохраняя масштабы и смещения."));

        grid->addWidget(new QLabel(QStringLiteral("Тип:"), parent), 0, 0);
        grid->addWidget(widgets.type, 0, 1, 1, 6);
        grid->addWidget(new QLabel(QStringLiteral("Масштабы:"), parent), 1, 0);
        grid->addWidget(new QLabel(QStringLiteral("Смещения:"), parent), 2, 0);

        static const char* const axisNames[3] = {"X", "Y", "Z"};
        for (int i = 0; i < 3; ++i) {
            const QString axis = QString::fromLatin1(axisNames[i]);
            auto* scaleAxis = new QLabel(axis, parent);
            scaleAxis->setAlignment(Qt::AlignCenter);
            grid->addWidget(scaleAxis, 1, 1 + i * 2);
            widgets.scale[i] = makeScaleSpin(parent, axis);
            grid->addWidget(widgets.scale[i], 1, 2 + i * 2);

            auto* offsetAxis = new QLabel(axis, parent);
            offsetAxis->setAlignment(Qt::AlignCenter);
            grid->addWidget(offsetAxis, 2, 1 + i * 2);
            widgets.offset[i] = makeOffsetSpin(parent, axis);
            grid->addWidget(widgets.offset[i], 2, 2 + i * 2);
        }

        grid->setColumnStretch(2, 1);
        grid->setColumnStretch(4, 1);
        grid->setColumnStretch(6, 1);
    }

    void buildUi() {
        auto* root = new QVBoxLayout(panel);
        root->setContentsMargins(4, 4, 4, 4);
        root->setSpacing(6);

        // A. Unit collision.
        auto* unitGroup = new QGroupBox(QStringLiteral("Общая коллизия юнита"), panel);
        auto* unitLayout = new QVBoxLayout(unitGroup);
        unitLayout->setContentsMargins(8, 6, 8, 6);
        unitLayout->setSpacing(4);

        auto* unitGrid = new QGridLayout();
        buildVolumeGrid(unitGrid, unit, unitGroup);
        unitLayout->addLayout(unitGrid);

        usePieceCollisions = new QCheckBox(QStringLiteral("Коллизии частей (usePieceCollisionVolumes)"), unitGroup);
        usePieceCollisions->setToolTip(QStringLiteral("Флаг UnitDef usePieceCollisionVolumes (Recoil): использовать коллизии частей вместо общей коллизии юнита."));
        unitLayout->addWidget(usePieceCollisions);

        usePieceSelections = new QCheckBox(QStringLiteral("Selection частей (usePieceSelectionVolumes)"), unitGroup);
        usePieceSelections->setToolTip(QStringLiteral("Флаг UnitDef usePieceSelectionVolumes (Recoil): использовать selection-коллизии частей. Редактор не экспортирует per-piece selection volumes."));
        unitLayout->addWidget(usePieceSelections);

        auto* unitButtons = new QGridLayout();
        unitButtons->setContentsMargins(0, 0, 0, 0);
        unitButtons->setHorizontalSpacing(4);
        unitButtons->setVerticalSpacing(4);

        unitAutoBtn = new QPushButton(QStringLiteral("Авто по Bounds"), unitGroup);
        unitAutoBtn->setToolTip(QStringLiteral("Построить общую коллизию по эффективным границам юнита (Bounding Box с учётом ручного override)."));
        unitResetBtn = new QPushButton(QStringLiteral("Сбросить"), unitGroup);
        unitResetBtn->setToolTip(QStringLiteral("Отключить общую коллизию (Disabled) и вернуть масштабы 1,1,1 и смещения 0,0,0."));
        unitCopySelectionBtn = new QPushButton(QStringLiteral("Копировать в Selection"), unitGroup);
        unitCopySelectionBtn->setToolTip(QStringLiteral("Скопировать общую коллизию (включая Disabled) в Selection Volume."));
        unitGizmoBtn = new QPushButton(QStringLiteral("Gizmo"), unitGroup);
        unitGizmoBtn->setCheckable(true);
        unitGizmoBtn->setToolTip(QStringLiteral("Редактировать общую коллизию гизмо вьюпорта (Move/Scale)."));

        unitButtons->addWidget(unitAutoBtn, 0, 0);
        unitButtons->addWidget(unitResetBtn, 0, 1);
        unitButtons->addWidget(unitCopySelectionBtn, 1, 0);
        unitButtons->addWidget(unitGizmoBtn, 1, 1);
        unitLayout->addLayout(unitButtons);
        root->addWidget(unitGroup);

        // B. Selection volume.
        auto* selectionGroup = new QGroupBox(QStringLiteral("Selection Volume"), panel);
        auto* selectionLayout = new QVBoxLayout(selectionGroup);
        selectionLayout->setContentsMargins(8, 6, 8, 6);
        selectionLayout->setSpacing(4);

        auto* selectionGrid = new QGridLayout();
        buildVolumeGrid(selectionGrid, selection, selectionGroup);
        selectionLayout->addLayout(selectionGrid);

        auto* selectionButtons = new QGridLayout();
        selectionButtons->setContentsMargins(0, 0, 0, 0);
        selectionButtons->setHorizontalSpacing(4);
        selectionButtons->setVerticalSpacing(4);

        selectionAutoBtn = new QPushButton(QStringLiteral("Авто по Bounds"), selectionGroup);
        selectionAutoBtn->setToolTip(QStringLiteral("Построить Selection Volume по эффективным границам юнита (Bounding Box с учётом ручного override)."));
        selectionCopyUnitBtn = new QPushButton(QStringLiteral("Копировать в Unit"), selectionGroup);
        selectionCopyUnitBtn->setToolTip(QStringLiteral("Скопировать Selection Volume (включая Disabled) в общую коллизию юнита."));
        selectionGizmoBtn = new QPushButton(QStringLiteral("Gizmo"), selectionGroup);
        selectionGizmoBtn->setCheckable(true);
        selectionGizmoBtn->setToolTip(QStringLiteral("Редактировать Selection Volume гизмо вьюпорта (Move/Scale)."));

        selectionButtons->addWidget(selectionAutoBtn, 0, 0);
        selectionButtons->addWidget(selectionGizmoBtn, 0, 1);
        selectionButtons->addWidget(selectionCopyUnitBtn, 1, 0, 1, 2);
        selectionLayout->addLayout(selectionButtons);
        root->addWidget(selectionGroup);

        // C. Active piece collision.
        auto* pieceGroup = new QGroupBox(QStringLiteral("Коллизия части"), panel);
        auto* pieceLayout = new QVBoxLayout(pieceGroup);
        pieceLayout->setContentsMargins(8, 6, 8, 6);
        pieceLayout->setSpacing(4);

        pieceStatusLabel = new QLabel(QStringLiteral("Выберите часть"), pieceGroup);
        pieceStatusLabel->setWordWrap(true);
        pieceStatusLabel->setVisible(false);
        pieceLayout->addWidget(pieceStatusLabel);

        auto* pieceGrid = new QGridLayout();
        buildVolumeGrid(pieceGrid, piece, pieceGroup);
        pieceLayout->addLayout(pieceGrid);

        auto* pieceButtons = new QGridLayout();
        pieceButtons->setContentsMargins(0, 0, 0, 0);
        pieceButtons->setHorizontalSpacing(4);
        pieceButtons->setVerticalSpacing(4);

        pieceAutoBtn = new QPushButton(QStringLiteral("Авто по детали"), pieceGroup);
        pieceAutoBtn->setToolTip(QStringLiteral("Построить коллизию активной части по границам её меша (тип сохраняется, если включён)."));
        pieceCopyUnitBtn = new QPushButton(QStringLiteral("Копировать общую"), pieceGroup);
        pieceCopyUnitBtn->setToolTip(QStringLiteral("Скопировать общую коллизию юнита в активную часть."));
        pieceCopySelectedBtn = new QPushButton(QStringLiteral("Копировать в выбранные"), pieceGroup);
        pieceCopySelectedBtn->setToolTip(QStringLiteral("Скопировать коллизию активной части в другие выбранные незаблокированные части."));
        pieceResetBtn = new QPushButton(QStringLiteral("Сбросить"), pieceGroup);
        pieceResetBtn->setToolTip(QStringLiteral("Отключить коллизию активной части (Disabled) и вернуть масштабы 1,1,1 и смещения 0,0,0."));
        pieceGizmoBtn = new QPushButton(QStringLiteral("Gizmo"), pieceGroup);
        pieceGizmoBtn->setCheckable(true);
        pieceGizmoBtn->setToolTip(QStringLiteral("Редактировать коллизию активной части гизмо вьюпорта (Move/Scale)."));

        pieceButtons->addWidget(pieceAutoBtn, 0, 0);
        pieceButtons->addWidget(pieceGizmoBtn, 0, 1);
        pieceButtons->addWidget(pieceCopyUnitBtn, 1, 0);
        pieceButtons->addWidget(pieceCopySelectedBtn, 1, 1);
        pieceButtons->addWidget(pieceResetBtn, 2, 0, 1, 2);
        pieceLayout->addLayout(pieceButtons);
        root->addWidget(pieceGroup);

        // D. All pieces quick actions.
        auto* allGroup = new QGroupBox(QStringLiteral("Все части"), panel);
        auto* allLayout = new QVBoxLayout(allGroup);
        allLayout->setContentsMargins(8, 6, 8, 6);
        allLayout->setSpacing(4);

        auto* allButtons = new QGridLayout();
        allButtons->setContentsMargins(0, 0, 0, 0);
        allButtons->setHorizontalSpacing(4);
        allButtons->setVerticalSpacing(4);

        allAutoBtn = new QPushButton(QStringLiteral("Авто-коллизии частей"), allGroup);
        allAutoBtn->setToolTip(QStringLiteral("Пересчитать Box-коллизии всех незаблокированных частей с геометрией. Общая коллизия и Selection Volume не изменяются."));
        allDisableBtn = new QPushButton(QStringLiteral("Отключить коллизии"), allGroup);
        allDisableBtn->setToolTip(QStringLiteral("Отключить коллизии всех незаблокированных частей (тип Disabled)."));
        fullAutoBtn = new QPushButton(QStringLiteral("Полный авто-расчёт"), allGroup);
        fullAutoBtn->setToolTip(QStringLiteral("Пересчитать Box-коллизии всех частей, а также общую коллизию и Selection Volume. Внимание: перезаписывает unit/selection!"));

        allButtons->addWidget(allAutoBtn, 0, 0);
        allButtons->addWidget(allDisableBtn, 0, 1);
        allButtons->addWidget(fullAutoBtn, 1, 0, 1, 2);
        allLayout->addLayout(allButtons);
        root->addWidget(allGroup);

        // E. Bounding volumes and S3O parameters.
        auto* boundsGroup = new QGroupBox(QStringLiteral("Bounding Volumes / S3O"), panel);
        auto* boundsLayout = new QVBoxLayout(boundsGroup);
        boundsLayout->setContentsMargins(8, 6, 8, 6);
        boundsLayout->setSpacing(4);

        auto* s3oHeading = new QLabel(QStringLiteral("<b>Параметры S3O</b>"), boundsGroup);
        boundsLayout->addWidget(s3oHeading);

        auto* s3oForm = new QFormLayout();
        s3oForm->setContentsMargins(0, 0, 0, 0);
        s3oForm->setHorizontalSpacing(6);
        s3oForm->setVerticalSpacing(4);

        s3oRadius = new QDoubleSpinBox(boundsGroup);
        configureSpin(s3oRadius, 0.0, kMaxS3OExtent,
                      QStringLiteral("Radius заголовка S3O (0..1e6). Ручное изменение отключает autoFit."));
        s3oHeight = new QDoubleSpinBox(boundsGroup);
        configureSpin(s3oHeight, 0.0, kMaxS3OExtent,
                      QStringLiteral("Height заголовка S3O (0..1e6). Ручное изменение отключает autoFit."));
        s3oForm->addRow(QStringLiteral("Радиус (Radius):"), s3oRadius);
        s3oForm->addRow(QStringLiteral("Высота (Height):"), s3oHeight);
        QWidget* midField = makeVecField(boundsGroup, s3oMid, -kMaxS3OExtent, kMaxS3OExtent,
                                         QStringLiteral("Центр S3O (Mid)"));
        s3oForm->addRow(QStringLiteral("Центр (Mid):"), midField);
        boundsLayout->addLayout(s3oForm);

        s3oAutoFit = new QCheckBox(QStringLiteral("Авто-расчёт (autoFit)"), boundsGroup);
        s3oAutoFit->setToolTip(QStringLiteral("Автоматически пересчитывать Radius/Height/Mid по геометрии (флаг autoFit). Ручное изменение полей S3O отключает autoFit."));
        boundsLayout->addWidget(s3oAutoFit);

        s3oAutoBtn = new QPushButton(QStringLiteral("Авто-расчёт S3O"), boundsGroup);
        s3oAutoBtn->setToolTip(QStringLiteral("Пересчитать Radius, Height и Mid по геометрии и включить autoFit."));
        boundsLayout->addWidget(s3oAutoBtn);

        s3oAutoLabel = new QLabel(boundsGroup);
        s3oAutoLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
        s3oAutoLabel->setWordWrap(true);
        boundsLayout->addWidget(s3oAutoLabel);

        s3oStoredLabel = new QLabel(boundsGroup);
        s3oStoredLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
        s3oStoredLabel->setWordWrap(true);
        boundsLayout->addWidget(s3oStoredLabel);

        auto* boundsHeading = new QLabel(QStringLiteral("<b>Bounding Box</b>"), boundsGroup);
        boundsLayout->addWidget(boundsHeading);

        geomMinLabel = new QLabel(boundsGroup);
        geomMinLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
        geomMinLabel->setWordWrap(true);
        boundsLayout->addWidget(geomMinLabel);

        geomMaxLabel = new QLabel(boundsGroup);
        geomMaxLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
        geomMaxLabel->setWordWrap(true);
        boundsLayout->addWidget(geomMaxLabel);

        geomSizeLabel = new QLabel(boundsGroup);
        geomSizeLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
        geomSizeLabel->setWordWrap(true);
        boundsLayout->addWidget(geomSizeLabel);

        manualBoundsCheck = new QCheckBox(QStringLiteral("Ручной Bounding Box (только проект)"), boundsGroup);
        const QString boundsTooltip = QStringLiteral(
            "S3O не хранит bounding box: ручные границы сохраняются в .rmodel и используются как ориентир для авто-коллизий. "
            "Экспортируемый S3O хранит только Radius/Height/Mid.");
        manualBoundsCheck->setToolTip(boundsTooltip);
        boundsLayout->addWidget(manualBoundsCheck);

        auto* boundsGrid = new QGridLayout();
        boundsGrid->setContentsMargins(0, 0, 0, 0);
        boundsGrid->setHorizontalSpacing(4);
        boundsGrid->setVerticalSpacing(4);
        boundsGrid->addWidget(new QLabel(QStringLiteral("Min:"), boundsGroup), 0, 0);
        boundsGrid->addWidget(new QLabel(QStringLiteral("Max:"), boundsGroup), 1, 0);

        static const char* const axisNames[3] = {"X", "Y", "Z"};
        for (int i = 0; i < 3; ++i) {
            const QString axis = QString::fromLatin1(axisNames[i]);

            auto* minAxis = new QLabel(axis, boundsGroup);
            minAxis->setAlignment(Qt::AlignCenter);
            boundsGrid->addWidget(minAxis, 0, 1 + i * 2);
            boundsMin[i] = new QDoubleSpinBox(boundsGroup);
            configureSpin(boundsMin[i], -kMaxS3OExtent, kMaxS3OExtent, boundsTooltip);
            boundsGrid->addWidget(boundsMin[i], 0, 2 + i * 2);

            auto* maxAxis = new QLabel(axis, boundsGroup);
            maxAxis->setAlignment(Qt::AlignCenter);
            boundsGrid->addWidget(maxAxis, 1, 1 + i * 2);
            boundsMax[i] = new QDoubleSpinBox(boundsGroup);
            configureSpin(boundsMax[i], -kMaxS3OExtent, kMaxS3OExtent, boundsTooltip);
            boundsGrid->addWidget(boundsMax[i], 1, 2 + i * 2);
        }
        boundsGrid->setColumnStretch(2, 1);
        boundsGrid->setColumnStretch(4, 1);
        boundsGrid->setColumnStretch(6, 1);
        boundsLayout->addLayout(boundsGrid);

        boundsFromGeometryBtn = new QPushButton(QStringLiteral("Взять из геометрии"), boundsGroup);
        boundsFromGeometryBtn->setToolTip(QStringLiteral("Заполнить ручной Bounding Box текущими геометрическими границами модели (включая скрытые части)."));
        boundsLayout->addWidget(boundsFromGeometryBtn);

        auto* boundsInfoLabel = new QLabel(QStringLiteral(
            "S3O не хранит Bounding Box: ручные границы сохраняются только в проекте .rmodel и используются для авто-коллизий."),
            boundsGroup);
        boundsInfoLabel->setWordWrap(true);
        boundsInfoLabel->setToolTip(boundsTooltip);
        boundsLayout->addWidget(boundsInfoLabel);

        root->addWidget(boundsGroup);
        root->addStretch(1);
    }

    void connectVolume(VolumeWidgets& widgets, VolumeRole role) {
        QObject::connect(widgets.type, qOverload<int>(&QComboBox::currentIndexChanged), panel,
                         [this, role](int index) {
                             if (refreshing) return;
                             handleTypeChanged(role, index);
                         });
        for (int i = 0; i < 3; ++i) {
            QObject::connect(widgets.scale[i], qOverload<double>(&QDoubleSpinBox::valueChanged), panel,
                             [this, role, i](double value) {
                                 if (refreshing) return;
                                 handleComponentChanged(role, true, i, static_cast<float>(value));
                             });
            QObject::connect(widgets.offset[i], qOverload<double>(&QDoubleSpinBox::valueChanged), panel,
                             [this, role, i](double value) {
                                 if (refreshing) return;
                                 handleComponentChanged(role, false, i, static_cast<float>(value));
                             });
        }
    }

    void connectSignals() {
        connectVolume(unit, VolumeRole::Unit);
        connectVolume(selection, VolumeRole::Selection);
        connectVolume(piece, VolumeRole::Piece);

        QObject::connect(unitAutoBtn, &QPushButton::clicked, panel, [this] { onUnitAuto(); });
        QObject::connect(unitResetBtn, &QPushButton::clicked, panel, [this] { onUnitReset(); });
        QObject::connect(unitCopySelectionBtn, &QPushButton::clicked, panel, [this] { onUnitCopyToSelection(); });
        QObject::connect(unitGizmoBtn, &QPushButton::toggled, panel, [this](bool checked) {
            handleGizmoToggled(CollisionEditTarget::UnitCollision, checked);
        });

        QObject::connect(usePieceCollisions, &QCheckBox::toggled, panel, [this](bool checked) {
            handleUnitFlagToggled(false, checked);
        });
        QObject::connect(usePieceSelections, &QCheckBox::toggled, panel, [this](bool checked) {
            handleUnitFlagToggled(true, checked);
        });

        QObject::connect(selectionAutoBtn, &QPushButton::clicked, panel, [this] { onSelectionAuto(); });
        QObject::connect(selectionCopyUnitBtn, &QPushButton::clicked, panel, [this] { onSelectionCopyToUnit(); });
        QObject::connect(selectionGizmoBtn, &QPushButton::toggled, panel, [this](bool checked) {
            handleGizmoToggled(CollisionEditTarget::SelectionVolume, checked);
        });

        QObject::connect(pieceAutoBtn, &QPushButton::clicked, panel, [this] { onPieceAuto(); });
        QObject::connect(pieceCopyUnitBtn, &QPushButton::clicked, panel, [this] { onPieceCopyUnit(); });
        QObject::connect(pieceCopySelectedBtn, &QPushButton::clicked, panel, [this] { onPieceCopySelected(); });
        QObject::connect(pieceResetBtn, &QPushButton::clicked, panel, [this] { onPieceReset(); });
        QObject::connect(pieceGizmoBtn, &QPushButton::toggled, panel, [this](bool checked) {
            handleGizmoToggled(CollisionEditTarget::PieceCollision, checked);
        });

        QObject::connect(allAutoBtn, &QPushButton::clicked, panel, [this] { onAllAuto(); });
        QObject::connect(allDisableBtn, &QPushButton::clicked, panel, [this] { onAllDisable(); });
        QObject::connect(fullAutoBtn, &QPushButton::clicked, panel, [this] { onFullAuto(); });

        QObject::connect(s3oRadius, qOverload<double>(&QDoubleSpinBox::valueChanged), panel,
                         [this](double value) {
                             if (refreshing) return;
                             handleS3OFieldEdited(0, static_cast<float>(value));
                         });
        QObject::connect(s3oHeight, qOverload<double>(&QDoubleSpinBox::valueChanged), panel,
                         [this](double value) {
                             if (refreshing) return;
                             handleS3OFieldEdited(1, static_cast<float>(value));
                         });
        for (int i = 0; i < 3; ++i) {
            QObject::connect(s3oMid[i], qOverload<double>(&QDoubleSpinBox::valueChanged), panel,
                             [this, i](double value) {
                                 if (refreshing) return;
                                 handleS3OFieldEdited(2 + i, static_cast<float>(value));
                             });
        }
        QObject::connect(s3oAutoFit, &QCheckBox::toggled, panel, [this](bool checked) {
            handleS3OAutoFitToggled(checked);
        });
        QObject::connect(s3oAutoBtn, &QPushButton::clicked, panel, [this] { onS3OAuto(); });

        QObject::connect(manualBoundsCheck, &QCheckBox::toggled, panel, [this](bool checked) {
            handleManualBoundsToggled(checked);
        });
        for (int i = 0; i < 3; ++i) {
            QObject::connect(boundsMin[i], qOverload<double>(&QDoubleSpinBox::valueChanged), panel,
                             [this](double) {
                                 if (refreshing) return;
                                 handleBoundsEdited();
                             });
            QObject::connect(boundsMax[i], qOverload<double>(&QDoubleSpinBox::valueChanged), panel,
                             [this](double) {
                                 if (refreshing) return;
                                 handleBoundsEdited();
                             });
        }
        QObject::connect(boundsFromGeometryBtn, &QPushButton::clicked, panel, [this] { onBoundsFromGeometry(); });
    }

    template <typename Fn>
    void editVolume(VolumeRole role, const QString& label, Fn&& fn) {
        if (!context) return;
        const PieceId pieceId = context->activePiece();
        bool locked = false;
        bool missing = false;
        const bool ok = context->commit(label, [&](Model& m) {
            CollisionVolume* volume = nullptr;
            if (role == VolumeRole::Unit) {
                volume = &m.unitCollision;
            } else if (role == VolumeRole::Selection) {
                volume = &m.selectionCollision;
            } else {
                Piece* target = m.findPiece(pieceId);
                if (!target) {
                    missing = true;
                    return false;
                }
                if (target->locked) {
                    locked = true;
                    return false;
                }
                volume = &target->collision;
            }
            return fn(m, *volume);
        });
        if (!ok) {
            if (role == VolumeRole::Piece && context) {
                if (locked) context->setStatusMessage(QStringLiteral("Часть заблокирована."), 4000);
                else if (missing) context->setStatusMessage(QStringLiteral("Часть не найдена."), 4000);
            }
            refresh();
        }
    }

    bool commitModel(const QString& label, const std::function<bool(Model&)>& fn) {
        if (!context) return false;
        const bool ok = context->commit(label, fn);
        if (!ok) refresh();
        return ok;
    }

    void handleTypeChanged(VolumeRole role, int index) {
        const CollisionType newType = comboTypeForIndex(index);
        const Axis newAxis = comboAxisForIndex(index);
        editVolume(role, typeCommitLabel(role), [&](Model&, CollisionVolume& volume) {
            if (newType == CollisionType::Disabled) {
                volume.type = CollisionType::Disabled;
                return true;
            }
            if (volume.type == CollisionType::Disabled) {
                if (!isFinite(volume.scales) || volume.scales.x <= 0.0f || volume.scales.y <= 0.0f ||
                    volume.scales.z <= 0.0f) {
                    volume.scales = Vec3(1.0f, 1.0f, 1.0f);
                }
                if (!isFinite(volume.offsets)) volume.offsets = Vec3(0.0f, 0.0f, 0.0f);
            }
            volume.type = newType;
            if (newType == CollisionType::Cylinder) volume.axis = newAxis;
            if (!sanitizeCollisionVolume(volume)) return false;
            return true;
        });
    }

    void handleComponentChanged(VolumeRole role, bool isScale, int axis, float value) {
        editVolume(role, isScale ? scaleCommitLabel(role) : offsetCommitLabel(role),
                   [&](Model&, CollisionVolume& volume) {
                       if (!volume.enabled()) return false;
                       if (isScale) {
                           setVecComponent(volume.scales, axis, value);
                           if (!sanitizeCollisionVolume(volume)) return false;
                       } else {
                           setVecComponent(volume.offsets, axis, value);
                       }
                       return true;
                   });
    }

    void onUnitAuto() {
        editVolume(VolumeRole::Unit, QStringLiteral("Авто-коллизия юнита по Bounds"),
                   [](Model& m, CollisionVolume& volume) {
                       const CollisionVolume old = volume;
                       const CollisionType type = old.enabled() ? old.type : CollisionType::Box;
                       CollisionVolume result = autoUnitCollision(m, type);
                       if (result.type == CollisionType::Cylinder && old.type == CollisionType::Cylinder) {
                           result.axis = old.axis;
                       }
                       if (!sanitizeCollisionVolume(result)) return false;
                       volume = result;
                       return true;
                   });
    }

    void onUnitReset() {
        editVolume(VolumeRole::Unit, QStringLiteral("Сбросить коллизию юнита"),
                   [](Model&, CollisionVolume& volume) {
                       volume = CollisionVolume{};
                       volume.type = CollisionType::Disabled;
                       return true;
                   });
    }

    void onUnitCopyToSelection() {
        editVolume(VolumeRole::Unit, QStringLiteral("Копировать коллизию юнита в Selection"),
                   [](Model& m, CollisionVolume&) {
                       m.selectionCollision = m.unitCollision;
                       return true;
                   });
    }

    void handleUnitFlagToggled(bool selectionFlag, bool checked) {
        if (refreshing) return;
        const QString label = selectionFlag ? QStringLiteral("Использовать selection-коллизии частей")
                                            : QStringLiteral("Использовать коллизии частей");
        commitModel(label, [selectionFlag, checked](Model& m) {
            if (selectionFlag) m.usePieceSelectionVolumes = checked;
            else m.usePieceCollisionVolumes = checked;
            return true;
        });
    }

    void onSelectionAuto() {
        editVolume(VolumeRole::Selection, QStringLiteral("Авто Selection Volume по Bounds"),
                   [](Model& m, CollisionVolume& volume) {
                       const CollisionVolume old = volume;
                       const CollisionType type = old.enabled() ? old.type : CollisionType::Box;
                       CollisionVolume result = autoSelectionVolume(m, type);
                       if (result.type == CollisionType::Cylinder && old.type == CollisionType::Cylinder) {
                           result.axis = old.axis;
                       }
                       if (!sanitizeCollisionVolume(result)) return false;
                       volume = result;
                       return true;
                   });
    }

    void onSelectionCopyToUnit() {
        editVolume(VolumeRole::Selection, QStringLiteral("Копировать Selection Volume в общую коллизию"),
                   [](Model& m, CollisionVolume&) {
                       m.unitCollision = m.selectionCollision;
                       return true;
                   });
    }

    void onPieceAuto() {
        if (!context) return;
        const PieceId pieceId = context->activePiece();
        editVolume(VolumeRole::Piece, QStringLiteral("Авто-коллизия части по границам"),
                   [pieceId](Model& m, CollisionVolume& volume) {
                       const CollisionVolume old = volume;
                       const CollisionType type = old.enabled() ? old.type : CollisionType::Box;
                       CollisionVolume result = autoPieceCollision(m, pieceId, type);
                       if (result.type == CollisionType::Cylinder && old.type == CollisionType::Cylinder) {
                           result.axis = old.axis;
                       }
                       if (!sanitizeCollisionVolume(result)) return false;
                       volume = result;
                       return true;
                   });
    }

    void onPieceCopyUnit() {
        editVolume(VolumeRole::Piece, QStringLiteral("Копировать общую коллизию в часть"),
                   [](Model& m, CollisionVolume& volume) {
                       volume = m.unitCollision;
                       return true;
                   });
    }

    void onPieceCopySelected() {
        if (!context) return;
        const PieceId sourceId = context->activePiece();
        const Model& model = context->document().model();
        const Piece* source = model.findPiece(sourceId);
        if (!source || source->locked) {
            refresh();
            return;
        }

        std::vector<PieceId> targets;
        for (PieceId id : context->selection()) {
            if (id == sourceId) continue;
            const Piece* targetPiece = model.findPiece(id);
            if (targetPiece && !targetPiece->locked) targets.push_back(id);
        }
        if (targets.empty()) {
            context->setStatusMessage(QStringLiteral("Нет других выбранных незаблокированных частей для копирования."), 4000);
            return;
        }

        size_t copied = 0;
        const bool ok = context->commit(QStringLiteral("Копировать коллизию части в выбранные"),
                                        [&](Model& m) {
                                            const Piece* src = m.findPiece(sourceId);
                                            if (!src || src->locked) return false;
                                            const CollisionVolume volume = src->collision;
                                            copied = 0;
                                            for (PieceId id : targets) {
                                                if (copyCollisionToPiece(m, id, volume)) ++copied;
                                            }
                                            return copied > 0;
                                        });
        if (ok) {
            context->setStatusMessage(
                QStringLiteral("Коллизия части скопирована в выбранные части: %1")
                    .arg(static_cast<qulonglong>(copied)),
                3000);
        } else {
            refresh();
        }
    }

    void onPieceReset() {
        editVolume(VolumeRole::Piece, QStringLiteral("Сбросить коллизию части"),
                   [](Model&, CollisionVolume& volume) {
                       volume = CollisionVolume{};
                       volume.type = CollisionType::Disabled;
                       return true;
                   });
    }

    void onAllAuto() {
        const bool ok = commitModel(QStringLiteral("Авто-коллизии частей"),
                                    [](Model& m) {
                                        return generateAllCollisions(m, CollisionType::Box, false, false);
                                    });
        if (ok && context) {
            context->setStatusMessage(
                QStringLiteral("Box-коллизии частей пересчитаны; общая коллизия и Selection Volume не изменены."),
                3000);
        }
    }

    void onAllDisable() {
        if (!context) return;
        size_t count = 0;
        const bool ok = context->commit(QStringLiteral("Отключить коллизии"),
                                        [&](Model& m) {
                                            count = 0;
                                            for (Piece& p : m.pieces) {
                                                if (p.locked) continue;
                                                p.collision.type = CollisionType::Disabled;
                                                ++count;
                                            }
                                            return count > 0;
                                        });
        if (ok) {
            context->setStatusMessage(
                QStringLiteral("Коллизии отключены у частей: %1").arg(static_cast<qulonglong>(count)), 3000);
        } else {
            if (count == 0) {
                context->setStatusMessage(QStringLiteral("Нет незаблокированных частей для отключения коллизий."), 4000);
            }
            refresh();
        }
    }

    void onFullAuto() {
        const bool ok = commitModel(QStringLiteral("Полный авто-расчёт коллизий"),
                                    [](Model& m) {
                                        return generateAllCollisions(m, CollisionType::Box, true, true);
                                    });
        if (ok && context) {
            context->setStatusMessage(
                QStringLiteral("Полный авто-расчёт выполнен: общая коллизия и Selection Volume перезаписаны."), 4000);
        }
    }

    void handleS3OFieldEdited(int field, float value) {
        if (refreshing) return;
        commitModel(QStringLiteral("Параметры S3O"), [field, value](Model& m) {
            if (field == 0) {
                m.s3o.radius = value;
            } else if (field == 1) {
                m.s3o.height = value;
            } else if (field >= 2 && field <= 4) {
                setVecComponent(m.s3o.mid, field - 2, value);
            } else {
                return false;
            }
            m.s3o.autoFit = false;
            return true;
        });
    }

    void handleS3OAutoFitToggled(bool checked) {
        if (refreshing) return;
        commitModel(QStringLiteral("Авто-расчёт S3O (autoFit)"), [checked](Model& m) {
            if (checked) applyAutoS3O(m);
            else m.s3o.autoFit = false;
            return true;
        });
    }

    void onS3OAuto() {
        commitModel(QStringLiteral("Авто-расчёт S3O"), [](Model& m) {
            applyAutoS3O(m);
            return true;
        });
    }

    void handleManualBoundsToggled(bool checked) {
        if (refreshing) return;
        commitModel(QStringLiteral("Ручной Bounding Box"), [checked](Model& m) {
            m.s3o.manualBounds = checked;
            if (checked && !m.s3o.boundsOverride.valid) {
                BoundingBox box = modelBounds(m, true);
                if (!box.valid) {
                    box.min = Vec3(0.0f, 0.0f, 0.0f);
                    box.max = Vec3(0.0f, 0.0f, 0.0f);
                    box.valid = true;
                }
                m.s3o.boundsOverride = box;
            }
            return true;
        });
    }

    void handleBoundsEdited() {
        if (refreshing) return;
        if (!manualBoundsCheck->isChecked()) return;
        const Vec3 a(static_cast<float>(boundsMin[0]->value()),
                     static_cast<float>(boundsMin[1]->value()),
                     static_cast<float>(boundsMin[2]->value()));
        const Vec3 b(static_cast<float>(boundsMax[0]->value()),
                     static_cast<float>(boundsMax[1]->value()),
                     static_cast<float>(boundsMax[2]->value()));
        BoundingBox box;
        box.valid = true;
        box.min = Vec3(std::min(a.x, b.x), std::min(a.y, b.y), std::min(a.z, b.z));
        box.max = Vec3(std::max(a.x, b.x), std::max(a.y, b.y), std::max(a.z, b.z));
        commitModel(QStringLiteral("Границы Bounding Box"), [box](Model& m) {
            m.s3o.boundsOverride = box;
            return true;
        });
    }

    void onBoundsFromGeometry() {
        if (!context) return;
        bool hadGeometry = false;
        const bool ok = commitModel(QStringLiteral("Взять Bounding Box из геометрии"),
                                    [&hadGeometry](Model& m) {
                                        BoundingBox box = modelBounds(m, true);
                                        hadGeometry = box.valid;
                                        if (!box.valid) {
                                            box.min = Vec3(0.0f, 0.0f, 0.0f);
                                            box.max = Vec3(0.0f, 0.0f, 0.0f);
                                            box.valid = true;
                                        }
                                        m.s3o.boundsOverride = box;
                                        m.s3o.manualBounds = true;
                                        return true;
                                    });
        if (ok && !hadGeometry) {
            context->setStatusMessage(
                QStringLiteral("Геометрия отсутствует: установлены нулевые границы Bounding Box."), 4000);
        }
    }

    void handleGizmoToggled(CollisionEditTarget target, bool checked) {
        if (refreshing) return;
        if (!context) return;
        auto* viewport = context->viewport();
        if (!viewport) {
            refresh();
            return;
        }
        if (checked) {
            const Model& model = context->document().model();
            if (target == CollisionEditTarget::UnitCollision) {
                if (!model.unitCollision.enabled()) {
                    refresh();
                    return;
                }
            } else if (target == CollisionEditTarget::SelectionVolume) {
                if (!model.selectionCollision.enabled()) {
                    refresh();
                    return;
                }
            } else if (target == CollisionEditTarget::PieceCollision) {
                const Piece* active = model.findPiece(context->activePiece());
                if (!active || active->locked || !active->collision.enabled()) {
                    refresh();
                    return;
                }
            } else {
                refresh();
                return;
            }
            const PieceId piece = target == CollisionEditTarget::PieceCollision
                ? context->activePiece()
                : kInvalidPiece;
            const EditorTool currentTool = context->activeTool();
            if (currentTool != EditorTool::Move && currentTool != EditorTool::Scale) {
                context->setTool(EditorTool::Move);
            }
            viewport->setCollisionEditTarget(target, piece);
        } else if (viewport->collisionEditTarget() == target) {
            viewport->setCollisionEditTarget(CollisionEditTarget::None);
        }
        refresh();
    }

    void reconcileGizmoTarget(const Model& model) {
        auto* viewport = context ? context->viewport() : nullptr;
        if (!viewport) return;
        const CollisionEditTarget target = viewport->collisionEditTarget();
        switch (target) {
            case CollisionEditTarget::None:
                return;
            case CollisionEditTarget::UnitCollision:
                if (!model.unitCollision.enabled()) {
                    viewport->setCollisionEditTarget(CollisionEditTarget::None);
                }
                return;
            case CollisionEditTarget::SelectionVolume:
                if (!model.selectionCollision.enabled()) {
                    viewport->setCollisionEditTarget(CollisionEditTarget::None);
                }
                return;
            case CollisionEditTarget::PieceCollision: {
                const PieceId activeId = context->activePiece();
                const PieceId targetPiece = viewport->collisionEditPiece();
                if (targetPiece != activeId) {
                    const Piece* active = model.findPiece(activeId);
                    if (active && !active->locked && active->collision.enabled()) {
                        viewport->setCollisionEditTarget(CollisionEditTarget::PieceCollision, activeId);
                    } else {
                        viewport->setCollisionEditTarget(CollisionEditTarget::None);
                    }
                    return;
                }
                const Piece* targetActive = model.findPiece(targetPiece);
                if (!targetActive || targetActive->locked || !targetActive->collision.enabled()) {
                    viewport->setCollisionEditTarget(CollisionEditTarget::None);
                }
                return;
            }
        }
    }

    static void setCombo(QComboBox* combo, int index) {
        const QSignalBlocker blocker(combo);
        combo->setCurrentIndex(std::clamp(index, 0, combo->count() - 1));
    }

    static void setSpin(QDoubleSpinBox* spin, float value) {
        const QSignalBlocker blocker(spin);
        spin->setValue(std::isfinite(value) ? static_cast<double>(value) : 0.0);
    }

    static void setSpinVec(const std::array<QDoubleSpinBox*, 3>& spins, const Vec3& value) {
        setSpin(spins[0], value.x);
        setSpin(spins[1], value.y);
        setSpin(spins[2], value.z);
    }

    static void setCheck(QCheckBox* check, bool checked) {
        const QSignalBlocker blocker(check);
        check->setChecked(checked);
    }

    static void setButtonChecked(QPushButton* button, bool checked) {
        const QSignalBlocker blocker(button);
        button->setChecked(checked);
    }

    void refreshVolume(VolumeWidgets& widgets, const CollisionVolume& volume, bool editable) {
        setCombo(widgets.type, comboIndexForVolume(volume));
        setSpinVec(widgets.scale, volume.scales);
        setSpinVec(widgets.offset, volume.offsets);
        const bool fieldsEnabled = editable && volume.enabled();
        for (int i = 0; i < 3; ++i) {
            widgets.scale[i]->setEnabled(fieldsEnabled);
            widgets.offset[i]->setEnabled(fieldsEnabled);
        }
        widgets.type->setEnabled(editable);
    }

    void refreshS3O(const Model& model) {
        setSpin(s3oRadius, model.s3o.radius);
        setSpin(s3oHeight, model.s3o.height);
        setSpinVec(s3oMid, model.s3o.mid);
        setCheck(s3oAutoFit, model.s3o.autoFit);

        const S3OProperties autoProps = computeAutoS3O(model);
        s3oAutoLabel->setText(
            QStringLiteral("Авто: R=%1, H=%2, Mid=%3")
                .arg(static_cast<double>(autoProps.radius), 0, 'f', 3)
                .arg(static_cast<double>(autoProps.height), 0, 'f', 3)
                .arg(formatVec(autoProps.mid)));
        s3oStoredLabel->setText(
            QStringLiteral("Сохранено: R=%1, H=%2, Mid=%3")
                .arg(static_cast<double>(model.s3o.radius), 0, 'f', 3)
                .arg(static_cast<double>(model.s3o.height), 0, 'f', 3)
                .arg(formatVec(model.s3o.mid)));
    }

    void refreshBounds(const Model& model) {
        const BoundingBox geom = modelBounds(model, true);
        if (geom.valid) {
            geomMinLabel->setText(QStringLiteral("Геометрия Min: %1").arg(formatVec(geom.min)));
            geomMaxLabel->setText(QStringLiteral("Геометрия Max: %1").arg(formatVec(geom.max)));
            geomSizeLabel->setText(QStringLiteral("Геометрия Size: %1").arg(formatVec(geom.size())));
        } else {
            geomMinLabel->setText(QStringLiteral("Геометрия Min: —"));
            geomMaxLabel->setText(QStringLiteral("Геометрия Max: —"));
            geomSizeLabel->setText(QStringLiteral("Геометрия Size: —"));
        }

        setCheck(manualBoundsCheck, model.s3o.manualBounds);
        const bool manual = model.s3o.manualBounds;
        const bool hasOverride = model.s3o.boundsOverride.valid;
        setSpinVec(boundsMin, hasOverride ? model.s3o.boundsOverride.min : Vec3(0.0f, 0.0f, 0.0f));
        setSpinVec(boundsMax, hasOverride ? model.s3o.boundsOverride.max : Vec3(0.0f, 0.0f, 0.0f));
        for (int i = 0; i < 3; ++i) {
            boundsMin[i]->setEnabled(manual);
            boundsMax[i]->setEnabled(manual);
        }
        boundsFromGeometryBtn->setEnabled(manual);
    }

    void syncGizmoButtons() {
        auto* viewport = context ? context->viewport() : nullptr;
        const CollisionEditTarget target = viewport ? viewport->collisionEditTarget() : CollisionEditTarget::None;
        setButtonChecked(unitGizmoBtn, target == CollisionEditTarget::UnitCollision);
        setButtonChecked(selectionGizmoBtn, target == CollisionEditTarget::SelectionVolume);
        setButtonChecked(pieceGizmoBtn, target == CollisionEditTarget::PieceCollision);
    }

    void refresh() {
        const bool previous = refreshing;
        refreshing = true;
        struct Restore {
            bool& flag;
            bool previous;
            ~Restore() { flag = previous; }
        } restore{refreshing, previous};

        if (!context) {
            panel->setEnabled(false);
            syncGizmoButtons();
            return;
        }

        const Model& model = context->document().model();

        // Unit collision.
        refreshVolume(unit, model.unitCollision, true);
        setCheck(usePieceCollisions, model.usePieceCollisionVolumes);
        setCheck(usePieceSelections, model.usePieceSelectionVolumes);
        unitGizmoBtn->setEnabled(model.unitCollision.enabled());
        unitGizmoBtn->setToolTip(
            model.unitCollision.enabled()
                ? QStringLiteral("Редактировать общую коллизию гизмо вьюпорта (Move/Scale).")
                : QStringLiteral("Общая коллизия отключена (Disabled): включите тип коллизии, чтобы использовать Gizmo."));

        // Selection volume.
        refreshVolume(selection, model.selectionCollision, true);
        selectionGizmoBtn->setEnabled(model.selectionCollision.enabled());
        selectionGizmoBtn->setToolTip(
            model.selectionCollision.enabled()
                ? QStringLiteral("Редактировать Selection Volume гизмо вьюпорта (Move/Scale).")
                : QStringLiteral("Selection Volume отключён (Disabled): включите тип коллизии, чтобы использовать Gizmo."));

        // Active piece collision.
        const Piece* active = model.findPiece(context->activePiece());
        const bool hasPiece = active != nullptr;
        const bool locked = hasPiece && active->locked;
        const bool editable = hasPiece && !locked;
        CollisionVolume pieceVolume;
        if (hasPiece) pieceVolume = active->collision;
        else {
            pieceVolume = CollisionVolume{};
            pieceVolume.type = CollisionType::Disabled;
        }
        refreshVolume(piece, pieceVolume, editable);
        if (!hasPiece) {
            pieceStatusLabel->setText(QStringLiteral("Выберите часть"));
            pieceStatusLabel->setVisible(true);
        } else if (locked) {
            pieceStatusLabel->setText(QStringLiteral("Часть заблокирована"));
            pieceStatusLabel->setVisible(true);
        } else {
            pieceStatusLabel->setVisible(false);
        }
        pieceAutoBtn->setEnabled(editable);
        pieceCopyUnitBtn->setEnabled(editable);
        pieceCopySelectedBtn->setEnabled(editable);
        pieceResetBtn->setEnabled(editable);
        pieceGizmoBtn->setEnabled(editable && pieceVolume.enabled());
        if (!hasPiece) {
            pieceGizmoBtn->setToolTip(QStringLiteral("Сначала выберите часть."));
        } else if (locked) {
            pieceGizmoBtn->setToolTip(QStringLiteral("Часть заблокирована."));
        } else if (!pieceVolume.enabled()) {
            pieceGizmoBtn->setToolTip(
                QStringLiteral("Коллизия части отключена (Disabled): включите тип коллизии, чтобы использовать Gizmo."));
        } else {
            pieceGizmoBtn->setToolTip(
                QStringLiteral("Редактировать коллизию активной части гизмо вьюпорта (Move/Scale)."));
        }

        refreshS3O(model);
        refreshBounds(model);

        reconcileGizmoTarget(model);
        syncGizmoButtons();
    }
};

CollisionPanel::CollisionPanel(EditorContext* context, QWidget* parent)
    : QWidget(parent), impl_(std::make_unique<Impl>(this, context)) {
    if (context) {
        connect(context, &EditorContext::modelChanged, this, &CollisionPanel::refresh);
        connect(context, &EditorContext::selectionChanged, this, &CollisionPanel::refresh);
        connect(context, &EditorContext::toolChanged, this, [this](rme::EditorTool, rme::EditorTool) { refresh(); });
    }
    refresh();
}

CollisionPanel::~CollisionPanel() = default;

void CollisionPanel::refresh() {
    if (impl_) impl_->refresh();
}

} // namespace rme::ui
