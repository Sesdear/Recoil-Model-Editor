#pragma once

#include <QDialog>
#include <QString>
#include <QStringList>

namespace rme::ui {

/// Modal diff preview / overwrite confirmation dialog used by script and
/// game-project export operations. Shows a summary, the affected file list,
/// a unified diff produced by ScriptProtection::formatUnifiedDiff and the
/// explicit "Перезаписать" / "Отмена" choice with a backup notice.
class DiffDialog : public QDialog {
    Q_OBJECT
public:
    explicit DiffDialog(const QString& title, const QString& summary, const QString& diffText,
                        const QStringList& files = {}, QWidget* parent = nullptr);
    ~DiffDialog() override;
};

} // namespace rme::ui
