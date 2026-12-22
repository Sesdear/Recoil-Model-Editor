#include "app/ExportDialog.h"

#include "app/TextureExportOptionsWidget.h"
#include "app/Theme.h"

#include <QApplication>
#include <QCheckBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QDirIterator>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QPalette>
#include <QPushButton>
#include <QStandardPaths>
#include <QVBoxLayout>

namespace rme::ui {

namespace {

QString qs(const std::string& value) {
    return QString::fromUtf8(value.data(), static_cast<qsizetype>(value.size()));
}

std::string ss(const QString& value) {
    const QByteArray utf8 = value.toUtf8();
    return std::string(utf8.constData(), static_cast<size_t>(utf8.size()));
}

bool isDarkUi() {
    return QApplication::palette().color(QPalette::Window).lightness() < 128;
}

QStringList findExistingLuaFiles(const QString& directory, const QString& unitName, const QString& scriptName,
                                 const ExportSettings& base) {
    QStringList result;
    const QString trimmedDir = directory.trimmed();
    if (trimmedDir.isEmpty()) return result;
    const QString dirPath = QDir::cleanPath(trimmedDir);
    const QDir root(dirPath);
    if (!root.exists()) return result;

    auto addIfFile = [&](const QString& relative) {
        if (relative.isEmpty()) return;
        const QString clean = QDir::cleanPath(relative);
        if (QFileInfo(root.absoluteFilePath(clean)).isFile()) result << clean;
    };

    const QString unit = unitName.trimmed();
    const QString script = scriptName.trimmed().isEmpty() ? unit : scriptName.trimmed();
    if (!unit.isEmpty()) {
        addIfFile(base.unitDefRelativePath.empty() ? QStringLiteral("units/%1.lua").arg(unit)
                                                   : qs(base.unitDefRelativePath));
        addIfFile(base.collisionLuaRelativePath.empty()
                      ? QStringLiteral("scripts/generated/%1_collision.lua").arg(unit)
                      : qs(base.collisionLuaRelativePath));
    }
    if (!script.isEmpty()) {
        addIfFile(base.scriptRelativePath.empty() ? QStringLiteral("scripts/%1.lua").arg(script)
                                                  : qs(base.scriptRelativePath));
    }

    // Any other Lua files in the standard package script folders.
    const QStringList scriptDirs = {QStringLiteral("units"), QStringLiteral("scripts")};
    for (const QString& sub : scriptDirs) {
        const QString abs = root.absoluteFilePath(sub);
        if (!QFileInfo(abs).isDir()) continue;
        QDirIterator it(abs, QStringList{QStringLiteral("*.lua")}, QDir::Files, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            const QString file = QDir::cleanPath(it.next());
            result << root.relativeFilePath(file);
        }
    }

    // Custom relative paths stored in the model's export settings.
    const std::string customPaths[] = {base.unitDefRelativePath, base.scriptRelativePath,
                                       base.collisionLuaRelativePath};
    for (const std::string& custom : customPaths) {
        if (!custom.empty()) addIfFile(qs(custom));
    }

    result.removeDuplicates();
    result.sort(Qt::CaseInsensitive);
    return result;
}

} // namespace

ExportDialog::ExportDialog(const Model& model, QWidget* parent) : QDialog(parent), base_(model.exportSettings) {
    setObjectName(QStringLiteral("rmeExportDialog"));
    setWindowTitle(QStringLiteral("Экспорт полного пакета Recoil"));
    setModal(true);

    modelName_ = qs(model.name);
    if (modelName_.isEmpty()) modelName_ = QStringLiteral("unit");

    const QString defaultUnit = base_.unitName.empty() ? modelName_ : qs(base_.unitName);
    const QString defaultSide = base_.side.empty() ? QStringLiteral("ARM") : qs(base_.side);

    auto* rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(16, 14, 16, 14);
    rootLayout->setSpacing(10);

    auto* titleLabel = new QLabel(QStringLiteral("Экспорт полного пакета Recoil"), this);
    titleLabel->setProperty("rmeRole", QStringLiteral("title"));
    rootLayout->addWidget(titleLabel);

    auto* subtitleLabel = new QLabel(
        QStringLiteral("Модель: %1. В папке вывода будут созданы objects3d/, unittextures/, units/ и scripts/.")
            .arg(modelName_),
        this);
    subtitleLabel->setProperty("rmeRole", QStringLiteral("subtitle"));
    subtitleLabel->setWordWrap(true);
    rootLayout->addWidget(subtitleLabel);

    // --- Package parameters -------------------------------------------------
    auto* paramsBox = new QGroupBox(QStringLiteral("Параметры пакета"), this);
    auto* paramsForm = new QFormLayout(paramsBox);
    paramsForm->setContentsMargins(10, 10, 10, 10);
    paramsForm->setHorizontalSpacing(14);
    paramsForm->setVerticalSpacing(8);
    paramsForm->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);

