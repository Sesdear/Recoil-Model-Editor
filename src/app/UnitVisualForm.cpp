#include "app/UnitVisualForm.h"

#include "collision/CollisionVolumes.h"
#include "core/Geometry.h"

#include <QAbstractSpinBox>
#include <QCheckBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QFrame>
#include <QGroupBox>
#include <QLabel>
#include <QLineEdit>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSizePolicy>
#include <QSpinBox>
#include <QStringList>
#include <QVBoxLayout>
#include <QWidget>

#include <cmath>
#include <cstddef>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace rme::ui {
namespace {

QString toQString(const std::string& text) {
    return QString::fromUtf8(text.data(), static_cast<int>(text.size()));
}

std::string toStdString(const QString& text) {
    const QByteArray utf8 = text.toUtf8();
    return std::string(utf8.constData(), static_cast<size_t>(utf8.size()));
}

QLineEdit* makeLineEdit(QWidget* parent, const char* objectName, const QString& tooltip) {
    auto* edit = new QLineEdit(parent);
    edit->setObjectName(QString::fromLatin1(objectName));
    edit->setMinimumWidth(80);
    edit->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    edit->setToolTip(tooltip);
    return edit;
}

QDoubleSpinBox* makeDoubleSpin(QWidget* parent, const char* objectName, double minimum,
                               double maximum, int decimals, double step,
                               const QString& tooltip) {
    auto* spin = new QDoubleSpinBox(parent);
    spin->setObjectName(QString::fromLatin1(objectName));
    spin->setDecimals(decimals);
    spin->setRange(minimum, maximum);
    spin->setSingleStep(step);
    spin->setKeyboardTracking(false);
    spin->setCorrectionMode(QAbstractSpinBox::CorrectToNearestValue);
    spin->setMinimumWidth(72);
    spin->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    spin->setToolTip(tooltip);
    return spin;
}

QSpinBox* makeIntSpin(QWidget* parent, const char* objectName, int minimum, int maximum,
                      const QString& tooltip) {
    auto* spin = new QSpinBox(parent);
    spin->setObjectName(QString::fromLatin1(objectName));
    spin->setRange(minimum, maximum);
    spin->setKeyboardTracking(false);
    spin->setCorrectionMode(QAbstractSpinBox::CorrectToNearestValue);
    spin->setMinimumWidth(72);
    spin->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    spin->setToolTip(tooltip);
    return spin;
}

QCheckBox* makeCheck(QWidget* parent, const char* objectName, const QString& text,
                     const QString& tooltip) {
    auto* check = new QCheckBox(text, parent);
    check->setObjectName(QString::fromLatin1(objectName));
    check->setToolTip(tooltip);
    return check;
}

QFormLayout* makeGroupLayout(QGroupBox* group) {
    auto* layout = new QFormLayout(group);
    layout->setContentsMargins(8, 6, 8, 6);
    layout->setSpacing(4);
    layout->setLabelAlignment(Qt::AlignLeft);
    layout->setFormAlignment(Qt::AlignLeft | Qt::AlignTop);
    layout->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    layout->setRowWrapPolicy(QFormLayout::WrapLongRows);
    return layout;
}

QString formatVec3(const Vec3& value) {
    return QStringLiteral("(%1, %2, %3)")
        .arg(static_cast<double>(value.x), 0, 'f', 3)
        .arg(static_cast<double>(value.y), 0, 'f', 3)
        .arg(static_cast<double>(value.z), 0, 'f', 3);
}

} // namespace

struct UnitVisualForm::Impl {
    UnitVisualForm* form = nullptr;
    QLabel* warningLabel = nullptr;
    QScrollArea* scrollArea = nullptr;
    QWidget* content = nullptr;

