#include "app/CreateTextureDialog.h"

#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QVBoxLayout>

namespace rme::ui {

namespace {

constexpr int kCustomSize = -1;
constexpr int kMinTextureSize = 1;
constexpr int kMaxTextureSize = 8192;

QString defaultTextureName(const Model& model) {
    for (int index = 1;; ++index) {
        const QString candidate = QStringLiteral("texture_%1.png").arg(index);
        const std::string candidateStd = candidate.toStdString();
        bool exists = false;
        for (const TextureAsset& texture : model.textures) {
            if (texture.name == candidateStd) {
                exists = true;
                break;
            }
        }
        if (!exists) {
            return candidate;
        }
    }
}

QString extensionForFormat(const QString& format) {
    return format == QStringLiteral("tga") ? QStringLiteral("tga") : QStringLiteral("png");
}

} // namespace

CreateTextureDialog::CreateTextureDialog(const Model& model, QWidget* parent)
    : QDialog(parent), model_(model) {
    setObjectName(QStringLiteral("rmeCreateTextureDialog"));
    setWindowTitle(QStringLiteral("Создать текстуру"));
    setModal(true);

    auto* rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(16, 14, 16, 14);
    rootLayout->setSpacing(10);

    auto* form = new QFormLayout;
    form->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    form->setHorizontalSpacing(12);
    form->setVerticalSpacing(8);

    nameEdit_ = new QLineEdit(this);
    nameEdit_->setObjectName(QStringLiteral("rmeCreateTextureName"));
    nameEdit_->setText(defaultTextureName(model_));
    nameEdit_->setToolTip(QStringLiteral("Логическое имя текстуры внутри модели. Расширение можно не указывать."));
    form->addRow(QStringLiteral("Имя текстуры:"), nameEdit_);

    sizePreset_ = new QComboBox(this);
    sizePreset_->setObjectName(QStringLiteral("rmeCreateTextureSizePreset"));
    const int presets[] = {16, 32, 64, 128, 256, 512, 1024, 2048, 4096};
    for (const int preset : presets) {
        sizePreset_->addItem(QStringLiteral("%1×%2").arg(preset).arg(preset), preset);
    }
    sizePreset_->addItem(QStringLiteral("Пользовательский"), kCustomSize);
    sizePreset_->setCurrentIndex(sizePreset_->findData(256));
    form->addRow(QStringLiteral("Размер:"), sizePreset_);

    widthSpin_ = new QSpinBox(this);
    widthSpin_->setObjectName(QStringLiteral("rmeCreateTextureWidth"));
    widthSpin_->setRange(kMinTextureSize, kMaxTextureSize);
    widthSpin_->setValue(256);

    heightSpin_ = new QSpinBox(this);
    heightSpin_->setObjectName(QStringLiteral("rmeCreateTextureHeight"));
    heightSpin_->setRange(kMinTextureSize, kMaxTextureSize);
    heightSpin_->setValue(256);

    auto* sizeRow = new QWidget(this);
    auto* sizeRowLayout = new QHBoxLayout(sizeRow);
    sizeRowLayout->setContentsMargins(0, 0, 0, 0);
    sizeRowLayout->setSpacing(6);
    sizeRowLayout->addWidget(widthSpin_);
    sizeRowLayout->addWidget(new QLabel(QStringLiteral("×"), sizeRow));
    sizeRowLayout->addWidget(heightSpin_);
    sizeRowLayout->addStretch(1);
    form->addRow(QStringLiteral("Ширина и высота:"), sizeRow);

    formatCombo_ = new QComboBox(this);
    formatCombo_->setObjectName(QStringLiteral("rmeCreateTextureFormat"));
    formatCombo_->addItem(QStringLiteral("PNG"), QStringLiteral("png"));
    formatCombo_->addItem(QStringLiteral("TGA"), QStringLiteral("tga"));
    form->addRow(QStringLiteral("Формат:"), formatCombo_);

    rgbaCheck_ = new QCheckBox(QStringLiteral("RGBA (альфа-канал)"), this);
    rgbaCheck_->setObjectName(QStringLiteral("rmeCreateTextureRgba"));
    rgbaCheck_->setChecked(true);
    form->addRow(rgbaCheck_);

    colorButton_ = new QPushButton(this);
    colorButton_->setObjectName(QStringLiteral("rmeCreateTextureColorButton"));
    colorButton_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    form->addRow(QStringLiteral("Начальный цвет:"), colorButton_);

    const auto makeChannelSpin = [this](const QString& objectName, int value) {
        auto* spin = new QSpinBox(this);
        spin->setObjectName(objectName);
        spin->setRange(0, 255);
        spin->setValue(value);
        return spin;
    };
    rSpin_ = makeChannelSpin(QStringLiteral("rmeCreateTextureR"), color_.red());
    gSpin_ = makeChannelSpin(QStringLiteral("rmeCreateTextureG"), color_.green());
    bSpin_ = makeChannelSpin(QStringLiteral("rmeCreateTextureB"), color_.blue());
    aSpin_ = makeChannelSpin(QStringLiteral("rmeCreateTextureA"), color_.alpha());

    auto* channelsRow = new QWidget(this);
    auto* channelsLayout = new QHBoxLayout(channelsRow);
    channelsLayout->setContentsMargins(0, 0, 0, 0);
    channelsLayout->setSpacing(6);
    const auto addChannel = [channelsLayout, channelsRow](const QString& label, QSpinBox* spin) {
        channelsLayout->addWidget(new QLabel(label, channelsRow));
        channelsLayout->addWidget(spin);
    };
    addChannel(QStringLiteral("R:"), rSpin_);
    addChannel(QStringLiteral("G:"), gSpin_);
    addChannel(QStringLiteral("B:"), bSpin_);
    addChannel(QStringLiteral("A:"), aSpin_);
    channelsLayout->addStretch(1);
    form->addRow(QString(), channelsRow);

    assignCombo_ = new QComboBox(this);
    assignCombo_->setObjectName(QStringLiteral("rmeCreateTextureAssign"));
    assignCombo_->addItem(QStringLiteral("Не назначать"), 0);
    assignCombo_->addItem(QStringLiteral("Texture1 — Diffuse / Team Color"), 1);
    assignCombo_->addItem(QStringLiteral("Texture2 — Glow / Reflectivity / Opacity"), 2);
    form->addRow(QStringLiteral("Назначение:"), assignCombo_);

    rootLayout->addLayout(form);

    auto* buttonBox = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    if (QPushButton* okButton = buttonBox->button(QDialogButtonBox::Ok)) {
        okButton->setText(QStringLiteral("Создать"));
        okButton->setDefault(true);
    }
    if (QPushButton* cancelButton = buttonBox->button(QDialogButtonBox::Cancel)) {
        cancelButton->setText(QStringLiteral("Отмена"));
    }
    connect(buttonBox, &QDialogButtonBox::accepted, this, [this] { accept(); });
    connect(buttonBox, &QDialogButtonBox::rejected, this, &QDialog::reject);
    rootLayout->addWidget(buttonBox);

    connect(sizePreset_, &QComboBox::currentIndexChanged, this, [this] { applySizePreset(); });
    connect(formatCombo_, &QComboBox::currentIndexChanged, this, [this] {
        const QString extension = formatCombo_->currentData().toString();
        const QString name = nameEdit_->text();
        const int dot = name.lastIndexOf(QLatin1Char('.'));
        if (dot < 0) {
            return;
        }
        const QString suffix = name.mid(dot + 1).toLower();
        if (suffix == QStringLiteral("png") || suffix == QStringLiteral("tga")) {
            nameEdit_->setText(name.left(dot + 1) + extension);
        }
    });
    connect(rgbaCheck_, &QCheckBox::toggled, this, [this] { updateAlphaEnabled(); });
    connect(colorButton_, &QPushButton::clicked, this, &CreateTextureDialog::pickColor);

    const QSpinBox* const channelSpins[] = {rSpin_, gSpin_, bSpin_, aSpin_};
    for (const QSpinBox* spin : channelSpins) {
        connect(spin, &QSpinBox::valueChanged, this, [this] {
            const QSignalBlocker blockerR(rSpin_);
            const QSignalBlocker blockerG(gSpin_);
            const QSignalBlocker blockerB(bSpin_);
            const QSignalBlocker blockerA(aSpin_);
            color_.setRgb(rSpin_->value(), gSpin_->value(), bSpin_->value(), aSpin_->value());
            updateColorPreview();
        });
    }

    applySizePreset();
    updateAlphaEnabled();
    updateColorPreview();

    setMinimumWidth(480);
}

CreateTextureRequest CreateTextureDialog::request() const {
    CreateTextureRequest req;
    req.name = nameEdit_->text().trimmed().toStdString();
    req.width = widthSpin_->value();
    req.height = heightSpin_->value();
    req.format = formatCombo_->currentData().toString().toStdString();
    req.rgba = rgbaCheck_->isChecked();
    req.r = static_cast<uint8_t>(rSpin_->value());
    req.g = static_cast<uint8_t>(gSpin_->value());
    req.b = static_cast<uint8_t>(bSpin_->value());
    req.a = static_cast<uint8_t>(aSpin_->value());
    req.assignSlot = assignCombo_->currentData().toInt();
    req.replaceExisting = replaceExisting_;
    return req;
}

void CreateTextureDialog::pickColor() {
    const QColor chosen =
        QColorDialog::getColor(color_, this, QStringLiteral("Начальный цвет текстуры"), QColorDialog::ShowAlphaChannel);
    if (!chosen.isValid()) {
        return;
    }
    color_ = chosen;
    if (!rgbaCheck_->isChecked()) {
        color_.setAlpha(255);
    }
    const QSignalBlocker blockerR(rSpin_);
    const QSignalBlocker blockerG(gSpin_);
    const QSignalBlocker blockerB(bSpin_);
    const QSignalBlocker blockerA(aSpin_);
    rSpin_->setValue(color_.red());
    gSpin_->setValue(color_.green());
    bSpin_->setValue(color_.blue());
    aSpin_->setValue(color_.alpha());
    updateColorPreview();
}

void CreateTextureDialog::updateColorPreview() {
    const int luminance = color_.red() * 299 + color_.green() * 587 + color_.blue() * 114;
    const QString foreground = luminance > 140000 ? QStringLiteral("#111111") : QStringLiteral("#f5f5f5");
    const QString hex = color_.name(QColor::HexRgb).toUpper();
    colorButton_->setText(hex);
    colorButton_->setStyleSheet(
        QStringLiteral("QPushButton { background-color: %1; color: %2; border: 1px solid #555; border-radius: 3px; "
                       "padding: 4px 8px; } QPushButton:hover { border-color: #222; }")
            .arg(color_.name(QColor::HexRgb), foreground));
    colorButton_->setToolTip(QStringLiteral("RGBA: %1, %2, %3, %4")
                                 .arg(color_.red())
                                 .arg(color_.green())
                                 .arg(color_.blue())
                                 .arg(color_.alpha()));
}

void CreateTextureDialog::updateSizeEnabled() {
    const bool custom = sizePreset_->currentData().toInt() <= 0;
    widthSpin_->setEnabled(custom);
    heightSpin_->setEnabled(custom);
}

void CreateTextureDialog::applySizePreset() {
    const int size = sizePreset_->currentData().toInt();
    if (size > 0) {
        const QSignalBlocker blockerWidth(widthSpin_);
        const QSignalBlocker blockerHeight(heightSpin_);
        widthSpin_->setValue(size);
        heightSpin_->setValue(size);
    }
    updateSizeEnabled();
}

void CreateTextureDialog::updateAlphaEnabled() {
    const bool enabled = rgbaCheck_->isChecked();
    aSpin_->setEnabled(enabled);
    if (!enabled) {
        const QSignalBlocker blocker(aSpin_);
        aSpin_->setValue(255);
        color_.setAlpha(255);
        updateColorPreview();
    }
}

void CreateTextureDialog::accept() {
    QString name = nameEdit_->text().trimmed();
    if (name.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("Создать текстуру"), QStringLiteral("Введите имя текстуры."));
        return;
    }
    if (widthSpin_->value() <= 0 || heightSpin_->value() <= 0) {
        QMessageBox::warning(this, QStringLiteral("Создать текстуру"),
                             QStringLiteral("Ширина и высота должны быть больше нуля."));
        return;
    }
    if (QFileInfo(name).suffix().isEmpty()) {
        name += QLatin1Char('.') + extensionForFormat(formatCombo_->currentData().toString());
    }
    nameEdit_->setText(name);

    const std::string nameStd = name.toStdString();
    for (const TextureAsset& texture : model_.textures) {
        if (texture.name != nameStd) {
            continue;
        }
        const QMessageBox::StandardButton answer = QMessageBox::question(
            this, QStringLiteral("Создать текстуру"),
            QStringLiteral("Текстура с именем «%1» уже существует. Заменить её?").arg(name),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (answer != QMessageBox::Yes) {
            return;
        }
        replaceExisting_ = true;
        break;
    }
    QDialog::accept();
}

} // namespace rme::ui
