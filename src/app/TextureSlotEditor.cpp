#include "app/TextureSlotEditor.h"

#include <QComboBox>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFont>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMimeData>
#include <QPixmap>
#include <QPushButton>
#include <QSet>
#include <QSignalBlocker>
#include <QSizePolicy>
#include <QVBoxLayout>

namespace rme::ui {

namespace {

constexpr int kThumbnailSize = 48;
constexpr int kIconButtonSize = 24;
constexpr int kMaxValueLength = 1024;

QPushButton* makeIconButton(const QString& text, const QString& objectName, const QString& toolTip, QWidget* parent) {
    auto* button = new QPushButton(text, parent);
    button->setObjectName(objectName);
    button->setToolTip(toolTip);
    button->setFixedSize(kIconButtonSize, kIconButtonSize);
    button->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    // The global theme gives QPushButton a wide padding; without an override the
    // glyph is clipped inside a 24 px button.
    button->setStyleSheet(QStringLiteral("QPushButton { padding: 0px; }"));
    return button;
}

} // namespace

TextureSlotEditor::TextureSlotEditor(const QString& title, QWidget* parent) : QWidget(parent), title_(title) {
    // Drops are handled by the slot editor as a whole; the line edit keeps its
    // clipboard/paste behaviour but must not swallow texture drags.
    setAcceptDrops(true);

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(4);

    auto* topRow = new QHBoxLayout;
    topRow->setContentsMargins(0, 0, 0, 0);
    topRow->setSpacing(6);

    titleLabel_ = new QLabel(title_, this);
    titleLabel_->setObjectName(QStringLiteral("rmeTextureSlotTitle"));
    QFont titleFont = titleLabel_->font();
    titleFont.setBold(true);
    titleLabel_->setFont(titleFont);
    // The title is the longest part of the widget; wrapping lets the slot
    // editor shrink to the width of the edit row inside a narrow dock.
    titleLabel_->setWordWrap(true);
    titleLabel_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    topRow->addWidget(titleLabel_, 1);

    thumbnail_ = new QLabel(this);
    thumbnail_->setObjectName(QStringLiteral("rmeTextureSlotThumbnail"));
    thumbnail_->setFixedSize(kThumbnailSize, kThumbnailSize);
    thumbnail_->setAlignment(Qt::AlignCenter);
    thumbnail_->setWordWrap(true);
    thumbnail_->setFrameShape(QFrame::StyledPanel);
    thumbnail_->setFrameShadow(QFrame::Sunken);
    thumbnail_->setStyleSheet(QStringLiteral("QLabel { background-color: palette(base); color: palette(mid); }"));
    topRow->addWidget(thumbnail_, 0, Qt::AlignTop);

    root->addLayout(topRow);

    auto* editRow = new QHBoxLayout;
    editRow->setContentsMargins(0, 0, 0, 0);
    editRow->setSpacing(3);

    edit_ = new QLineEdit(this);
    edit_->setObjectName(QStringLiteral("rmeTextureSlotLineEdit"));
    edit_->setMaxLength(kMaxValueLength);
    edit_->setMinimumWidth(40);
    edit_->setPlaceholderText(QStringLiteral("например unittextures/t34_85_atlas.png"));
    edit_->setToolTip(QStringLiteral("Путь к текстуре: относительный, абсолютный или пустой. Значение всегда можно "
                                    "отредактировать вручную."));
    edit_->setAcceptDrops(false);
    editRow->addWidget(edit_, 1);

    combo_ = new QComboBox(this);
    combo_->setObjectName(QStringLiteral("rmeTextureSlotCombo"));
    combo_->addItem(QStringLiteral("(нет)"), QString());
    combo_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    combo_->setMinimumContentsLength(4);
    combo_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    combo_->setToolTip(QStringLiteral("Доступные текстуры проекта."));
    editRow->addWidget(combo_, 0);

    browse_ = makeIconButton(QStringLiteral("…"), QStringLiteral("rmeTextureSlotBrowse"),
                             QStringLiteral("Выбрать файл текстуры…"), this);
    reload_ = makeIconButton(QStringLiteral("↺"), QStringLiteral("rmeTextureSlotReload"),
                             QStringLiteral("Перезагрузить текстуру"), this);
    clear_ = makeIconButton(QStringLiteral("✕"), QStringLiteral("rmeTextureSlotClear"),
                            QStringLiteral("Очистить значение"), this);
    editRow->addWidget(browse_);
    editRow->addWidget(reload_);
    editRow->addWidget(clear_);

    root->addLayout(editRow);

    warning_ = new QLabel(this);
    warning_->setObjectName(QStringLiteral("rmeTextureSlotWarning"));
    warning_->setWordWrap(true);
    warning_->setStyleSheet(QStringLiteral("QLabel { color: #e0a43a; background-color: rgba(224, 164, 58, 30); "
                                          "border: 1px solid rgba(224, 164, 58, 110); border-radius: 3px; "
                                          "padding: 3px 5px; }"));
    warning_->hide();
    root->addWidget(warning_);

    clearThumbnail(QString());

    connect(edit_, &QLineEdit::editingFinished, this, [this]() { commitFromEdit(); });
    connect(edit_, &QLineEdit::textEdited, this, [this]() { userEdited_ = true; });
    connect(combo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int index) {
        if (index < 0) return;
        const QString name = combo_->itemData(index).toString();
        userEdited_ = false;
        edit_->setText(name);
        emit textureChosen(name);
    });
    connect(browse_, &QPushButton::clicked, this, &TextureSlotEditor::browseRequested);
    connect(reload_, &QPushButton::clicked, this, &TextureSlotEditor::reloadRequested);
    connect(clear_, &QPushButton::clicked, this, [this]() {
        userEdited_ = false;
        edit_->clear();
        const QSignalBlocker blocker(combo_);
        if (combo_->count() > 0) combo_->setCurrentIndex(0);
        emit valueCommitted(QString());
    });
}