    QLineEdit* internalNameEdit = nullptr;
    QLineEdit* displayNameEdit = nullptr;
    QLineEdit* descriptionEdit = nullptr;
    QLineEdit* modelNameEdit = nullptr;
    QLineEdit* scriptNameEdit = nullptr;
    QLineEdit* iconEdit = nullptr;
    QLineEdit* categoryEdit = nullptr;

    QDoubleSpinBox* healthSpin = nullptr;
    QDoubleSpinBox* metalCostSpin = nullptr;
    QDoubleSpinBox* energyCostSpin = nullptr;
    QDoubleSpinBox* buildTimeSpin = nullptr;
    QSpinBox* footprintXSpin = nullptr;
    QSpinBox* footprintZSpin = nullptr;
    QDoubleSpinBox* sightDistanceSpin = nullptr;

    QCheckBox* canMoveCheck = nullptr;
    QLineEdit* movementClassEdit = nullptr;
    QDoubleSpinBox* speedSpin = nullptr;
    QDoubleSpinBox* rSpeedSpin = nullptr;
    QDoubleSpinBox* maxAccSpin = nullptr;
    QDoubleSpinBox* maxDecSpin = nullptr;
    QDoubleSpinBox* turnRateSpin = nullptr;
    QCheckBox* turnInPlaceCheck = nullptr;

    QCheckBox* canAttackCheck = nullptr;
    QCheckBox* canGuardCheck = nullptr;
    QCheckBox* canPatrolCheck = nullptr;
    QCheckBox* builderCheck = nullptr;
    QCheckBox* reclaimableCheck = nullptr;
    QCheckBox* repairableCheck = nullptr;

    QLabel* collisionSummaryLabel = nullptr;

    std::vector<QWidget*> editableWidgets;
    bool updating = false;
    bool warningActive = false;
    bool editable = true;

    explicit Impl(UnitVisualForm* owner) : form(owner) {
        buildUi();
        connectSignals();
        applyEditableState();
    }

    void addEditable(QWidget* widget) {
        if (widget != nullptr) editableWidgets.push_back(widget);
    }