    auto* outputRow = new QWidget(paramsBox);
    auto* outputLayout = new QHBoxLayout(outputRow);
    outputLayout->setContentsMargins(0, 0, 0, 0);
    outputLayout->setSpacing(6);
    outputDirEdit_ = new QLineEdit(outputRow);
    outputDirEdit_->setObjectName(QStringLiteral("rmeExportOutputDir"));
    outputDirEdit_->setText(qs(base_.outputDirectory));
    outputDirEdit_->setPlaceholderText(QStringLiteral("Выберите папку для сохранения пакета"));
    outputDirEdit_->setClearButtonEnabled(true);
    outputDirEdit_->setToolTip(QStringLiteral("Папка, в которой будут созданы objects3d/, unittextures/, units/ и scripts/."));
    browseButton_ = new QPushButton(QStringLiteral("Обзор..."), outputRow);
    browseButton_->setObjectName(QStringLiteral("rmeExportBrowse"));
    browseButton_->setAutoDefault(false);
    browseButton_->setDefault(false);
    browseButton_->setToolTip(QStringLiteral("Выбрать существующую папку"));
    outputLayout->addWidget(outputDirEdit_, 1);
    outputLayout->addWidget(browseButton_);
    paramsForm->addRow(QStringLiteral("Папка вывода:"), outputRow);

    unitNameEdit_ = new QLineEdit(defaultUnit, paramsBox);
    unitNameEdit_->setObjectName(QStringLiteral("rmeExportUnitName"));
    unitNameEdit_->setToolTip(QStringLiteral("Имя юнита: units/<unitName>.lua и scripts/generated/<unitName>_collision.lua."));
    paramsForm->addRow(QStringLiteral("Имя юнита (unitName):"), unitNameEdit_);

    sideEdit_ = new QLineEdit(defaultSide, paramsBox);
    sideEdit_->setObjectName(QStringLiteral("rmeExportSide"));
    sideEdit_->setPlaceholderText(QStringLiteral("ARM"));
    sideEdit_->setToolTip(QStringLiteral("Сторона юнита для UnitDef (например, ARM, COR, LEG)."));
    paramsForm->addRow(QStringLiteral("Сторона (side):"), sideEdit_);

    objectNameEdit_ = new QLineEdit(qs(base_.objectName), paramsBox);
    objectNameEdit_->setObjectName(QStringLiteral("rmeExportObjectName"));
    objectNameEdit_->setClearButtonEnabled(true);
    objectNameEdit_->setToolTip(QStringLiteral("Имя S3O-файла в objects3d/. Пусто — <unitName>.s3o."));
    paramsForm->addRow(QStringLiteral("Имя объекта (objectName):"), objectNameEdit_);

    scriptNameEdit_ = new QLineEdit(qs(base_.scriptName), paramsBox);
    scriptNameEdit_->setObjectName(QStringLiteral("rmeExportScriptName"));
    scriptNameEdit_->setClearButtonEnabled(true);
    scriptNameEdit_->setToolTip(QStringLiteral("Базовое имя Lua-скрипта юнита в scripts/. Пусто — <unitName>."));
    paramsForm->addRow(QStringLiteral("Имя скрипта (scriptName):"), scriptNameEdit_);
    rootLayout->addWidget(paramsBox);

    // --- Package contents ---------------------------------------------------
    auto* contentBox = new QGroupBox(QStringLiteral("Содержимое пакета"), this);
    auto* contentLayout = new QGridLayout(contentBox);
    contentLayout->setContentsMargins(10, 8, 10, 8);
    contentLayout->setHorizontalSpacing(18);
    contentLayout->setVerticalSpacing(6);

