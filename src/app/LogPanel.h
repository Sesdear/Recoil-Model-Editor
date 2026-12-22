#pragma once

#include "core/Model.h"
#include "core/Result.h"

#include <QWidget>

#include <vector>

class QLabel;
class QPlainTextEdit;
class QPushButton;

namespace rme::ui {

/// Bottom dock panel combining model statistics with a timestamped, colored
/// application log.
class LogPanel : public QWidget {
    Q_OBJECT
public:
    explicit LogPanel(QWidget* parent = nullptr);
    ~LogPanel() override;

    void setDarkTheme(bool dark);
    bool isDarkTheme() const noexcept { return dark_; }

    /// Detaches the model statistics widget so it can be hosted in a separate
    /// dock. Returns nullptr if the widget has already been taken.
    QWidget* takeStatisticsWidget();

public slots:
    void addInfo(const QString& message);
    void addWarning(const QString& message);
    void addError(const QString& message);
    void addSuccess(const QString& message);
    void addMessage(const QString& message, Severity severity);
    void addDiagnostic(const Diagnostic& diagnostic);
    void addDiagnostics(const std::vector<Diagnostic>& diagnostics);
    void updateStats(const Model& model);
    void clearLog();

private:
    void appendLine(const QString& message, Severity severity, bool success);

    QWidget* statsBox_ = nullptr;
    QLabel* statsLabel_ = nullptr;
    QPlainTextEdit* logView_ = nullptr;
    QPushButton* clearButton_ = nullptr;
    bool dark_ = true;
};

} // namespace rme::ui