    void buildUi() {
        auto* root = new QVBoxLayout(form);
        root->setContentsMargins(4, 4, 4, 4);
        root->setSpacing(4);

        warningLabel = new QLabel(form);
        warningLabel->setObjectName(QStringLiteral("rmeUnitVisualWarning"));
        warningLabel->setProperty("rmeRole", QStringLiteral("warning"));
        warningLabel->setWordWrap(true);
        warningLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
        warningLabel->setText(QString());
        warningLabel->setVisible(false);
        root->addWidget(warningLabel);

        scrollArea = new QScrollArea(form);
        scrollArea->setObjectName(QStringLiteral("rmeUnitVisualScroll"));
        scrollArea->setWidgetResizable(true);
        scrollArea->setFrameShape(QFrame::NoFrame);
        scrollArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
        scrollArea->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
        scrollArea->setMinimumHeight(120);
        root->addWidget(scrollArea, 1);

        content = new QWidget(scrollArea);
        content->setObjectName(QStringLiteral("rmeUnitVisualContent"));
        auto* contentLayout = new QVBoxLayout(content);
        contentLayout->setContentsMargins(0, 0, 0, 0);
        contentLayout->setSpacing(6);
        scrollArea->setWidget(content);

        // --- Basic information ---
        auto* basicGroup = new QGroupBox(QStringLiteral("Основная информация"), content);
        basicGroup->setObjectName(QStringLiteral("rmeUnitBasicGroup"));
        QFormLayout* basicLayout = makeGroupLayout(basicGroup);

        internalNameEdit = makeLineEdit(
            basicGroup, "rmeUnitInternalNameEdit",
            QStringLiteral("Внутреннее имя юнита (UnitDef.name), например my_unit."));
        displayNameEdit = makeLineEdit(
            basicGroup, "rmeUnitDisplayNameEdit",
            QStringLiteral("Отображаемое имя юнита (UnitDef.humanName)."));
        descriptionEdit = makeLineEdit(
            basicGroup, "rmeUnitDescriptionEdit",
            QStringLiteral("Описание юнита (UnitDef.description)."));
        modelNameEdit = makeLineEdit(
            basicGroup, "rmeUnitModelNameEdit",
            QStringLiteral("Имя S3O-модели (UnitDef.objectname), например my_unit.s3o."));
        scriptNameEdit = makeLineEdit(
            basicGroup, "rmeUnitScriptNameEdit",
            QStringLiteral("Путь к скрипту относительно scripts/ (UnitDef.script), оканчивается на .lua."));
        iconEdit = makeLineEdit(
            basicGroup, "rmeUnitIconEdit",
            QStringLiteral("Иконка юнита (UnitDef.buildPic)."));
        categoryEdit = makeLineEdit(
            basicGroup, "rmeUnitCategoryEdit",
            QStringLiteral("Категория юнита (UnitDef.category)."));

        basicLayout->addRow(QStringLiteral("Внутреннее имя (name):"), internalNameEdit);
        basicLayout->addRow(QStringLiteral("Отображаемое имя (humanName):"), displayNameEdit);
        basicLayout->addRow(QStringLiteral("Описание (description):"), descriptionEdit);
        basicLayout->addRow(QStringLiteral("Модель (objectname):"), modelNameEdit);
        basicLayout->addRow(QStringLiteral("Скрипт (script):"), scriptNameEdit);
        basicLayout->addRow(QStringLiteral("Иконка (buildPic):"), iconEdit);
        basicLayout->addRow(QStringLiteral("Категория (category):"), categoryEdit);

        for (QLineEdit* edit : {internalNameEdit, displayNameEdit, descriptionEdit, modelNameEdit,
                                scriptNameEdit, iconEdit, categoryEdit}) {
            addEditable(edit);
        }
        contentLayout->addWidget(basicGroup);

        // --- Characteristics ---
        auto* statsGroup = new QGroupBox(QStringLiteral("Характеристики"), content);
        statsGroup->setObjectName(QStringLiteral("rmeUnitStatsGroup"));
        QFormLayout* statsLayout = makeGroupLayout(statsGroup);

        healthSpin = makeDoubleSpin(
            statsGroup, "rmeUnitHealthSpin", 0.1, 1.0e9, 3, 10.0,
            QStringLiteral("Здоровье юнита (UnitDef.health)."));
        metalCostSpin = makeDoubleSpin(
            statsGroup, "rmeUnitMetalCostSpin", 0.0, 1.0e9, 3, 10.0,
            QStringLiteral("Стоимость в металле (UnitDef.metalCost)."));
        energyCostSpin = makeDoubleSpin(
            statsGroup, "rmeUnitEnergyCostSpin", 0.0, 1.0e9, 3, 100.0,
            QStringLiteral("Стоимость в энергии (UnitDef.energyCost)."));
        buildTimeSpin = makeDoubleSpin(
            statsGroup, "rmeUnitBuildTimeSpin", 0.1, 1.0e9, 3, 10.0,
            QStringLiteral("Время постройки (UnitDef.buildTime)."));
        footprintXSpin = makeIntSpin(
            statsGroup, "rmeUnitFootprintXSpin", 1, 64,
            QStringLiteral("Размер юнита по X в клетках (UnitDef.footprintX, 1..64)."));
        footprintZSpin = makeIntSpin(
            statsGroup, "rmeUnitFootprintZSpin", 1, 64,
            QStringLiteral("Размер юнита по Z в клетках (UnitDef.footprintZ, 1..64)."));
        sightDistanceSpin = makeDoubleSpin(
            statsGroup, "rmeUnitSightDistanceSpin", 0.0, 1.0e9, 3, 10.0,
            QStringLiteral("Дальность обзора (UnitDef.sightDistance)."));

        statsLayout->addRow(QStringLiteral("Здоровье (health):"), healthSpin);
        statsLayout->addRow(QStringLiteral("Металл (metalCost):"), metalCostSpin);
        statsLayout->addRow(QStringLiteral("Энергия (energyCost):"), energyCostSpin);
        statsLayout->addRow(QStringLiteral("Время постройки (buildTime):"), buildTimeSpin);
        statsLayout->addRow(QStringLiteral("Размер X (footprintX):"), footprintXSpin);
        statsLayout->addRow(QStringLiteral("Размер Z (footprintZ):"), footprintZSpin);
        statsLayout->addRow(QStringLiteral("Обзор (sightDistance):"), sightDistanceSpin);

        for (QWidget* widget : {static_cast<QWidget*>(healthSpin),
                                static_cast<QWidget*>(metalCostSpin),
                                static_cast<QWidget*>(energyCostSpin),
                                static_cast<QWidget*>(buildTimeSpin),
                                static_cast<QWidget*>(footprintXSpin),
                                static_cast<QWidget*>(footprintZSpin),
                                static_cast<QWidget*>(sightDistanceSpin)}) {
            addEditable(widget);
        }
        contentLayout->addWidget(statsGroup);

        // --- Movement ---
        auto* movementGroup = new QGroupBox(QStringLiteral("Передвижение"), content);
        movementGroup->setObjectName(QStringLiteral("rmeUnitMovementGroup"));
        QFormLayout* movementLayout = makeGroupLayout(movementGroup);

        canMoveCheck = makeCheck(movementGroup, "rmeUnitCanMoveCheck",
                                 QStringLiteral("Может двигаться (canMove)"),
                                 QStringLiteral("Флаг UnitDef.canMove."));
        movementClassEdit = makeLineEdit(
            movementGroup, "rmeUnitMovementClassEdit",
            QStringLiteral("Класс движения (UnitDef.movementClass), например TANKSH3."));
        speedSpin = makeDoubleSpin(
            movementGroup, "rmeUnitSpeedSpin", 0.0, 1.0e7, 3, 1.0,
            QStringLiteral("Максимальная скорость (UnitDef.speed)."));
        rSpeedSpin = makeDoubleSpin(
            movementGroup, "rmeUnitRSpeedSpin", 0.0, 1.0e7, 3, 1.0,
            QStringLiteral("Скорость разворота (UnitDef.rSpeed)."));
        maxAccSpin = makeDoubleSpin(
            movementGroup, "rmeUnitMaxAccSpin", 0.0, 1.0e7, 3, 0.1,
            QStringLiteral("Максимальное ускорение (UnitDef.maxAcc)."));
        maxDecSpin = makeDoubleSpin(
            movementGroup, "rmeUnitMaxDecSpin", 0.0, 1.0e7, 3, 0.1,
            QStringLiteral("Максимальное торможение (UnitDef.maxDec)."));
        turnRateSpin = makeDoubleSpin(
            movementGroup, "rmeUnitTurnRateSpin", 0.0, 1.0e7, 3, 10.0,
            QStringLiteral("Скорость поворота (UnitDef.turnRate)."));
        turnInPlaceCheck = makeCheck(movementGroup, "rmeUnitTurnInPlaceCheck",
                                     QStringLiteral("Разворот на месте (turnInPlace)"),
                                     QStringLiteral("Флаг UnitDef.turnInPlace."));

        movementLayout->addRow(QString(), canMoveCheck);
        movementLayout->addRow(QStringLiteral("Класс движения (movementClass):"), movementClassEdit);
        movementLayout->addRow(QStringLiteral("Скорость (speed):"), speedSpin);
        movementLayout->addRow(QStringLiteral("Скорость разворота (rSpeed):"), rSpeedSpin);
        movementLayout->addRow(QStringLiteral("Ускорение (maxAcc):"), maxAccSpin);
        movementLayout->addRow(QStringLiteral("Торможение (maxDec):"), maxDecSpin);
        movementLayout->addRow(QStringLiteral("Поворот (turnRate):"), turnRateSpin);
        movementLayout->addRow(QString(), turnInPlaceCheck);

        for (QWidget* widget : {static_cast<QWidget*>(canMoveCheck),
                                static_cast<QWidget*>(movementClassEdit),
                                static_cast<QWidget*>(speedSpin),
                                static_cast<QWidget*>(rSpeedSpin),
                                static_cast<QWidget*>(maxAccSpin),
                                static_cast<QWidget*>(maxDecSpin),
                                static_cast<QWidget*>(turnRateSpin),
                                static_cast<QWidget*>(turnInPlaceCheck)}) {
            addEditable(widget);
        }
        contentLayout->addWidget(movementGroup);

        // --- Abilities ---
        auto* abilitiesGroup = new QGroupBox(QStringLiteral("Возможности"), content);
        abilitiesGroup->setObjectName(QStringLiteral("rmeUnitAbilitiesGroup"));
        QFormLayout* abilitiesLayout = makeGroupLayout(abilitiesGroup);

        canAttackCheck = makeCheck(abilitiesGroup, "rmeUnitCanAttackCheck",
                                   QStringLiteral("Может атаковать (canAttack)"),
                                   QStringLiteral("Флаг UnitDef.canAttack."));
        canGuardCheck = makeCheck(abilitiesGroup, "rmeUnitCanGuardCheck",
                                  QStringLiteral("Может охранять (canGuard)"),
                                  QStringLiteral("Флаг UnitDef.canGuard."));
        canPatrolCheck = makeCheck(abilitiesGroup, "rmeUnitCanPatrolCheck",
                                   QStringLiteral("Может патрулировать (canPatrol)"),
                                   QStringLiteral("Флаг UnitDef.canPatrol."));
        builderCheck = makeCheck(abilitiesGroup, "rmeUnitBuilderCheck",
                                 QStringLiteral("Строитель (builder)"),
                                 QStringLiteral("Флаг UnitDef.builder."));
        reclaimableCheck = makeCheck(abilitiesGroup, "rmeUnitReclaimableCheck",
                                     QStringLiteral("Можно вернуть (reclaimable)"),
                                     QStringLiteral("Флаг UnitDef.reclaimable."));
        repairableCheck = makeCheck(abilitiesGroup, "rmeUnitRepairableCheck",
                                    QStringLiteral("Можно ремонтировать (repairable)"),
                                    QStringLiteral("Флаг UnitDef.repairable."));

        abilitiesLayout->addRow(QString(), canAttackCheck);
        abilitiesLayout->addRow(QString(), canGuardCheck);
        abilitiesLayout->addRow(QString(), canPatrolCheck);
        abilitiesLayout->addRow(QString(), builderCheck);
        abilitiesLayout->addRow(QString(), reclaimableCheck);
        abilitiesLayout->addRow(QString(), repairableCheck);

        for (QWidget* widget : {static_cast<QWidget*>(canAttackCheck),
                                static_cast<QWidget*>(canGuardCheck),
                                static_cast<QWidget*>(canPatrolCheck),
                                static_cast<QWidget*>(builderCheck),
                                static_cast<QWidget*>(reclaimableCheck),
                                static_cast<QWidget*>(repairableCheck)}) {
            addEditable(widget);
        }
        contentLayout->addWidget(abilitiesGroup);

        // --- Collisions (read-only summary) ---
        auto* collisionGroup = new QGroupBox(QStringLiteral("Коллизии"), content);
        collisionGroup->setObjectName(QStringLiteral("rmeUnitCollisionGroup"));
        auto* collisionLayout = new QVBoxLayout(collisionGroup);
        collisionLayout->setContentsMargins(8, 6, 8, 6);
        collisionLayout->setSpacing(4);

        auto* collisionHint = new QLabel(
            QStringLiteral("Автоматически получать параметры из существующего редактора коллизий."),
            collisionGroup);
        collisionHint->setObjectName(QStringLiteral("rmeUnitCollisionHint"));
        collisionHint->setProperty("rmeRole", QStringLiteral("hint"));
        collisionHint->setWordWrap(true);
        collisionLayout->addWidget(collisionHint);

        collisionSummaryLabel = new QLabel(collisionGroup);
        collisionSummaryLabel->setObjectName(QStringLiteral("rmeUnitCollisionSummary"));
        collisionSummaryLabel->setWordWrap(true);
        collisionSummaryLabel->setTextFormat(Qt::PlainText);
        collisionSummaryLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
        collisionSummaryLabel->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        collisionLayout->addWidget(collisionSummaryLabel);

        contentLayout->addWidget(collisionGroup);
        contentLayout->addStretch(1);
    }

