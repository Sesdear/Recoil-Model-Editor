#include "app/UnitExportDialog.h"

#include "core/Model.h"
#include "exporters/ExportUtils.h"
#include "scripting/ScriptTypes.h"

#include <QAbstractItemView>
#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QStandardPaths>
#include <QStringList>
#include <QVBoxLayout>
#include <QWidget>

#include <string>
#include <utility>
#include <vector>

namespace rme::ui {

namespace {

QString qs(const std::string& value) {
    return QString::fromUtf8(value.data(), static_cast<qsizetype>(value.size()));
}

std::string ss(const QString& value) {
    const QByteArray utf8 = value.toUtf8();
    return std::string(utf8.constData(), static_cast<size_t>(utf8.size()));
}

} // namespace

struct UnitExportDialog::Impl {
    UnitExportDialog* dialog = nullptr;
    Model model;
    ScriptingState scripting;

    QLineEdit* displayNameEdit = nullptr;
    QLineEdit* internalIdEdit = nullptr;
    QLineEdit* dirEdit = nullptr;
    QPushButton* browseButton = nullptr;

    QCheckBox* exportModelCheck = nullptr;
    QCheckBox* exportTexturesCheck = nullptr;
    QCheckBox* exportScriptsCheck = nullptr;
    QCheckBox* createDirsCheck = nullptr;
    QCheckBox* backupsCheck = nullptr;

    QGroupBox* categoryGroup = nullptr;
    std::vector<std::pair<ScriptFileKind, QCheckBox*>> categoryChecks;

    QLabel* layoutHintLabel = nullptr;
    QListWidget* filesList = nullptr;
    QLabel* planWarningLabel = nullptr;
    QLabel* validationLabel = nullptr;
    QDialogButtonBox* buttonBox = nullptr;

    UnitExportPlan lastPlan;
    bool lastPlanOk = false;
    bool refreshing = false;

    void buildUi();
    void refreshPlan();
    void browseDirectory();
    UnitExportOptions currentOptions() const;
    QPushButton* okButton() const;
};

QPushButton* UnitExportDialog::Impl::okButton() const {
    return buttonBox != nullptr ? buttonBox->button(QDialogButtonBox::Ok) : nullptr;
}

void UnitExportDialog::Impl::buildUi() {
    Model effectiveModel = model;
    effectiveModel.scripting = scripting;
    const UnitConfig config = effectiveUnitConfig(effectiveModel);
    std::string defaultInternal = export_detail::trimCopy(config.internalName);
    if (defaultInternal.empty()) defaultInternal = effectiveUnitId(effectiveModel);
    if (defaultInternal.empty()) defaultInternal = "unit";
    std::string defaultDisplay = export_detail::trimCopy(config.displayName);
    if (defaultDisplay.empty()) defaultDisplay = effectiveUnitDisplayName(effectiveModel);
    if (defaultDisplay.empty()) defaultDisplay = defaultInternal;

    auto* rootLayout = new QVBoxLayout(dialog);
    rootLayout->setContentsMargins(16, 14, 16, 14);
    rootLayout->setSpacing(10);

    auto* titleLabel = new QLabel(QStringLiteral("Генерация полного пакета юнита"), dialog);
    titleLabel->setObjectName(QStringLiteral("rmeUnitExportTitle"));
    titleLabel->setProperty("rmeRole", QStringLiteral("title"));
    rootLayout->addWidget(titleLabel);

    auto* subtitleLabel = new QLabel(
        QStringLiteral("Модель: %1. Будет построен план экспорта S3O-модели, текстур и Lua-скриптов "
                       "в структуре игрового проекта Recoil.")
            .arg(qs(model.name.empty() ? std::string("unit") : model.name)),
        dialog);
    subtitleLabel->setObjectName(QStringLiteral("rmeUnitExportSubtitle"));
    subtitleLabel->setProperty("rmeRole", QStringLiteral("subtitle"));
    subtitleLabel->setWordWrap(true);
    rootLayout->addWidget(subtitleLabel);

    // --- Unit and target project parameters -------------------------------
    auto* paramsBox = new QGroupBox(QStringLiteral("Параметры юнита и проекта"), dialog);
    paramsBox->setObjectName(QStringLiteral("rmeUnitExportParamsGroup"));
    auto* paramsForm = new QFormLayout(paramsBox);
    paramsForm->setContentsMargins(10, 10, 10, 10);
    paramsForm->setHorizontalSpacing(14);
    paramsForm->setVerticalSpacing(8);
    paramsForm->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);

