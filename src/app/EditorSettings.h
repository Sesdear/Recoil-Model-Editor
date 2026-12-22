#pragma once

namespace rme::ui {

inline constexpr double kDefaultCameraFovDegrees = 45.0;
inline constexpr double kMinCameraFovDegrees = 10.0;
inline constexpr double kMaxCameraFovDegrees = 120.0;

/// Persistent editor-wide settings (move/rotation snap steps and camera controls).
struct EditorSettingsData {
    double standardMoveStep = 1.0;
    double fineMoveStep = 0.10;
    double rotationSnapStep = 1.0;
    double fineRotationSnapStep = 0.1;
    double cameraMovementSpeed = 10.0;
    double cameraMouseSensitivity = 0.35;
    double cameraSprintMultiplier = 2.0;
    double cameraPrecisionMultiplier = 0.25;
    bool cameraInvertY = false;
    double cameraFovDegrees = kDefaultCameraFovDegrees;
};

/// Returns settings with non-finite or non-positive numeric values replaced by defaults.
EditorSettingsData sanitizeEditorSettings(const EditorSettingsData& settings);

/// Loads settings from QSettings ("editor/*" and "camera/*" keys),
/// sanitizing invalid stored values back to defaults.
EditorSettingsData loadEditorSettings();

/// Sanitizes and stores settings in QSettings.
void saveEditorSettings(const EditorSettingsData& settings);

} // namespace rme::ui