    void connectSignals() {
        const auto connectLine = [this](QLineEdit* edit) {
            QObject::connect(edit, &QLineEdit::editingFinished, form, [this]() { emitEdited(); });
        };
        const auto connectDouble = [this](QDoubleSpinBox* spin) {
            QObject::connect(spin, qOverload<double>(&QDoubleSpinBox::valueChanged), form,
                             [this](double) { emitEdited(); });
        };
        const auto connectInt = [this](QSpinBox* spin) {
            QObject::connect(spin, qOverload<int>(&QSpinBox::valueChanged), form,
                             [this](int) { emitEdited(); });
        };
        const auto connectCheck = [this](QCheckBox* check) {
            QObject::connect(check, &QCheckBox::toggled, form, [this](bool) { emitEdited(); });
        };

        for (QLineEdit* edit : {internalNameEdit, displayNameEdit, descriptionEdit, modelNameEdit,
                                scriptNameEdit, iconEdit, categoryEdit, movementClassEdit}) {
            connectLine(edit);
        }
        for (QDoubleSpinBox* spin : {healthSpin, metalCostSpin, energyCostSpin, buildTimeSpin,
                                     sightDistanceSpin, speedSpin, rSpeedSpin, maxAccSpin,
                                     maxDecSpin, turnRateSpin}) {
            connectDouble(spin);
        }
        for (QSpinBox* spin : {footprintXSpin, footprintZSpin}) {
            connectInt(spin);
        }
        for (QCheckBox* check : {canMoveCheck, turnInPlaceCheck, canAttackCheck, canGuardCheck,
                                 canPatrolCheck, builderCheck, reclaimableCheck, repairableCheck}) {
            connectCheck(check);
        }
    }

