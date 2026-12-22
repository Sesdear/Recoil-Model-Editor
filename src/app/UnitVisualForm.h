#pragma once

#include "core/Model.h"
#include "scripting/ScriptTypes.h"

#include <QWidget>

class QLabel;

namespace rme::ui {

/// Visual UnitDef editor: grouped fields for basic info, characteristics,
/// movement, abilities, and auto-read collision parameters from the model.
/// Emits configEdited() after a user change; the owner synchronizes the Lua
/// source and model state.
class UnitVisualForm : public QWidget {
    Q_OBJECT
public:
    explicit UnitVisualForm(QWidget* parent = nullptr);
    ~UnitVisualForm() override;

    void setConfig(const rme::UnitConfig& config);
    rme::UnitConfig config() const;

    /// Updates the read-only collision group from the current model (unit
    /// collision, selection volume, flags and per-piece volumes).
    void setModelCollisionSummary(const rme::Model& model);

    /// Updates the read-only weapons group with the WeaponDef script paths
    /// available in the model workspace (or a hint when there are none).
    void setModelWeaponSummary(const rme::Model& model);

    /// Shows/clears a warning for non-convertible Lua source; when warning is
    /// set the form is disabled/read-only so the original source is preserved.
    void setWarning(const QString& warning);
    void setEditable(bool editable);
    bool isEditable() const;

signals:
    void configEdited();

private:
    struct Impl;
    Impl* impl_ = nullptr;
};

} // namespace rme::ui
