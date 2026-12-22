#pragma once

#include "optimization/Optimizer.h"

#include <QDialog>

class QCheckBox;
class QSpinBox;

namespace rme::ui {

/// Collects OptimizeOptions before optimization is run in a worker thread.
class OptimizeDialog : public QDialog {
    Q_OBJECT
public:
    explicit OptimizeDialog(const Model& model, QWidget* parent = nullptr);

    OptimizeOptions options() const;

private slots:
    void updateControls();

private:
    QCheckBox* weldVertices_ = nullptr;
    QCheckBox* removeDegenerate_ = nullptr;
    QCheckBox* removeUnusedVertices_ = nullptr;
    QCheckBox* rebuildIndices_ = nullptr;
    QCheckBox* recomputeNormals_ = nullptr;
    QCheckBox* mergeMeshes_ = nullptr;
    QCheckBox* optimizeTextures_ = nullptr;
    QCheckBox* removeUnusedTextures_ = nullptr;
    QSpinBox* maxTextureSize_ = nullptr;
};

} // namespace rme::ui
