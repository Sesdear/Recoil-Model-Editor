#include "app/LogPanel.h"

#include "app/Theme.h"
#include "core/Geometry.h"
#include "core/Validation.h"

#include <QFontDatabase>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QSplitter>
#include <QTime>
#include <QVBoxLayout>

#include <algorithm>

namespace rme::ui {

namespace {

constexpr int kMaxLogBlocks = 5000;

QString qs(const std::string& value) {
    return QString::fromUtf8(value.data(), static_cast<qsizetype>(value.size()));
}

QString number(size_t value) {
    return QString::number(static_cast<qulonglong>(value));
}

QString formatReal(float value) {
    return QString::number(static_cast<double>(value), 'f', 3);
}

} // namespace

LogPanel::LogPanel(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("rmeLogPanel"));

    auto* rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(6, 6, 6, 6);
    rootLayout->setSpacing(4);

    auto* splitter = new QSplitter(Qt::Vertical, this);
    splitter->setObjectName(QStringLiteral("rmeLogSplitter"));
    splitter->setChildrenCollapsible(false);

    auto* statsBox = new QGroupBox(QStringLiteral("Статистика модели"), splitter);
    statsBox_ = statsBox;
    statsBox->setObjectName(QStringLiteral("rmeStatsBox"));
    auto* statsLayout = new QVBoxLayout(statsBox);
    statsLayout->setContentsMargins(8, 8, 8, 8);
    statsLayout->setSpacing(0);

    auto* statsScroll = new QScrollArea(statsBox);
    statsScroll->setObjectName(QStringLiteral("rmeStatsScroll"));
    statsScroll->setFrameShape(QFrame::NoFrame);
    statsScroll->setWidgetResizable(true);
    statsScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    statsScroll->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);

    statsLabel_ = new QLabel(statsScroll);
    statsLabel_->setObjectName(QStringLiteral("rmeStatsLabel"));
    statsLabel_->setTextFormat(Qt::RichText);
    statsLabel_->setWordWrap(false);
    statsLabel_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    statsLabel_->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    statsLabel_->setContentsMargins(2, 2, 2, 2);
    statsLabel_->setToolTip(QStringLiteral("Сводная статистика текущей модели; обновляется при каждом изменении."));
    statsScroll->setWidget(statsLabel_);
    statsLayout->addWidget(statsScroll);
    statsBox->setMinimumHeight(60);

    auto* logContainer = new QWidget(splitter);
    logContainer->setObjectName(QStringLiteral("rmeLogContainer"));
    auto* logLayout = new QVBoxLayout(logContainer);
    logLayout->setContentsMargins(0, 0, 0, 0);
    logLayout->setSpacing(4);

    auto* logHeader = new QHBoxLayout();
    logHeader->setContentsMargins(2, 0, 2, 0);
    logHeader->setSpacing(6);
    auto* logTitle = new QLabel(QStringLiteral("Журнал"), logContainer);
    QFont titleFont = logTitle->font();
    titleFont.setBold(true);
    logTitle->setFont(titleFont);
    logHeader->addWidget(logTitle);
    logHeader->addStretch(1);

    clearButton_ = new QPushButton(QStringLiteral("Очистить журнал"), logContainer);
    clearButton_->setObjectName(QStringLiteral("rmeClearLogButton"));
    clearButton_->setToolTip(QStringLiteral("Очистить содержимое журнала"));
    clearButton_->setAutoDefault(false);
    clearButton_->setDefault(false);
    logHeader->addWidget(clearButton_);
    logLayout->addLayout(logHeader);

    logView_ = new QPlainTextEdit(logContainer);
    logView_->setObjectName(QStringLiteral("rmeLogView"));
    logView_->setReadOnly(true);
    logView_->setUndoRedoEnabled(false);
    logView_->setMaximumBlockCount(kMaxLogBlocks);
    logView_->setLineWrapMode(QPlainTextEdit::WidgetWidth);
    logView_->setCenterOnScroll(false);
    logView_->setPlaceholderText(QStringLiteral("Сообщения приложения, импорта, экспорта и проверки модели."));
    QFont monospace = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    if (monospace.pointSizeF() <= 0.0) monospace.setPointSize(10);
    logView_->setFont(monospace);
    logView_->setToolTip(QStringLiteral("Журнал операций (до %1 строк, новые внизу)").arg(kMaxLogBlocks));
    logView_->setMinimumHeight(56);
    logLayout->addWidget(logView_, 1);

    splitter->addWidget(statsBox);
    splitter->addWidget(logContainer);
    splitter->setStretchFactor(0, 3);
    splitter->setStretchFactor(1, 2);
    splitter->setSizes({320, 170});

    rootLayout->addWidget(splitter, 1);

    connect(clearButton_, &QPushButton::clicked, this, &LogPanel::clearLog);

    statsLabel_->setText(QStringLiteral("<span style='color:%1;'>Статистика появится после загрузки модели.</span>")
                             .arg(themeColors(dark_).mutedText.name()));
    setDarkTheme(true);
}

