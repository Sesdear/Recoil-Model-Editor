#pragma once

#include "core/Model.h"

#include <QDialog>
#include <QString>

#include <cstdint>

class QCheckBox;
class QComboBox;
class QLineEdit;
class QPushButton;
class QSpinBox;

namespace rme::ui {

/// Values produced by CreateTextureDialog. The dialog never mutates the model;
/// the TexturePanel performs the (undoable) commit and asks for confirmation
/// when replaceExisting is true.
struct CreateTextureRequest {
    std::string name;
    int width = 256;
    int height = 256;
    std::string format = "png"; // "png" or "tga"
    bool rgba = true;
    uint8_t r = 128;
    uint8_t g = 128;
    uint8_t b = 128;
    uint8_t a = 255;
    /// 0 = do not assign, 1 = Texture1, 2 = Texture2.
    int assignSlot = 0;
    bool replaceExisting = false;
};

/// New-image dialog: name, size (standard presets or custom), format,
/// RGB/RGBA colour model, initial fill colour with 0..255 channel values and
/// optional assignment to one of the two S3O slots.
class CreateTextureDialog : public QDialog {
    Q_OBJECT
public:
    explicit CreateTextureDialog(const Model& model, QWidget* parent = nullptr);

    CreateTextureRequest request() const;

    // Test hooks / object names are set on the widgets themselves:
    // rmeCreateTextureName, rmeCreateTextureSizePreset, rmeCreateTextureWidth,
    // rmeCreateTextureHeight, rmeCreateTextureFormat, rmeCreateTextureRgba,
    // rmeCreateTextureR/G/B/A, rmeCreateTextureAssign, rmeCreateTextureColorButton.

private:
    void pickColor();
    void updateColorPreview();
    void updateSizeEnabled();
    void applySizePreset();
    void updateAlphaEnabled();
    void accept() override;

    const Model& model_;
    QLineEdit* nameEdit_ = nullptr;
    QComboBox* sizePreset_ = nullptr;
    QSpinBox* widthSpin_ = nullptr;
    QSpinBox* heightSpin_ = nullptr;
    QComboBox* formatCombo_ = nullptr;
    QCheckBox* rgbaCheck_ = nullptr;
    QPushButton* colorButton_ = nullptr;
    QSpinBox* rSpin_ = nullptr;
    QSpinBox* gSpin_ = nullptr;
    QSpinBox* bSpin_ = nullptr;
    QSpinBox* aSpin_ = nullptr;
    QComboBox* assignCombo_ = nullptr;
    QColor color_{128, 128, 128, 255};
    bool replaceExisting_ = false;
};

} // namespace rme::ui
