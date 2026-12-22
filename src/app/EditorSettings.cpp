#include "app/EditorSettings.h"

#include <QSettings>
#include <QString>
#include <QVariant>

#include <algorithm>
#include <cmath>

namespace rme::ui {

namespace {

double sanitizeStep(double value, double fallback) {
    return (std::isfinite(value) && value > 0.0) ? value : fallback;
}

double sanitizeFov(double value, double fallback) {
    if (!std::isfinite(value) || value <= 0.0) return fallback;
    return std::clamp(value, kMinCameraFovDegrees, kMaxCameraFovDegrees);
}

} // namespace

EditorSettingsData sanitizeEditorSettings(const EditorSettingsData& settings) {
    const EditorSettingsData defaults;
    EditorSettingsData result;
    result.standardMoveStep = sanitizeStep(settings.standardMoveStep, defaults.standardMoveStep);
    result.fineMoveStep = sanitizeStep(settings.fineMoveStep, defaults.fineMoveStep);
    result.rotationSnapStep =
        sanitizeStep(settings.rotationSnapStep, defaults.rotationSnapStep);
    result.fineRotationSnapStep =
        sanitizeStep(settings.fineRotationSnapStep, defaults.fineRotationSnapStep);
    result.cameraMovementSpeed =
        sanitizeStep(settings.cameraMovementSpeed, defaults.cameraMovementSpeed);
    result.cameraMouseSensitivity =
        sanitizeStep(settings.cameraMouseSensitivity, defaults.cameraMouseSensitivity);
    result.cameraSprintMultiplier =
        sanitizeStep(settings.cameraSprintMultiplier, defaults.cameraSprintMultiplier);
    result.cameraPrecisionMultiplier =
        sanitizeStep(settings.cameraPrecisionMultiplier, defaults.cameraPrecisionMultiplier);
    result.cameraInvertY = settings.cameraInvertY;
    result.cameraFovDegrees = sanitizeFov(settings.cameraFovDegrees, defaults.cameraFovDegrees);
    return result;
}

EditorSettingsData loadEditorSettings() {
    const EditorSettingsData defaults;
    QSettings settings;
    EditorSettingsData data;
    data.standardMoveStep =
        settings.value(QStringLiteral("editor/standardMoveStep"), defaults.standardMoveStep).toDouble();
    data.fineMoveStep =
        settings.value(QStringLiteral("editor/fineMoveStep"), defaults.fineMoveStep).toDouble();
    data.rotationSnapStep =
        settings.value(QStringLiteral("editor/rotationSnapStep"), defaults.rotationSnapStep)
            .toDouble();
    data.fineRotationSnapStep =
        settings.value(QStringLiteral("editor/fineRotationSnapStep"), defaults.fineRotationSnapStep)
            .toDouble();
    data.cameraMovementSpeed =
        settings.value(QStringLiteral("camera/movementSpeed"), defaults.cameraMovementSpeed).toDouble();
    data.cameraMouseSensitivity =
        settings.value(QStringLiteral("camera/mouseSensitivity"), defaults.cameraMouseSensitivity)
            .toDouble();
    data.cameraSprintMultiplier =
        settings.value(QStringLiteral("camera/sprintMultiplier"), defaults.cameraSprintMultiplier)
            .toDouble();
    data.cameraPrecisionMultiplier =
        settings.value(QStringLiteral("camera/precisionMultiplier"),
                       defaults.cameraPrecisionMultiplier)
            .toDouble();
    data.cameraInvertY =
        settings.value(QStringLiteral("camera/invertY"), defaults.cameraInvertY).toBool();
    data.cameraFovDegrees =
        settings.value(QStringLiteral("camera/fovDegrees"), defaults.cameraFovDegrees).toDouble();
    return sanitizeEditorSettings(data);
}

void saveEditorSettings(const EditorSettingsData& settings) {
    const EditorSettingsData data = sanitizeEditorSettings(settings);
    QSettings store;
    store.setValue(QStringLiteral("editor/standardMoveStep"), data.standardMoveStep);
    store.setValue(QStringLiteral("editor/fineMoveStep"), data.fineMoveStep);
    store.setValue(QStringLiteral("editor/rotationSnapStep"), data.rotationSnapStep);
    store.setValue(QStringLiteral("editor/fineRotationSnapStep"), data.fineRotationSnapStep);
    store.setValue(QStringLiteral("camera/movementSpeed"), data.cameraMovementSpeed);
    store.setValue(QStringLiteral("camera/mouseSensitivity"), data.cameraMouseSensitivity);
    store.setValue(QStringLiteral("camera/sprintMultiplier"), data.cameraSprintMultiplier);
    store.setValue(QStringLiteral("camera/precisionMultiplier"), data.cameraPrecisionMultiplier);
    store.setValue(QStringLiteral("camera/invertY"), data.cameraInvertY);
    store.setValue(QStringLiteral("camera/fovDegrees"), data.cameraFovDegrees);
}

} // namespace rme::ui
