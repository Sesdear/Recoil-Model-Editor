#pragma once

#include "app/EditorContext.h"

#include <QWidget>
#include <memory>

namespace rme::ui {

/// Текстуры, материалы и UV.
class TexturePanel : public QWidget {
    Q_OBJECT
public:
    explicit TexturePanel(EditorContext* context, QWidget* parent = nullptr);
    ~TexturePanel() override;

    /// Converts the selected texture to TGA using the current depth/alpha/RLE
    /// settings and writes the result atomically to targetPath. The embedded
    /// asset and its original source file are never modified.
    bool convertSelectedTextureToFile(const QString& targetPath, QString* error = nullptr);

public slots:
    /// Re-reads the document/selection. Panels also subscribe to
    /// EditorContext::modelChanged/selectionChanged themselves.
    void refresh();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace rme::ui