    void emitEdited() {
        if (updating || warningActive || !editable) return;
        emit form->configEdited();
    }

    void applyEditableState() {
        const bool enabled = editable && !warningActive;
        for (QWidget* widget : editableWidgets) {
            widget->setEnabled(enabled);
        }
    }
};

UnitVisualForm::UnitVisualForm(QWidget* parent)
    : QWidget(parent), impl_(new Impl(this)) {}

UnitVisualForm::~UnitVisualForm() {
    delete impl_;
    impl_ = nullptr;
}

void UnitVisualForm::setConfig(const rme::UnitConfig& config) {
    if (impl_ == nullptr) return;
    impl_->updating = true;
    std::vector<std::unique_ptr<QSignalBlocker>> blockers;
    blockers.reserve(impl_->editableWidgets.size());
    for (QWidget* widget : impl_->editableWidgets) {
        blockers.push_back(std::make_unique<QSignalBlocker>(widget));
    }

    impl_->internalNameEdit->setText(toQString(config.internalName));
    impl_->displayNameEdit->setText(toQString(config.displayName));
    impl_->descriptionEdit->setText(toQString(config.description));
    impl_->modelNameEdit->setText(toQString(config.modelName));
    impl_->scriptNameEdit->setText(toQString(config.scriptName));
    impl_->iconEdit->setText(toQString(config.icon));
    impl_->categoryEdit->setText(toQString(config.category));

    const auto setDouble = [](QDoubleSpinBox* spin, float value, double fallback) {
        spin->setValue(std::isfinite(value) ? static_cast<double>(value) : fallback);
    };
    setDouble(impl_->healthSpin, config.health, 100.0);
    setDouble(impl_->metalCostSpin, config.metalCost, 100.0);
    setDouble(impl_->energyCostSpin, config.energyCost, 1000.0);
    setDouble(impl_->buildTimeSpin, config.buildTime, 100.0);
    setDouble(impl_->sightDistanceSpin, config.sightDistance, 100.0);
    setDouble(impl_->speedSpin, config.speed, 10.0);
    setDouble(impl_->rSpeedSpin, config.rSpeed, 10.0);
    setDouble(impl_->maxAccSpin, config.maxAcc, 1.0);
    setDouble(impl_->maxDecSpin, config.maxDec, 1.0);
    setDouble(impl_->turnRateSpin, config.turnRate, 300.0);
    impl_->footprintXSpin->setValue(config.footprintX);
    impl_->footprintZSpin->setValue(config.footprintZ);

    impl_->canMoveCheck->setChecked(config.canMove);
    impl_->movementClassEdit->setText(toQString(config.movementClass));
    impl_->turnInPlaceCheck->setChecked(config.turnInPlace);
    impl_->canAttackCheck->setChecked(config.canAttack);
    impl_->canGuardCheck->setChecked(config.canGuard);
    impl_->canPatrolCheck->setChecked(config.canPatrol);
    impl_->builderCheck->setChecked(config.builder);
    impl_->reclaimableCheck->setChecked(config.reclaimable);
    impl_->repairableCheck->setChecked(config.repairable);

    impl_->updating = false;
}

