#include "app/SettingsDialog.h"

#include <QCheckBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QPushButton>
#include <QVBoxLayout>

namespace rme::ui {

SettingsDialog::SettingsDialog(QWidget* parent) : SettingsDialog(EditorSettingsData{}, parent) {}

SettingsDialog::SettingsDialog(const EditorSettingsData& settings, QWidget* parent) : QDialog(parent) {
    setObjectName(QStringLiteral("rmeSettingsDialog"));
    setWindowTitle(QStringLiteral("Настройки редактора"));
    setModal(true);

    auto* rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(16, 14, 16, 14);
    rootLayout->setSpacing(10);

    auto* formHost = new QWidget(this);
    auto* form = new QFormLayout(formHost);
    form->setContentsMargins(0, 0, 0, 0);
    form->setSpacing(8);
    form->setHorizontalSpacing(12);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);

    standardMoveStepSpin_ = new QDoubleSpinBox(formHost);
    standardMoveStepSpin_->setObjectName(QStringLiteral("rmeStandardMoveStepSpin"));
    standardMoveStepSpin_->setDecimals(3);
    standardMoveStepSpin_->setRange(0.01, 1000.0);
    standardMoveStepSpin_->setSingleStep(0.1);
    standardMoveStepSpin_->setKeyboardTracking(false);
    standardMoveStepSpin_->setAccelerated(true);
    standardMoveStepSpin_->setToolTip(QStringLiteral(
        "Стандартный шаг перемещения в единицах модели при удержании Ctrl. "
        "Допустимый диапазон: 0.01–1000."));
    form->addRow(QStringLiteral("Стандартный шаг перемещения (Ctrl):"), standardMoveStepSpin_);

    fineMoveStepSpin_ = new QDoubleSpinBox(formHost);
    fineMoveStepSpin_->setObjectName(QStringLiteral("rmeFineMoveStepSpin"));
    fineMoveStepSpin_->setDecimals(3);
    fineMoveStepSpin_->setRange(0.001, 100.0);
    fineMoveStepSpin_->setSingleStep(0.01);
    fineMoveStepSpin_->setKeyboardTracking(false);
    fineMoveStepSpin_->setAccelerated(true);
    fineMoveStepSpin_->setToolTip(QStringLiteral(
        "Точный шаг перемещения в единицах модели при удержании Shift "
        "(Shift имеет приоритет над Ctrl). Допустимый диапазон: 0.001–100."));
    form->addRow(QStringLiteral("Точный шаг перемещения (Shift):"), fineMoveStepSpin_);

    rotationSnapStepSpin_ = new QDoubleSpinBox(formHost);
    rotationSnapStepSpin_->setObjectName(QStringLiteral("rmeRotationSnapStepSpin"));
    rotationSnapStepSpin_->setDecimals(3);
    rotationSnapStepSpin_->setRange(0.01, 360.0);
    rotationSnapStepSpin_->setSingleStep(0.1);
    rotationSnapStepSpin_->setKeyboardTracking(false);
    rotationSnapStepSpin_->setAccelerated(true);
    rotationSnapStepSpin_->setToolTip(QStringLiteral(
        "Стандартный шаг привязки поворота в градусах при удержании Ctrl. "
        "Допустимый диапазон: 0.01–360°."));
    form->addRow(QStringLiteral("Rotation Snap Step (°):"), rotationSnapStepSpin_);

    fineRotationSnapStepSpin_ = new QDoubleSpinBox(formHost);
    fineRotationSnapStepSpin_->setObjectName(QStringLiteral("rmeFineRotationSnapStepSpin"));
    fineRotationSnapStepSpin_->setDecimals(3);
    fineRotationSnapStepSpin_->setRange(0.001, 360.0);
    fineRotationSnapStepSpin_->setSingleStep(0.01);
    fineRotationSnapStepSpin_->setKeyboardTracking(false);
    fineRotationSnapStepSpin_->setAccelerated(true);
    fineRotationSnapStepSpin_->setToolTip(QStringLiteral(
        "Точный шаг привязки поворота в градусах при удержании Shift "
        "(Shift имеет приоритет над Ctrl). Допустимый диапазон: 0.001–360°."));
    form->addRow(QStringLiteral("Fine Rotation Snap Step (°):"), fineRotationSnapStepSpin_);

