#pragma once

#include <QImage>
#include <QString>
#include <QStringList>
#include <QWidget>

class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;

namespace rme::ui {

/// Editor for one S3O header texture slot (texture1 or texture2).
///
/// The line edit is the authoritative, fully editable value: it accepts any
/// text (relative path, absolute path, missing file, empty string) and
/// supports the standard Ctrl+A/C/V/X/Z shortcuts. The combo only offers
/// project textures as a convenience. The widget never blocks a value because
/// the file is missing; it reports the problem through setMissing().
class TextureSlotEditor : public QWidget {
    Q_OBJECT
public:
    explicit TextureSlotEditor(const QString& title, QWidget* parent = nullptr);

    QString value() const;
    /// Updates the line edit from the model. When the field has focus its
    /// text is left alone unless force is true (avoids clobbering typing).
    void setValue(const QString& value, bool force = false);

    void setAvailableTextures(const QStringList& names);
    void setThumbnail(const QImage& image, const QString& note = QString());
    void clearThumbnail(const QString& note);

    /// Shows/hides the non-blocking warning under the field.
    void setMissing(bool missing, const QString& detail = QString());

    QLineEdit* lineEdit() const noexcept { return edit_; }
    QComboBox* textureCombo() const noexcept { return combo_; }
    QPushButton* browseButton() const noexcept { return browse_; }
    QPushButton* clearButton() const noexcept { return clear_; }
    QPushButton* reloadButton() const noexcept { return reload_; }
    QLabel* thumbnailLabel() const noexcept { return thumbnail_; }
    QLabel* warningLabel() const noexcept { return warning_; }

    /// MIME type used for drag-and-drop from the project texture list.
    static const char* mimeType() { return "application/x-rme-texture"; }

signals:
    /// Emitted on editingFinished/Return (manual text) and when clearing.
    void valueCommitted(const QString& value);
    /// A project texture was chosen from the combo or dropped.
    void textureChosen(const QString& name);
    void browseRequested();
    void reloadRequested();

protected:
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dropEvent(QDropEvent* event) override;

private:
    void commitFromEdit();

    QString title_;
    QLabel* titleLabel_ = nullptr;
    QLineEdit* edit_ = nullptr;
    QComboBox* combo_ = nullptr;
    QPushButton* browse_ = nullptr;
    QPushButton* clear_ = nullptr;
    QPushButton* reload_ = nullptr;
    QLabel* thumbnail_ = nullptr;
    QLabel* warning_ = nullptr;
    bool userEdited_ = false;
};

} // namespace rme::ui