rme::UnitConfig UnitVisualForm::config() const {
    rme::UnitConfig result;
    if (impl_ == nullptr) {
        sanitizeUnitConfig(result);
        return result;
    }

    result.internalName = toStdString(impl_->internalNameEdit->text());
    result.displayName = toStdString(impl_->displayNameEdit->text());
    result.description = toStdString(impl_->descriptionEdit->text());
    result.modelName = toStdString(impl_->modelNameEdit->text());
    result.scriptName = toStdString(impl_->scriptNameEdit->text());
    result.icon = toStdString(impl_->iconEdit->text());
    result.category = toStdString(impl_->categoryEdit->text());

    result.health = static_cast<float>(impl_->healthSpin->value());
    result.metalCost = static_cast<float>(impl_->metalCostSpin->value());
    result.energyCost = static_cast<float>(impl_->energyCostSpin->value());
    result.buildTime = static_cast<float>(impl_->buildTimeSpin->value());
    result.footprintX = impl_->footprintXSpin->value();
    result.footprintZ = impl_->footprintZSpin->value();
    result.sightDistance = static_cast<float>(impl_->sightDistanceSpin->value());

    result.canMove = impl_->canMoveCheck->isChecked();
    result.movementClass = toStdString(impl_->movementClassEdit->text());
    result.speed = static_cast<float>(impl_->speedSpin->value());
    result.rSpeed = static_cast<float>(impl_->rSpeedSpin->value());
    result.maxAcc = static_cast<float>(impl_->maxAccSpin->value());
    result.maxDec = static_cast<float>(impl_->maxDecSpin->value());
    result.turnRate = static_cast<float>(impl_->turnRateSpin->value());
    result.turnInPlace = impl_->turnInPlaceCheck->isChecked();

    result.canAttack = impl_->canAttackCheck->isChecked();
    result.canGuard = impl_->canGuardCheck->isChecked();
    result.canPatrol = impl_->canPatrolCheck->isChecked();
    result.builder = impl_->builderCheck->isChecked();
    result.reclaimable = impl_->reclaimableCheck->isChecked();
    result.repairable = impl_->repairableCheck->isChecked();

    sanitizeUnitConfig(result);
    return result;
}