    displayNameEdit = new QLineEdit(qs(defaultDisplay), paramsBox);
    displayNameEdit->setObjectName(QStringLiteral("rmeUnitExportDisplayNameEdit"));
    displayNameEdit->setClearButtonEnabled(true);
    displayNameEdit->setToolTip(
        QStringLiteral("Отображаемое название юнита (displayName/humanName в UnitDef)."));
    paramsForm->addRow(QStringLiteral("Название юнита:"), displayNameEdit);

    internalIdEdit = new QLineEdit(qs(defaultInternal), paramsBox);
    internalIdEdit->setObjectName(QStringLiteral("rmeUnitExportInternalIdEdit"));
    internalIdEdit->setClearButtonEnabled(true);
    internalIdEdit->setToolTip(
        QStringLiteral("Внутренний идентификатор юнита (internalName); используется в именах "
                       "файлов units/, scripts/, objects3d/ и weapons/."));
    paramsForm->addRow(QStringLiteral("Внутренний идентификатор:"), internalIdEdit);

    auto* dirRow = new QWidget(paramsBox);
    auto* dirLayout = new QHBoxLayout(dirRow);
    dirLayout->setContentsMargins(0, 0, 0, 0);
    dirLayout->setSpacing(6);
    dirEdit = new QLineEdit(qs(scripting.generator.targetGameDirectory), dirRow);
    dirEdit->setObjectName(QStringLiteral("rmeUnitExportDirEdit"));
    dirEdit->setClearButtonEnabled(true);
    dirEdit->setPlaceholderText(QStringLiteral("Выберите директорию проекта игры Recoil"));
    dirEdit->setToolTip(
        QStringLiteral("Корневой каталог проекта игры Recoil (содержит units/, scripts/, "
                       "objects3d/, unittextures/ и т.д.)."));
    browseButton = new QPushButton(QStringLiteral("Обзор..."), dirRow);
    browseButton->setObjectName(QStringLiteral("rmeUnitExportBrowseButton"));
    browseButton->setAutoDefault(false);
    browseButton->setDefault(false);
    browseButton->setToolTip(QStringLiteral("Выбрать существующую директорию проекта игры"));
    dirLayout->addWidget(dirEdit, 1);
    dirLayout->addWidget(browseButton);
    paramsForm->addRow(QStringLiteral("Директория проекта игры:"), dirRow);
    rootLayout->addWidget(paramsBox);

    // --- Package contents --------------------------------------------------
    auto* contentsBox = new QGroupBox(QStringLiteral("Состав пакета"), dialog);
    contentsBox->setObjectName(QStringLiteral("rmeUnitExportContentsGroup"));
    auto* contentsLayout = new QGridLayout(contentsBox);
    contentsLayout->setContentsMargins(10, 8, 10, 8);
    contentsLayout->setHorizontalSpacing(18);
    contentsLayout->setVerticalSpacing(6);

    exportModelCheck = new QCheckBox(QStringLiteral("Экспортировать модель (S3O)"), contentsBox);
    exportModelCheck->setObjectName(QStringLiteral("rmeUnitExportModelCheckBox"));
    exportModelCheck->setChecked(scripting.generator.exportModel);
    exportModelCheck->setToolTip(QStringLiteral("Записать S3O-модель в objects3d/."));
    contentsLayout->addWidget(exportModelCheck, 0, 0);

    exportTexturesCheck = new QCheckBox(QStringLiteral("Экспортировать текстуры"), contentsBox);
    exportTexturesCheck->setObjectName(QStringLiteral("rmeUnitExportTexturesCheckBox"));
    exportTexturesCheck->setChecked(scripting.generator.exportTextures);
    exportTexturesCheck->setToolTip(QStringLiteral("Записать текстуры модели в unittextures/."));
    contentsLayout->addWidget(exportTexturesCheck, 0, 1);

    exportScriptsCheck = new QCheckBox(QStringLiteral("Экспортировать Lua-скрипты"), contentsBox);
    exportScriptsCheck->setObjectName(QStringLiteral("rmeUnitExportScriptsCheckBox"));
    exportScriptsCheck->setChecked(scripting.generator.exportScripts);
    exportScriptsCheck->setToolTip(
        QStringLiteral("Записать Lua-скрипты рабочего пространства и отсутствующие категории."));
    contentsLayout->addWidget(exportScriptsCheck, 1, 0);

    createDirsCheck = new QCheckBox(QStringLiteral("Создавать отсутствующие каталоги"), contentsBox);
    createDirsCheck->setObjectName(QStringLiteral("rmeUnitExportCreateDirsCheckBox"));
    createDirsCheck->setChecked(scripting.generator.createDirectories);
    createDirsCheck->setToolTip(
        QStringLiteral("Создавать отсутствующие каталоги (units/, scripts/, objects3d/ и др.) "
                       "при экспорте."));
    contentsLayout->addWidget(createDirsCheck, 1, 1);