QString TextureSlotEditor::value() const {
    return edit_->text();
}

void TextureSlotEditor::setValue(const QString& value, bool force) {
    // Do not clobber text the user is currently typing, but do update after an
    // undo/redo even while the field still has focus (userEdited_ is reset when
    // a value is committed).
    if (force || !edit_->hasFocus() || !userEdited_) edit_->setText(value);
    const int index = combo_->findData(value);
    if (index >= 0) {
        const QSignalBlocker blocker(combo_);
        combo_->setCurrentIndex(index);
    }
}

void TextureSlotEditor::setAvailableTextures(const QStringList& names) {
    const QString current = edit_->text();

    const QSignalBlocker blocker(combo_);
    combo_->clear();
    combo_->addItem(QStringLiteral("(нет)"), QString());

    QSet<QString> seen;
    for (const QString& name : names) {
        if (name.isEmpty() || seen.contains(name)) continue;
        seen.insert(name);
        combo_->addItem(name, name);
    }

    if (!current.isEmpty() && !seen.contains(current)) {
        combo_->addItem(QStringLiteral("текущее (нет в проекте)"), current);
    }

    int index = combo_->findData(current);
    if (index < 0) index = 0;
    combo_->setCurrentIndex(index);
}

void TextureSlotEditor::setThumbnail(const QImage& image, const QString& note) {
    if (image.isNull()) {
        clearThumbnail(note);
        return;
    }
    const QImage scaled = image.scaled(kThumbnailSize, kThumbnailSize, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    thumbnail_->clear();
    thumbnail_->setPixmap(QPixmap::fromImage(scaled));
    thumbnail_->setToolTip(note);
}

void TextureSlotEditor::clearThumbnail(const QString& note) {
    thumbnail_->clear();
    thumbnail_->setText(QStringLiteral("нет"));
    thumbnail_->setToolTip(note);
}

void TextureSlotEditor::setMissing(bool missing, const QString& detail) {
    if (!missing) {
        warning_->clear();
        warning_->hide();
        return;
    }
    warning_->setText(detail.isEmpty() ? QStringLiteral("Текстура не найдена.") : detail);
    warning_->show();
}

void TextureSlotEditor::dragEnterEvent(QDragEnterEvent* event) {
    if (event->mimeData()->hasFormat(QLatin1String(mimeType()))) {
        event->acceptProposedAction();
    } else {
        event->ignore();
    }
}

void TextureSlotEditor::dropEvent(QDropEvent* event) {
    const QMimeData* mime = event->mimeData();
    if (!mime->hasFormat(QLatin1String(mimeType()))) {
        event->ignore();
        return;
    }

    event->acceptProposedAction();
    const QString name = QString::fromUtf8(mime->data(QLatin1String(mimeType()))).trimmed();
    if (name.isEmpty()) return;

    edit_->setText(name);
    userEdited_ = false;
    const int index = combo_->findData(name);
    if (index >= 0) {
        const QSignalBlocker blocker(combo_);
        combo_->setCurrentIndex(index);
    }
    emit textureChosen(name);
}

void TextureSlotEditor::commitFromEdit() {
    userEdited_ = false;
    emit valueCommitted(edit_->text());
}

} // namespace rme::ui