void UnitVisualForm::setModelCollisionSummary(const rme::Model& model) {
    if (impl_ == nullptr || impl_->collisionSummaryLabel == nullptr) return;

    QStringList lines;
    const CollisionVolume& unit = model.unitCollision;
    const QString unitType = toQString(collisionTypeDisplayName(unit));
    QString unitLine = QStringLiteral("Общая коллизия: ") + unitType;
    if (unit.enabled()) {
        unitLine += QStringLiteral(", масштабы ") + formatVec3(unit.scales) +
                    QStringLiteral(", смещения ") + formatVec3(unit.offsets);
    } else {
        unitLine += QStringLiteral(" (ключи collisionVolume* не экспортируются)");
    }
    lines << unitLine;

    const CollisionVolume& selection = model.selectionCollision;
    const QString selectionType = toQString(collisionTypeDisplayName(selection));
    QString selectionLine = QStringLiteral("Selection volume: ") + selectionType;
    if (selection.enabled()) {
        selectionLine += QStringLiteral(", масштабы ") + formatVec3(selection.scales) +
                         QStringLiteral(", смещения ") + formatVec3(selection.offsets);
    } else {
        selectionLine += QStringLiteral(" (ключи selectionVolume* не экспортируются)");
    }
    lines << selectionLine;

    lines << (QStringLiteral("usePieceCollisionVolumes = ") +
              (model.usePieceCollisionVolumes ? QStringLiteral("true") : QStringLiteral("false")));
    lines << (QStringLiteral("usePieceSelectionVolumes = ") +
              (model.usePieceSelectionVolumes ? QStringLiteral("true") : QStringLiteral("false")));

    const std::vector<PieceId> order = preorderPieces(model);
    size_t enabledCount = 0;
    for (PieceId id : order) {
        const Piece* piece = model.findPiece(id);
        if (piece != nullptr && piece->collision.enabled()) ++enabledCount;
    }
    lines << QStringLiteral("Коллизии частей: включено %1 из %2")
                 .arg(static_cast<qulonglong>(enabledCount))
                 .arg(static_cast<qulonglong>(order.size()));
    for (size_t i = 0; i < order.size(); ++i) {
        const Piece* piece = model.findPiece(order[i]);
        if (piece == nullptr) continue;
        const QString pieceName = piece->name.empty()
                                      ? QStringLiteral("#%1").arg(static_cast<qulonglong>(order[i]))
                                      : toQString(piece->name);
        const QString typeName = toQString(collisionTypeDisplayName(piece->collision));
        QString line = QStringLiteral("  %1. %2: %3")
                           .arg(static_cast<qulonglong>(i + 1))
                           .arg(pieceName, typeName);
        if (piece->collision.enabled()) {
            line += QStringLiteral(", масштабы ") + formatVec3(piece->collision.scales) +
                    QStringLiteral(", смещения ") + formatVec3(piece->collision.offsets);
        }
        lines << line;
    }
    impl_->collisionSummaryLabel->setText(lines.join(QLatin1Char('\n')));
}

void UnitVisualForm::setWarning(const QString& warning) {
    if (impl_ == nullptr || impl_->warningLabel == nullptr) return;
    const bool hasWarning = !warning.trimmed().isEmpty();
    impl_->warningActive = hasWarning;
    impl_->warningLabel->setText(warning);
    impl_->warningLabel->setVisible(hasWarning);
    impl_->applyEditableState();
}

void UnitVisualForm::setEditable(bool editable) {
    if (impl_ == nullptr) return;
    impl_->editable = editable;
    impl_->applyEditableState();
}

bool UnitVisualForm::isEditable() const {
    return impl_ != nullptr && impl_->editable && !impl_->warningActive;
}

} // namespace rme::ui