LogPanel::~LogPanel() = default;

QWidget* LogPanel::takeStatisticsWidget() {
    if (!statsBox_) return nullptr;
    QWidget* box = statsBox_;
    statsBox_ = nullptr;
    box->setParent(nullptr);
    connect(box, &QObject::destroyed, this, [this]() { statsLabel_ = nullptr; });
    return box;
}

void LogPanel::setDarkTheme(bool dark) {
    dark_ = dark;
    // Existing log lines keep the colors they were written with; new lines use
    // the updated palette. Callers re-run updateStats() to refresh table colors.
}

void LogPanel::appendLine(const QString& message, Severity severity, bool success) {
    if (!logView_) return;
    const ThemeColors c = themeColors(dark_);
    QString tag;
    QColor color;
    if (success) {
        tag = QStringLiteral("OK");
        color = c.success;
    } else {
        switch (severity) {
            case Severity::Info:
                tag = QStringLiteral("INFO");
                color = c.info;
                break;
            case Severity::Warning:
                tag = QStringLiteral("WARN");
                color = c.warning;
                break;
            case Severity::Error:
                tag = QStringLiteral("ERROR");
                color = c.error;
                break;
        }
    }

    QString escaped = message.toHtmlEscaped();
    escaped.replace(QStringLiteral("\r\n"), QStringLiteral("<br>"));
    escaped.replace(QLatin1Char('\n'), QStringLiteral("<br>"));
    const QString timestamp = QTime::currentTime().toString(QStringLiteral("HH:mm:ss"));
    const QString html = QStringLiteral(
                             "<span style=\"color:%1;\">[%2]</span> "
                             "<b style=\"color:%3; font-weight:600;\">%4</b> %5")
                             .arg(c.mutedText.name(), timestamp, color.name(), tag, escaped);
    logView_->appendHtml(html);
}

void LogPanel::addInfo(const QString& message) {
    appendLine(message, Severity::Info, false);
}

void LogPanel::addWarning(const QString& message) {
    appendLine(message, Severity::Warning, false);
}

void LogPanel::addError(const QString& message) {
    appendLine(message, Severity::Error, false);
}

void LogPanel::addSuccess(const QString& message) {
    appendLine(message, Severity::Info, true);
}

void LogPanel::addMessage(const QString& message, Severity severity) {
    appendLine(message, severity, false);
}

void LogPanel::addDiagnostic(const Diagnostic& diagnostic) {
    addMessage(qs(diagnostic.message), diagnostic.severity);
}

void LogPanel::addDiagnostics(const std::vector<Diagnostic>& diagnostics) {
    for (const Diagnostic& diagnostic : diagnostics) addDiagnostic(diagnostic);
}

void LogPanel::clearLog() {
    if (!logView_) return;
    logView_->clear();
    addInfo(QStringLiteral("Журнал очищен."));
}

