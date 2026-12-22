#pragma once

#include "materials/Texture.h"

#include <QWidget>

class QCheckBox;
class QComboBox;

namespace rme::ui {

/// Reusable editor for S3O texture export options (format, TGA depth, alpha,
/// RLE and whether conversion runs at all). Used by the package export dialog,
/// the standalone S3O export and the single-texture export.
class TextureExportOptionsWidget : public QWidget {
    Q_OBJECT
public:
    explicit TextureExportOptionsWidget(QWidget* parent = nullptr);

    void setOptions(const TextureExportOptions& options);
    TextureExportOptions options() const;

    void setConvertOnExport(bool convert);
    bool convertOnExport() const;

    /// Disables the format combo (e.g. when the target file extension already
    /// fixes the output format). The lock survives enable-state updates.
    void setFormatLocked(bool locked);
    bool formatLocked() const noexcept { return formatLocked_; }

    QComboBox* formatCombo() const noexcept { return formatCombo_; }
    QComboBox* colorDepthCombo() const noexcept { return colorDepthCombo_; }
    QCheckBox* preserveAlphaCheck() const noexcept { return preserveAlphaCheck_; }
    QCheckBox* rleCheck() const noexcept { return rleCheck_; }
    QCheckBox* convertOnExportCheck() const noexcept { return convertOnExportCheck_; }

signals:
    void changed();

private:
    void updateEnabledStates();

    QComboBox* formatCombo_ = nullptr;
    QComboBox* colorDepthCombo_ = nullptr;
    QCheckBox* preserveAlphaCheck_ = nullptr;
    QCheckBox* rleCheck_ = nullptr;
    QCheckBox* convertOnExportCheck_ = nullptr;
    bool formatLocked_ = false;
};

} // namespace rme::ui