    backupsCheck = new QCheckBox(
        QStringLiteral("Создавать резервные копии перезаписываемых файлов"), contentsBox);
    backupsCheck->setObjectName(QStringLiteral("rmeUnitExportBackupsCheckBox"));
    backupsCheck->setChecked(scripting.generator.backupOverwritten);
    backupsCheck->setToolTip(
        QStringLiteral("Сохранять старые версии изменяемых файлов в .rme_backups/."));
    contentsLayout->addWidget(backupsCheck, 2, 0, 1, 2);
    rootLayout->addWidget(contentsBox);

    // --- Script categories -------------------------------------------------
    categoryGroup = new QGroupBox(QStringLiteral("Категории Lua-скриптов"), dialog);
    categoryGroup->setObjectName(QStringLiteral("rmeUnitExportCategoriesGroup"));
    auto* categoryLayout = new QGridLayout(categoryGroup);
    categoryLayout->setContentsMargins(10, 8, 10, 8);
    categoryLayout->setHorizontalSpacing(18);
    categoryLayout->setVerticalSpacing(6);

    int categoryIndex = 0;
    for (ScriptFileKind kind : allScriptFileKinds()) {
        auto* check = new QCheckBox(qs(scriptFileKindLabelRu(kind)), categoryGroup);
        check->setObjectName(QStringLiteral("rmeUnitExportCategory_%1")
                                .arg(qs(scriptFileKindKey(kind))));
        check->setChecked(true);
        check->setToolTip(qs(scriptFileKindLabelRu(kind)));
        categoryChecks.emplace_back(kind, check);
        categoryLayout->addWidget(check, categoryIndex / 2, categoryIndex % 2);
        ++categoryIndex;
    }
    rootLayout->addWidget(categoryGroup);

    // --- Planned files -----------------------------------------------------
    auto* filesBox = new QGroupBox(QStringLiteral("Файлы к созданию и обновлению"), dialog);
    filesBox->setObjectName(QStringLiteral("rmeUnitExportFilesGroup"));
    auto* filesLayout = new QVBoxLayout(filesBox);
    filesLayout->setContentsMargins(10, 8, 10, 8);
    filesLayout->setSpacing(6);

    layoutHintLabel = new QLabel(filesBox);
    layoutHintLabel->setObjectName(QStringLiteral("rmeUnitExportLayoutHint"));
    layoutHintLabel->setProperty("rmeRole", QStringLiteral("hint"));
    layoutHintLabel->setWordWrap(true);
    layoutHintLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    filesLayout->addWidget(layoutHintLabel);

    filesList = new QListWidget(filesBox);
    filesList->setObjectName(QStringLiteral("rmeUnitExportFilesList"));
    filesList->setSelectionMode(QAbstractItemView::NoSelection);
    filesList->setMinimumHeight(140);
    filesList->setToolTip(QStringLiteral("Файлы, которые будут созданы или изменены."));
    filesLayout->addWidget(filesList, 1);
    rootLayout->addWidget(filesBox, 1);

    planWarningLabel = new QLabel(dialog);
    planWarningLabel->setObjectName(QStringLiteral("rmeUnitExportPlanWarning"));
    planWarningLabel->setProperty("rmeRole", QStringLiteral("warning"));
    planWarningLabel->setWordWrap(true);
    planWarningLabel->setVisible(false);
    rootLayout->addWidget(planWarningLabel);

    validationLabel = new QLabel(dialog);
    validationLabel->setObjectName(QStringLiteral("rmeUnitExportValidation"));
    validationLabel->setProperty("rmeRole", QStringLiteral("error"));
    validationLabel->setWordWrap(true);
    validationLabel->setVisible(false);
    rootLayout->addWidget(validationLabel);