void LogPanel::updateStats(const Model& model) {
    if (!statsLabel_) return;

    const ModelStats stats = computeStats(model);
    const S3OProperties s3o = model.s3o.autoFit ? computeAutoS3O(model) : model.s3o;
    const std::vector<ValidationIssue> issues = validateModel(model);
    size_t warnings = 0;
    size_t errors = 0;
    for (const ValidationIssue& issue : issues) {
        if (issue.severity == Severity::Error) {
            ++errors;
        } else if (issue.severity == Severity::Warning) {
            ++warnings;
        }
    }

    const ThemeColors c = themeColors(dark_);
    const QString keyColor = c.mutedText.name();
    auto keyCell = [&keyColor](const QString& text) {
        return QStringLiteral("<td style=\"padding:1px 6px 1px 0; color:%1; white-space:nowrap;\">%2</td>")
            .arg(keyColor, text.toHtmlEscaped());
    };
    auto valueCell = [](const QString& text, const QString& color = QString()) {
        const QString style = color.isEmpty() ? QStringLiteral("padding:1px 12px 1px 0; white-space:nowrap;")
                                              : QStringLiteral("padding:1px 12px 1px 0; white-space:nowrap; color:%1; font-weight:600;").arg(color);
        return QStringLiteral("<td style=\"%1\">%2</td>").arg(style, text.toHtmlEscaped());
    };

    const QString warnColor = warnings > 0 ? c.warning.name() : QString();
    const QString errColor = errors > 0 ? c.error.name() : QString();
    const QString modelName = model.name.empty() ? QStringLiteral("—") : qs(model.name);
    const QString formatName = model.sourceFormat.empty() ? QStringLiteral("—") : qs(model.sourceFormat);
    const QString tex1 = model.texture1.empty() ? QStringLiteral("—") : qs(model.texture1);
    const QString tex2 = model.texture2.empty() ? QStringLiteral("—") : qs(model.texture2);
    const QString mid = QStringLiteral("(%1; %2; %3)")
                            .arg(formatReal(s3o.mid.x), formatReal(s3o.mid.y), formatReal(s3o.mid.z));
    const QString piecesValue = QStringLiteral("%1 (мешей %2 · маркеров %3 · скрыто %4)")
                                    .arg(number(stats.pieces), number(stats.meshPieces), number(stats.markerPieces),
                                         number(stats.hiddenPieces));
    const QString geometryValue = QStringLiteral("%1 / %2").arg(number(stats.vertices), number(stats.triangles));
    const QString materialValue = QStringLiteral("%1 / %2").arg(number(stats.materials), number(stats.textures));
    const QString animationValue = QStringLiteral("%1 / %2").arg(number(stats.animations), number(stats.keyframes));
    const QString sizeValue = QStringLiteral("%1 / %2")
                                  .arg(qs(formatByteSize(stats.estimatedS3OBytes)),
                                       qs(formatByteSize(stats.estimatedMemoryBytes)));
    const QString validationValue = QStringLiteral("%1 / %2").arg(number(warnings), number(errors));
    const QString validationColor = errors > 0 ? errColor : warnColor;
    const QString radiusHeight = QStringLiteral("%1 / %2").arg(formatReal(s3o.radius), formatReal(s3o.height));

    struct Row {
        QString key[4];
        QString value[4];
        QString color[4];
    };
    const QString autoFitText = s3o.autoFit ? QStringLiteral("да") : QStringLiteral("нет");
    const std::vector<Row> rows = {
        {{QStringLiteral("Модель"), QStringLiteral("Формат"), QStringLiteral("S3O radius / height"),
          QStringLiteral("S3O mid")},
         {modelName, formatName, radiusHeight, mid},
         {{}, {}, {}, {}}},
        {{QStringLiteral("Деталей"), QStringLiteral("Вершин / треуг."), QStringLiteral("Материалов / текстур"),
          QString()},
         {piecesValue, geometryValue, materialValue, QString()},
         {{}, {}, {}, {}}},
        {{QStringLiteral("Анимаций / кейфреймов"), QStringLiteral("S3O размер / память"),
          QStringLiteral("Предупрежд. / ошибки"), QStringLiteral("S3O auto-fit")},
         {animationValue, sizeValue, validationValue, autoFitText},
         {{}, {}, validationColor, {}}},
        {{QStringLiteral("Текстура 1"), QStringLiteral("Текстура 2"), QString(), QString()},
         {tex1, tex2, QString(), QString()},
         {{}, {}, {}, {}}},
    };

    QString html = QStringLiteral("<table cellspacing=\"0\" cellpadding=\"0\" style=\"border-collapse:collapse;\">");
    for (const Row& row : rows) {
        html += QStringLiteral("<tr>");
        for (int col = 0; col < 4; ++col) {
            if (row.key[col].isEmpty() && row.value[col].isEmpty()) continue;
            html += keyCell(row.key[col]);
            html += valueCell(row.value[col], row.color[col]);
        }
        html += QStringLiteral("</tr>");
    }
    html += QStringLiteral("</table>");
    statsLabel_->setText(html);
}

} // namespace rme::ui