    exportTextures_ = new QCheckBox(QStringLiteral("Экспортировать текстуры"), contentBox);
    exportTextures_->setObjectName(QStringLiteral("rmeExportTextures"));
    exportTextures_->setChecked(base_.exportTextures);
    exportTextures_->setToolTip(QStringLiteral("Скопировать текстуры модели в unittextures/."));
    contentLayout->addWidget(exportTextures_, 0, 0);

    exportScripts_ = new QCheckBox(QStringLiteral("Экспортировать Lua-скрипты"), contentBox);
    exportScripts_->setObjectName(QStringLiteral("rmeExportScripts"));
    exportScripts_->setChecked(true);
    exportScripts_->setToolTip(QStringLiteral("Создать units/<unit>.lua, scripts/<unit>.lua и scripts/generated/<unit>_collision.lua."));
    contentLayout->addWidget(exportScripts_, 0, 1);

    exportCollisionLua_ = new QCheckBox(QStringLiteral("Collision Lua (scripts/generated/..._collision.lua)"), contentBox);
    exportCollisionLua_->setObjectName(QStringLiteral("rmeExportCollisionLua"));
    exportCollisionLua_->setChecked(base_.exportCollisionLua);
    exportCollisionLua_->setToolTip(QStringLiteral("Сгенерировать Lua-фрагмент с параметрами коллизий и selection volume."));
    contentLayout->addWidget(exportCollisionLua_, 1, 0);

    exportAnimationLua_ = new QCheckBox(QStringLiteral("Animation Lua"), contentBox);
    exportAnimationLua_->setObjectName(QStringLiteral("rmeExportAnimationLua"));
    exportAnimationLua_->setChecked(base_.exportAnimationLua);
    exportAnimationLua_->setToolTip(QStringLiteral("Сгенерировать Lua-скрипт анимаций (если в модели есть анимации)."));
    contentLayout->addWidget(exportAnimationLua_, 1, 1);
    rootLayout->addWidget(contentBox);

    // --- Texture export format ---------------------------------------------
    auto* textureBox = new QGroupBox(QStringLiteral("Формат текстур S3O"), this);
    auto* textureLayout = new QVBoxLayout(textureBox);
    textureLayout->setContentsMargins(10, 8, 10, 8);
    textureOptions_ = new TextureExportOptionsWidget(textureBox);
    textureOptions_->setObjectName(QStringLiteral("rmeTextureExportOptions"));
    TextureExportOptions baseOptions;
    baseOptions.format = base_.textureFormat;
    baseOptions.colorDepth = base_.textureColorDepth;
    baseOptions.preserveAlpha = base_.texturePreserveAlpha;
    baseOptions.rleCompression = base_.textureRleCompression;
    textureOptions_->setOptions(baseOptions);
    textureOptions_->setConvertOnExport(base_.textureConvertOnExport);
    textureLayout->addWidget(textureOptions_);
    rootLayout->addWidget(textureBox);

    // --- Overwrite protection ----------------------------------------------
    auto* overwriteBox = new QGroupBox(QStringLiteral("Перезапись существующих Lua-скриптов"), this);
    auto* overwriteLayout = new QVBoxLayout(overwriteBox);
    overwriteLayout->setContentsMargins(10, 8, 10, 8);
    overwriteLayout->setSpacing(6);

    overwriteWarningLabel_ = new QLabel(overwriteBox);
    overwriteWarningLabel_->setObjectName(QStringLiteral("rmeOverwriteWarning"));
    overwriteWarningLabel_->setProperty("rmeRole", QStringLiteral("warning"));
    overwriteWarningLabel_->setTextFormat(Qt::RichText);
    overwriteWarningLabel_->setWordWrap(true);
    overwriteWarningLabel_->setText(QStringLiteral(
        "<b>Перезапись существующих Lua-скриптов</b><br>"
        "Экспортёр не перезаписывает существующие Lua-файлы без явного подтверждения. "
        "Перезапись может уничтожить ручные изменения в units/ и scripts/."));
    overwriteLayout->addWidget(overwriteWarningLabel_);