    buttonBox = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, dialog);
    buttonBox->setObjectName(QStringLiteral("rmeUnitExportButtons"));
    if (QPushButton* ok = buttonBox->button(QDialogButtonBox::Ok)) {
        ok->setText(QStringLiteral("Сгенерировать"));
        ok->setIcon(QIcon());
        ok->setDefault(true);
    }
    if (QPushButton* cancel = buttonBox->button(QDialogButtonBox::Cancel)) {
        cancel->setText(QStringLiteral("Отмена"));
        cancel->setIcon(QIcon());
    }
    rootLayout->addWidget(buttonBox);

    QObject::connect(browseButton, &QPushButton::clicked, dialog,
                     [this]() { browseDirectory(); });
    QObject::connect(displayNameEdit, &QLineEdit::textChanged, dialog,
                     [this](const QString&) { refreshPlan(); });
    QObject::connect(internalIdEdit, &QLineEdit::textChanged, dialog,
                     [this](const QString&) { refreshPlan(); });
    QObject::connect(dirEdit, &QLineEdit::textChanged, dialog,
                     [this](const QString&) { refreshPlan(); });
    for (QCheckBox* check : {exportModelCheck, exportTexturesCheck, exportScriptsCheck,
                             createDirsCheck, backupsCheck}) {
        QObject::connect(check, &QCheckBox::toggled, dialog, [this](bool) { refreshPlan(); });
    }
    for (const auto& entry : categoryChecks) {
        QObject::connect(entry.second, &QCheckBox::toggled, dialog,
                         [this](bool) { refreshPlan(); });
    }
    QObject::connect(buttonBox, &QDialogButtonBox::accepted, dialog, [this]() {
        refreshPlan();
        if (!lastPlanOk) return;
        if (QPushButton* ok = okButton()) {
            if (!ok->isEnabled()) return;
        }
        dialog->accept();
    });
    QObject::connect(buttonBox, &QDialogButtonBox::rejected, dialog,
                     [this]() { dialog->reject(); });

    dialog->setMinimumWidth(700);
    refreshPlan();
}

UnitExportOptions UnitExportDialog::Impl::currentOptions() const {
    UnitExportOptions opt;
    opt.unitName = ss(displayNameEdit != nullptr ? displayNameEdit->text().trimmed() : QString());
    opt.internalId = ss(internalIdEdit != nullptr ? internalIdEdit->text().trimmed() : QString());
    QString dir = dirEdit != nullptr ? dirEdit->text().trimmed() : QString();
    if (!dir.isEmpty()) dir = QDir::cleanPath(dir);
    opt.targetDirectory = ss(dir);
    opt.exportModel = exportModelCheck != nullptr && exportModelCheck->isChecked();
    opt.exportTextures = exportTexturesCheck != nullptr && exportTexturesCheck->isChecked();
    opt.exportScripts = exportScriptsCheck != nullptr && exportScriptsCheck->isChecked();
    opt.createDirectories = createDirsCheck != nullptr && createDirsCheck->isChecked();
    opt.backupOverwritten = backupsCheck != nullptr && backupsCheck->isChecked();
    opt.overwriteExisting = false;
    opt.generateMissingScripts = true;

    bool allChecked = !categoryChecks.empty();
    std::vector<ScriptFileKind> selected;
    for (const auto& entry : categoryChecks) {
        if (entry.second->isChecked()) {
            selected.push_back(entry.first);
        } else {
            allChecked = false;
        }
    }
    if (!allChecked) opt.categories = std::move(selected);
    return opt;
}

