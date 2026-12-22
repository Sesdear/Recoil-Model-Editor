#pragma once

#include "scripting/GameProject.h"

#include <QDialog>
#include <QString>

#include <memory>

namespace rme::ui {

/// Full unit package generation dialog: unit name, internal id, target game
/// project directory, list of files to create, model export settings and
/// directory creation options.
class UnitExportDialog : public QDialog {
    Q_OBJECT
public:
    explicit UnitExportDialog(const rme::Model& model, const rme::ScriptingState& scripting,
                              QWidget* parent = nullptr);
    ~UnitExportDialog() override;

    rme::UnitExportOptions options() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace rme::ui
