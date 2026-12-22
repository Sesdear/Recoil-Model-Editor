#pragma once

#include "importers/Importers.h"

#include <QDialog>
#include <QString>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QRadioButton;

namespace rme::ui {

/// Collects import options (units, axes, geometry cleanup, hierarchy) before
/// the model file is handed to the background importer.
class ImportDialog : public QDialog {
    Q_OBJECT
public:
    explicit ImportDialog(const QString& filePath, QWidget* parent = nullptr);

    ImportOptions options() const;

private:
    QDoubleSpinBox* scaleSpin_ = nullptr;
    QComboBox* unitCombo_ = nullptr;
    QComboBox* axisCombo_ = nullptr;
    QComboBox* centeringCombo_ = nullptr;
    QCheckBox* invertX_ = nullptr;
    QCheckBox* invertY_ = nullptr;
    QCheckBox* invertZ_ = nullptr;
    QCheckBox* triangulate_ = nullptr;
    QCheckBox* recomputeNormals_ = nullptr;
    QCheckBox* weldVertices_ = nullptr;
    QCheckBox* loadTextures_ = nullptr;
    QRadioButton* keepHierarchy_ = nullptr;
    QRadioButton* mergeParts_ = nullptr;
};

} // namespace rme::ui