    existingScriptsLabel_ = new QLabel(overwriteBox);
    existingScriptsLabel_->setObjectName(QStringLiteral("rmeExistingScriptsLabel"));
    existingScriptsLabel_->setProperty("rmeRole", QStringLiteral("hint"));
    existingScriptsLabel_->setWordWrap(true);
    existingScriptsLabel_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    overwriteLayout->addWidget(existingScriptsLabel_);

    overwriteScripts_ = new QCheckBox(QStringLiteral("Подтверждаю перезапись существующих Lua-скриптов"), overwriteBox);
    overwriteScripts_->setObjectName(QStringLiteral("rmeOverwriteScripts"));
    overwriteScripts_->setProperty("rmeRole", QStringLiteral("warning"));
    overwriteScripts_->setChecked(false);
    overwriteScripts_->setToolTip(QStringLiteral("Установите флажок, только если разрешаете экспортёру перезаписать существующие Lua-скрипты в папке вывода."));
    overwriteLayout->addWidget(overwriteScripts_);
    rootLayout->addWidget(overwriteBox);

    validationLabel_ = new QLabel(this);
    validationLabel_->setObjectName(QStringLiteral("rmeExportValidation"));
    validationLabel_->setProperty("rmeRole", QStringLiteral("error"));
    validationLabel_->setWordWrap(true);
    validationLabel_->setVisible(false);
    rootLayout->addWidget(validationLabel_);

    buttonBox_ = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    buttonBox_->setObjectName(QStringLiteral("rmeExportButtons"));
    if (QPushButton* okButton = buttonBox_->button(QDialogButtonBox::Ok)) {
        okButton->setText(QStringLiteral("Экспортировать"));
        okButton->setIcon(QIcon());
        okButton->setDefault(true);
    }
    if (QPushButton* cancelButton = buttonBox_->button(QDialogButtonBox::Cancel)) {
        cancelButton->setText(QStringLiteral("Отмена"));
        cancelButton->setIcon(QIcon());
    }
    connect(buttonBox_, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttonBox_, &QDialogButtonBox::rejected, this, &QDialog::reject);
    rootLayout->addWidget(buttonBox_);

    connect(browseButton_, &QPushButton::clicked, this, &ExportDialog::browseOutputDirectory);
    connect(outputDirEdit_, &QLineEdit::textChanged, this, &ExportDialog::refreshValidation);
    connect(unitNameEdit_, &QLineEdit::textChanged, this, &ExportDialog::refreshValidation);
    connect(scriptNameEdit_, &QLineEdit::textChanged, this, &ExportDialog::refreshValidation);
    connect(exportScripts_, &QCheckBox::toggled, this, &ExportDialog::refreshValidation);

    setMinimumWidth(620);
    refreshValidation();
}

void ExportDialog::browseOutputDirectory() {
    const QString current = outputDirEdit_->text().trimmed();
    QString start = current;
    if (start.isEmpty() || !QDir(start).exists()) {
        start = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    }
    if (start.isEmpty() || !QDir(start).exists()) start = QDir::homePath();
    const QString dir = QFileDialog::getExistingDirectory(
        this, QStringLiteral("Выбрать папку вывода пакета"), start,
        QFileDialog::ShowDirsOnly | QFileDialog::DontResolveSymlinks);
    if (!dir.isEmpty()) outputDirEdit_->setText(QDir::toNativeSeparators(QDir::cleanPath(dir)));
}

void ExportDialog::updateOverwriteControls() {
    const bool scriptsOn = exportScripts_->isChecked();
    exportCollisionLua_->setEnabled(scriptsOn);
    exportAnimationLua_->setEnabled(scriptsOn);
    overwriteScripts_->setEnabled(scriptsOn);
    overwriteWarningLabel_->setEnabled(scriptsOn);
    existingScriptsLabel_->setEnabled(scriptsOn);
}