    rootLayout->addWidget(formHost);

    auto* cameraGroup = new QGroupBox(QStringLiteral("Камера (FPS Navigation)"), this);
    auto* cameraForm = new QFormLayout(cameraGroup);
    cameraForm->setContentsMargins(12, 10, 12, 10);
    cameraForm->setSpacing(8);
    cameraForm->setHorizontalSpacing(12);
    cameraForm->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);

    cameraMovementSpeedSpin_ = new QDoubleSpinBox(cameraGroup);
    cameraMovementSpeedSpin_->setObjectName(QStringLiteral("rmeCameraMovementSpeedSpin"));
    cameraMovementSpeedSpin_->setDecimals(3);
    cameraMovementSpeedSpin_->setRange(0.01, 10000.0);
    cameraMovementSpeedSpin_->setSingleStep(0.1);
    cameraMovementSpeedSpin_->setKeyboardTracking(false);
    cameraMovementSpeedSpin_->setAccelerated(true);
    cameraMovementSpeedSpin_->setToolTip(QStringLiteral(
        "Скорость свободного полёта камеры в единицах мира в секунду. "
        "Shift — ускорение, Ctrl — замедление. Допустимый диапазон: 0.01–10000."));
    cameraForm->addRow(QStringLiteral("Movement Speed"), cameraMovementSpeedSpin_);

    cameraMouseSensitivitySpin_ = new QDoubleSpinBox(cameraGroup);
    cameraMouseSensitivitySpin_->setObjectName(QStringLiteral("rmeCameraMouseSensitivitySpin"));
    cameraMouseSensitivitySpin_->setDecimals(4);
    cameraMouseSensitivitySpin_->setRange(0.001, 10.0);
    cameraMouseSensitivitySpin_->setSingleStep(0.01);
    cameraMouseSensitivitySpin_->setKeyboardTracking(false);
    cameraMouseSensitivitySpin_->setAccelerated(true);
    cameraMouseSensitivitySpin_->setToolTip(QStringLiteral(
        "Чувствительность мыши при вращении камеры в градусах на пиксель. "
        "Допустимый диапазон: 0.001–10."));
    cameraForm->addRow(QStringLiteral("Mouse Sensitivity"), cameraMouseSensitivitySpin_);

    cameraSprintMultiplierSpin_ = new QDoubleSpinBox(cameraGroup);
    cameraSprintMultiplierSpin_->setObjectName(QStringLiteral("rmeCameraSprintMultiplierSpin"));
    cameraSprintMultiplierSpin_->setDecimals(3);
    cameraSprintMultiplierSpin_->setRange(1.0, 100.0);
    cameraSprintMultiplierSpin_->setSingleStep(0.1);
    cameraSprintMultiplierSpin_->setKeyboardTracking(false);
    cameraSprintMultiplierSpin_->setAccelerated(true);
    cameraSprintMultiplierSpin_->setToolTip(QStringLiteral(
        "Множитель скорости камеры при удержании Shift (ускорение). "
        "Допустимый диапазон: 1–100."));
    cameraForm->addRow(QStringLiteral("Sprint Multiplier"), cameraSprintMultiplierSpin_);

    cameraPrecisionMultiplierSpin_ = new QDoubleSpinBox(cameraGroup);
    cameraPrecisionMultiplierSpin_->setObjectName(
        QStringLiteral("rmeCameraPrecisionMultiplierSpin"));
    cameraPrecisionMultiplierSpin_->setDecimals(3);
    cameraPrecisionMultiplierSpin_->setRange(0.01, 1.0);
    cameraPrecisionMultiplierSpin_->setSingleStep(0.05);
    cameraPrecisionMultiplierSpin_->setKeyboardTracking(false);
    cameraPrecisionMultiplierSpin_->setAccelerated(true);
    cameraPrecisionMultiplierSpin_->setToolTip(QStringLiteral(
        "Множитель скорости камеры при удержании Ctrl (замедление). "
        "Допустимый диапазон: 0.01–1."));
    cameraForm->addRow(QStringLiteral("Precision Multiplier"), cameraPrecisionMultiplierSpin_);

    cameraInvertYCheck_ = new QCheckBox(QStringLiteral("Invert Y"), cameraGroup);
    cameraInvertYCheck_->setObjectName(QStringLiteral("rmeCameraInvertYCheck"));
    cameraInvertYCheck_->setToolTip(QStringLiteral(
        "Инвертирует вертикальное вращение камеры: движение мыши вверх опускает взгляд вниз."));
    cameraForm->addRow(QString(), cameraInvertYCheck_);

    cameraFovSpin_ = new QDoubleSpinBox(cameraGroup);
    cameraFovSpin_->setObjectName(QStringLiteral("rmeCameraFovSpin"));
    cameraFovSpin_->setDecimals(1);
    cameraFovSpin_->setRange(kMinCameraFovDegrees, kMaxCameraFovDegrees);
    cameraFovSpin_->setSingleStep(1.0);
    cameraFovSpin_->setKeyboardTracking(false);
    cameraFovSpin_->setAccelerated(true);
    cameraFovSpin_->setToolTip(QStringLiteral(
        "Вертикальный угол обзора перспективной камеры в градусах. По умолчанию 45°. "
        "Допустимый диапазон: 10–120°."));
    cameraForm->addRow(QStringLiteral("Field of View (FOV, °)"), cameraFovSpin_);

    rootLayout->addWidget(cameraGroup);
    rootLayout->addStretch(1);

    auto* buttonBox = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    buttonBox->setObjectName(QStringLiteral("rmeSettingsButtons"));
    if (QPushButton* okButton = buttonBox->button(QDialogButtonBox::Ok)) {
        okButton->setObjectName(QStringLiteral("rmeSettingsOk"));
        okButton->setText(QStringLiteral("Сохранить"));
        okButton->setDefault(true);
    }
    if (QPushButton* cancelButton = buttonBox->button(QDialogButtonBox::Cancel)) {
        cancelButton->setObjectName(QStringLiteral("rmeSettingsCancel"));
        cancelButton->setText(QStringLiteral("Отмена"));
    }
    connect(buttonBox, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttonBox, &QDialogButtonBox::rejected, this, &QDialog::reject);
    rootLayout->addWidget(buttonBox);

    setSettings(settings);
    setMinimumWidth(480);
}

