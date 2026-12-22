#include "app/DiffDialog.h"

#include <QFont>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QVBoxLayout>

namespace rme::ui {

DiffDialog::DiffDialog(const QString& title, const QString& summary, const QString& diffText,
                       const QStringList& files, QWidget* parent)
    : QDialog(parent) {
    setObjectName(QStringLiteral("rmeDiffDialog"));
    setWindowTitle(title.isEmpty() ? QStringLiteral("Подтверждение перезаписи") : title);
    setModal(true);
    resize(920, 680);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(14, 12, 14, 12);
    layout->setSpacing(8);

    auto* summaryLabel = new QLabel(summary, this);
    summaryLabel->setObjectName(QStringLiteral("rmeDiffSummaryLabel"));
    summaryLabel->setWordWrap(true);
    layout->addWidget(summaryLabel);

    if (!files.isEmpty()) {
        auto* filesLabel = new QLabel(QStringLiteral("Затрагиваемые файлы:"), this);
        filesLabel->setObjectName(QStringLiteral("rmeDiffFilesLabel"));
        layout->addWidget(filesLabel);
        auto* filesList = new QListWidget(this);
        filesList->setObjectName(QStringLiteral("rmeDiffFileList"));
        filesList->setSelectionMode(QAbstractItemView::NoSelection);
        filesList->setMaximumHeight(96);
        for (const QString& file : files) filesList->addItem(file);
        layout->addWidget(filesList);
    }

    auto* diffView = new QPlainTextEdit(this);
    diffView->setObjectName(QStringLiteral("rmeDiffView"));
    diffView->setReadOnly(true);
    diffView->setLineWrapMode(QPlainTextEdit::NoWrap);
    QFont mono(QStringLiteral("monospace"));
    mono.setStyleHint(QFont::Monospace);
    diffView->setFont(mono);
    diffView->setPlainText(diffText.isEmpty() ? QStringLiteral("(Изменений нет)") : diffText);
    layout->addWidget(diffView, 1);

    auto* backupNote = new QLabel(
        QStringLiteral("Перед перезаписью старый файл будет сохранён в резервные копии проекта "
                       "(хранятся последние 32 копии)."),
        this);
    backupNote->setObjectName(QStringLiteral("rmeDiffBackupNote"));
    backupNote->setWordWrap(true);
    layout->addWidget(backupNote);

    auto* buttonRow = new QHBoxLayout();
    buttonRow->addStretch(1);
    auto* overwriteButton = new QPushButton(QStringLiteral("Перезаписать"), this);
    overwriteButton->setObjectName(QStringLiteral("rmeDiffOverwriteButton"));
    auto* cancelButton = new QPushButton(QStringLiteral("Отмена"), this);
    cancelButton->setObjectName(QStringLiteral("rmeDiffCancelButton"));
    cancelButton->setDefault(true);
    cancelButton->setAutoDefault(true);
    overwriteButton->setAutoDefault(false);
    buttonRow->addWidget(overwriteButton);
    buttonRow->addWidget(cancelButton);
    layout->addLayout(buttonRow);

    connect(overwriteButton, &QPushButton::clicked, this, &QDialog::accept);
    connect(cancelButton, &QPushButton::clicked, this, &QDialog::reject);
}

DiffDialog::~DiffDialog() = default;

} // namespace rme::ui