void ExportDialog::scanExistingScripts() {
    const QString dir = outputDirEdit_->text().trimmed();
    const QString unit = unitNameEdit_->text().trimmed();
    const QString script = scriptNameEdit_->text().trimmed();
    const QStringList files = findExistingLuaFiles(dir, unit, script, base_);
    existingFiles_.clear();
    existingFiles_.reserve(static_cast<size_t>(files.size()));
    for (const QString& file : files) existingFiles_.push_back(ss(file));

    const ThemeColors colors = themeColors(isDarkUi());
    if (dir.isEmpty()) {
        existingScriptsLabel_->setText(QStringLiteral("Папка вывода не выбрана — существующие Lua-скрипты не проверялись."));
        return;
    }
    if (!QFileInfo(QDir::cleanPath(dir)).isDir()) {
        existingScriptsLabel_->setText(QStringLiteral("Папка вывода ещё не создана — существующих Lua-скриптов нет."));
        return;
    }
    if (files.isEmpty()) {
        existingScriptsLabel_->setText(QStringLiteral("Существующие Lua-файлы в папке вывода не обнаружены."));
        return;
    }

    constexpr int kMaxShown = 8;
    QStringList shown;
    const int count = static_cast<int>(files.size());
    for (int i = 0; i < count && i < kMaxShown; ++i) shown << files.at(i);
    QString names = shown.join(QStringLiteral(", "));
    if (count > kMaxShown) names += QStringLiteral(" … и ещё %1").arg(count - kMaxShown);
    existingScriptsLabel_->setText(
        QStringLiteral("<span style=\"color:%1; font-weight:600;\">В папке вывода найдены существующие Lua-файлы (%2): %3.</span>")
            .arg(colors.warning.name(), QString::number(count), names.toHtmlEscaped()));
}

void ExportDialog::refreshValidation() {
    const QString unit = unitNameEdit_->text().trimmed();
    objectNameEdit_->setPlaceholderText(unit.isEmpty() ? QStringLiteral("по умолчанию: <unitName>.s3o")
                                                       : QStringLiteral("по умолчанию: %1.s3o").arg(unit));
    scriptNameEdit_->setPlaceholderText(unit.isEmpty() ? QStringLiteral("по умолчанию: <unitName>")
                                                       : QStringLiteral("по умолчанию: %1").arg(unit));
    updateOverwriteControls();
    scanExistingScripts();

    QStringList problems;
    if (outputDirEdit_->text().trimmed().isEmpty()) problems << QStringLiteral("Укажите папку вывода пакета.");
    if (unit.isEmpty()) problems << QStringLiteral("Укажите имя юнита (unitName).");
    validationLabel_->setText(problems.join(QLatin1Char('\n')));
    validationLabel_->setVisible(!problems.isEmpty());
    if (QPushButton* okButton = buttonBox_->button(QDialogButtonBox::Ok)) {
        okButton->setEnabled(problems.isEmpty());
    }
}

void ExportDialog::accept() {
    refreshValidation();
    if (QPushButton* okButton = buttonBox_->button(QDialogButtonBox::Ok)) {
        if (!okButton->isEnabled()) return;
    }
    QDialog::accept();
}

ExportSettings ExportDialog::settings() const {
    ExportSettings s = base_;
    s.fullPackage = true;
    const QString dir = outputDirEdit_->text().trimmed();
    s.outputDirectory = dir.isEmpty() ? std::string{} : ss(QDir::cleanPath(dir));
    s.unitName = ss(unitNameEdit_->text().trimmed());
    const QString side = sideEdit_->text().trimmed();
    s.side = side.isEmpty() ? std::string("ARM") : ss(side);
    s.objectName = ss(objectNameEdit_->text().trimmed());
    s.scriptName = ss(scriptNameEdit_->text().trimmed());
    s.exportTextures = exportTextures_->isChecked();
    if (textureOptions_) {
        const TextureExportOptions textureOptions = textureOptions_->options();
        s.textureFormat = textureOptions.format;
        s.textureColorDepth = textureOptions.colorDepth;
        s.texturePreserveAlpha = textureOptions.preserveAlpha;
        s.textureRleCompression = textureOptions.rleCompression;
        s.textureConvertOnExport = textureOptions_->convertOnExport();
    }
    s.exportCollisionLua = exportScripts_->isChecked() && exportCollisionLua_->isChecked();
    s.exportAnimationLua = exportScripts_->isChecked() && exportAnimationLua_->isChecked();
    s.useExistingScripts = exportScripts_->isChecked() && !overwriteExistingScripts();
    return s;
}

bool ExportDialog::exportScripts() const {
    return exportScripts_->isChecked();
}

bool ExportDialog::overwriteExistingScripts() const {
    return exportScripts_->isChecked() && overwriteScripts_->isChecked();
}

} // namespace rme::ui
