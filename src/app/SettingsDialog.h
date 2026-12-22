#pragma once

#include "app/EditorSettings.h"

#include <QDialog>

class QCheckBox;
class QDoubleSpinBox;

namespace rme::ui {

/// Dialog for editor step, rotation-snap and FPS camera settings. Does not call exec() itself.
class SettingsDialog : public QDialog {
    Q_OBJECT
public:
    explicit SettingsDialog(QWidget* parent = nullptr);
    explicit SettingsDialog(const EditorSettingsData& settings, QWidget* parent = nullptr);

    EditorSettingsData settings() const;
    void setSettings(const EditorSettingsData& settings);

private:
    QDoubleSpinBox* standardMoveStepSpin_ = nullptr;
    QDoubleSpinBox* fineMoveStepSpin_ = nullptr;
    QDoubleSpinBox* rotationSnapStepSpin_ = nullptr;
    QDoubleSpinBox* fineRotationSnapStepSpin_ = nullptr;
    QDoubleSpinBox* cameraMovementSpeedSpin_ = nullptr;
    QDoubleSpinBox* cameraMouseSensitivitySpin_ = nullptr;
    QDoubleSpinBox* cameraSprintMultiplierSpin_ = nullptr;
    QDoubleSpinBox* cameraPrecisionMultiplierSpin_ = nullptr;
    QCheckBox* cameraInvertYCheck_ = nullptr;
    QDoubleSpinBox* cameraFovSpin_ = nullptr;
};

} // namespace rme::ui
