#pragma once

#include "core/Model.h"

#include <QDialog>
#include <QString>

#include <string>
#include <vector>

class QCheckBox;
class QDialogButtonBox;
class QLabel;
class QLineEdit;
class QPushButton;

namespace rme::ui {

class TextureExportOptionsWidget;

/// Modal dialog collecting full Recoil package export settings (output folder,
/// unit/object/script names, package contents and explicit overwrite consent).
class ExportDialog : public QDialog {
    Q_OBJECT
public:
    explicit ExportDialog(const Model& model, QWidget* parent = nullptr);

    /// Export settings edited in the dialog (fullPackage is always true).
    ExportSettings settings() const;
    bool exportScripts() const;
    /// True only when scripts are exported and the user explicitly confirmed
    /// overwriting existing Lua scripts.
    bool overwriteExistingScripts() const;
    /// Existing *.lua files discovered in the output folder (relative paths).
    const std::vector<std::string>& existingLuaFiles() const noexcept { return existingFiles_; }

public slots:
    void accept() override;

private slots:
    void browseOutputDirectory();
    void refreshValidation();

private:
    void scanExistingScripts();
    void updateOverwriteControls();

    ExportSettings base_;
    QString modelName_;
    QLineEdit* outputDirEdit_ = nullptr;
    QLineEdit* unitNameEdit_ = nullptr;
    QLineEdit* sideEdit_ = nullptr;
    QLineEdit* objectNameEdit_ = nullptr;
    QLineEdit* scriptNameEdit_ = nullptr;
    QCheckBox* exportTextures_ = nullptr;
    QCheckBox* exportScripts_ = nullptr;
    QCheckBox* exportCollisionLua_ = nullptr;
    QCheckBox* exportAnimationLua_ = nullptr;
    QCheckBox* overwriteScripts_ = nullptr;
    TextureExportOptionsWidget* textureOptions_ = nullptr;
    QLabel* existingScriptsLabel_ = nullptr;
    QLabel* overwriteWarningLabel_ = nullptr;
    QLabel* validationLabel_ = nullptr;
    QPushButton* browseButton_ = nullptr;
    QDialogButtonBox* buttonBox_ = nullptr;
    std::vector<std::string> existingFiles_;
};

} // namespace rme::ui