void UnitExportDialog::Impl::refreshPlan() {
    if (refreshing || dialog == nullptr) return;
    refreshing = true;
    const auto finish = [&]() { refreshing = false; };

    lastPlan = UnitExportPlan{};
    lastPlanOk = false;
    filesList->clear();
    layoutHintLabel->clear();
    planWarningLabel->setVisible(false);
    validationLabel->setVisible(false);
    validationLabel->clear();

    const bool scriptsEnabled = exportScriptsCheck->isChecked();
    categoryGroup->setEnabled(scriptsEnabled);

    auto setError = [&](const QString& text) {
        validationLabel->setText(text);
        validationLabel->setVisible(!text.isEmpty());
        if (QPushButton* ok = okButton()) ok->setEnabled(false);
        finish();
    };

    const QString targetDir = dirEdit->text().trimmed();
    if (targetDir.isEmpty()) {
        setError(QStringLiteral("Укажите директорию проекта игры."));
        return;
    }
    if (scriptsEnabled) {
        bool anyCategory = false;
        for (const auto& entry : categoryChecks) {
            if (entry.second->isChecked()) {
                anyCategory = true;
                break;
            }
        }
        if (!anyCategory) {
            setError(QStringLiteral("Выберите хотя бы одну категорию Lua-скриптов."));
            return;
        }
    }

    const UnitExportOptions opt = currentOptions();
    auto result = buildUnitExportPlan(model, scripting, opt);
    if (!result.ok()) {
        QStringList errors;
        for (const Diagnostic& diagnostic : result.diagnostics) {
            if (diagnostic.severity == Severity::Error) errors << qs(diagnostic.message);
        }
        if (errors.isEmpty()) {
            errors << QStringLiteral("Не удалось построить план экспорта.");
        }
        setError(errors.join(QStringLiteral("\n")));
        return;
    }

    lastPlan = *result.value;
    if (lastPlan.files.empty()) {
        setError(QStringLiteral("План экспорта не содержит файлов. Выберите модель, текстуры или "
                                "скрипты."));
        return;
    }
    lastPlanOk = true;

    for (const PlannedGameFile& file : lastPlan.files) {
        const QString status = !file.exists ? QStringLiteral("new")
                                            : (file.changed ? QStringLiteral("changed")
                                                            : QStringLiteral("unchanged"));
        const QString sourceText = file.source == "script"
                                       ? qs(scriptFileKindKey(file.kind))
                                       : qs(file.source);
        QString line = QStringLiteral("[%1] %2 (%3, %4 байт)")
                           .arg(status, qs(file.relativePath), sourceText,
                                QString::number(static_cast<qulonglong>(file.bytes.size())));
        if (file.overwrittenByMerge) line += QStringLiteral(" [merged]");
        filesList->addItem(line);
    }

    QStringList hintLines;
    const GameProjectLayout& layout = lastPlan.layout;
    hintLines << QStringLiteral("Каталоги проекта: units=%1, scripts=%2, weapons=%3, features=%4, "
                                "objects3d=%5, unittextures=%6.")
                     .arg(qs(layout.unitsDir), qs(layout.scriptsDir), qs(layout.weaponsDir),
                          qs(layout.featuresDir), qs(layout.objectsDir), qs(layout.texturesDir));
    if (!layout.looksLikeGameProject) {
        hintLines << QStringLiteral(
            "Целевой каталог не похож на игровой проект Recoil; используются стандартные каталоги.");
    }
    if (!layout.loaderFiles.empty()) {
        QStringList loaders;
        constexpr size_t kMaxListed = 6;
        for (size_t i = 0; i < layout.loaderFiles.size() && i < kMaxListed; ++i) {
            loaders << qs(layout.loaderFiles[i]);
        }
        if (layout.loaderFiles.size() > kMaxListed) loaders << QStringLiteral("...");
        hintLines << QStringLiteral("Файлы загрузчиков не будут изменяться: %1.")
                         .arg(loaders.join(QStringLiteral(", ")));
    }
    if (!lastPlan.directoriesToCreate.empty()) {
        QStringList dirs;
        for (const std::string& dir : lastPlan.directoriesToCreate) dirs << qs(dir);
        hintLines << QStringLiteral("Будут созданы каталоги: %1.")
                         .arg(dirs.join(QStringLiteral(", ")));
    }
    hintLines << QStringLiteral("Файлов в плане: %1.")
                     .arg(static_cast<qulonglong>(lastPlan.files.size()));
    layoutHintLabel->setText(hintLines.join(QStringLiteral("\n")));

    if (lastPlan.needsOverwriteConfirmation) {
        planWarningLabel->setText(QStringLiteral(
            "Некоторые существующие файлы будут изменены или заменены сгенерированным содержимым. "
            "Потребуется подтверждение перезаписи."));
        planWarningLabel->setVisible(true);
    }

    if (QPushButton* ok = okButton()) ok->setEnabled(true);
    finish();
}

void UnitExportDialog::Impl::browseDirectory() {
    const QString current = dirEdit->text().trimmed();
    QString start = current;
    if (start.isEmpty() || !QDir(start).exists()) {
        start = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    }
    if (start.isEmpty() || !QDir(start).exists()) start = QDir::homePath();
    const QString dir = QFileDialog::getExistingDirectory(
        dialog, QStringLiteral("Выбрать директорию проекта игры"), start,
        QFileDialog::ShowDirsOnly | QFileDialog::DontResolveSymlinks);
    if (!dir.isEmpty()) {
        dirEdit->setText(QDir::toNativeSeparators(QDir::cleanPath(dir)));
    }
}

UnitExportDialog::UnitExportDialog(const Model& model, const ScriptingState& scripting,
                                   QWidget* parent)
    : QDialog(parent), impl_(std::make_unique<Impl>()) {
    impl_->dialog = this;
    impl_->model = model;
    impl_->scripting = scripting;
    setObjectName(QStringLiteral("rmeUnitExportDialog"));
    setWindowTitle(QStringLiteral("Генерация полного пакета юнита"));
    setModal(true);
    impl_->buildUi();
}

UnitExportDialog::~UnitExportDialog() = default;

UnitExportOptions UnitExportDialog::options() const {
    return impl_ != nullptr ? impl_->currentOptions() : UnitExportOptions{};
}

} // namespace rme::ui