EditorSettingsData SettingsDialog::settings() const {
    EditorSettingsData data;
    data.standardMoveStep = standardMoveStepSpin_->value();
    data.fineMoveStep = fineMoveStepSpin_->value();
    data.rotationSnapStep = rotationSnapStepSpin_->value();
    data.fineRotationSnapStep = fineRotationSnapStepSpin_->value();
    data.cameraMovementSpeed = cameraMovementSpeedSpin_->value();
    data.cameraMouseSensitivity = cameraMouseSensitivitySpin_->value();
    data.cameraSprintMultiplier = cameraSprintMultiplierSpin_->value();
    data.cameraPrecisionMultiplier = cameraPrecisionMultiplierSpin_->value();
    data.cameraInvertY = cameraInvertYCheck_->isChecked();
    data.cameraFovDegrees = cameraFovSpin_->value();
    return data;
}

void SettingsDialog::setSettings(const EditorSettingsData& settings) {
    const EditorSettingsData sanitized = sanitizeEditorSettings(settings);
    standardMoveStepSpin_->setValue(sanitized.standardMoveStep);
    fineMoveStepSpin_->setValue(sanitized.fineMoveStep);
    rotationSnapStepSpin_->setValue(sanitized.rotationSnapStep);
    fineRotationSnapStepSpin_->setValue(sanitized.fineRotationSnapStep);
    cameraMovementSpeedSpin_->setValue(sanitized.cameraMovementSpeed);
    cameraMouseSensitivitySpin_->setValue(sanitized.cameraMouseSensitivity);
    cameraSprintMultiplierSpin_->setValue(sanitized.cameraSprintMultiplier);
    cameraPrecisionMultiplierSpin_->setValue(sanitized.cameraPrecisionMultiplier);
    cameraInvertYCheck_->setChecked(sanitized.cameraInvertY);
    cameraFovSpin_->setValue(sanitized.cameraFovDegrees);
}

} // namespace rme::ui
