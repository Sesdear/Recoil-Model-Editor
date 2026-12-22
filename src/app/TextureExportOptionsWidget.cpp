#include "app/TextureExportOptionsWidget.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QSignalBlocker>
#include <QVBoxLayout>

namespace rme::ui {

TextureExportOptionsWidget::TextureExportOptionsWidget(QWidget* parent) : QWidget(parent) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(4);

    auto* form = new QFormLayout;
    form->setContentsMargins(0, 0, 0, 0);
    formatCombo_ = new QComboBox(this);
    formatCombo_->setObjectName(QStringLiteral("rmeTextureExportFormatCombo"));
    formatCombo_->addItem(QStringLiteral("TGA"), static_cast<int>(TextureExportFormat::Tga));
    formatCombo_->addItem(QStringLiteral("PNG"), static_cast<int>(TextureExportFormat::Png));
    formatCombo_->addItem(QStringLiteral("Original Format"), static_cast<int>(TextureExportFormat::Original));
    formatCombo_->setToolTip(
        QStringLiteral("Формат текстур при экспорте S3O. «Original Format» сохраняет исходные байты."));
    form->addRow(QStringLiteral("Формат текстур:"), formatCombo_);

    colorDepthCombo_ = new QComboBox(this);
    colorDepthCombo_->setObjectName(QStringLiteral("rmeTextureColorDepthCombo"));
    colorDepthCombo_->addItem(QStringLiteral("Auto (24-bit RGB / 32-bit RGBA)"), 0);
    colorDepthCombo_->addItem(QStringLiteral("24-bit RGB"), 24);
    colorDepthCombo_->addItem(QStringLiteral("32-bit RGBA"), 32);
    colorDepthCombo_->setToolTip(
        QStringLiteral("Глубина цвета TGA: Auto выбирает 24-bit для непрозрачных изображений и 32-bit RGBA "
                       "при наличии альфа-канала."));
    form->addRow(QStringLiteral("Глубина цвета:"), colorDepthCombo_);
    layout->addLayout(form);

    preserveAlphaCheck_ = new QCheckBox(QStringLiteral("Сохранять альфа-канал"), this);
    preserveAlphaCheck_->setObjectName(QStringLiteral("rmeTexturePreserveAlphaCheck"));
    preserveAlphaCheck_->setChecked(true);
    layout->addWidget(preserveAlphaCheck_);

    rleCheck_ = new QCheckBox(QStringLiteral("RLE-сжатие TGA"), this);
    rleCheck_->setObjectName(QStringLiteral("rmeTextureRleCheck"));
    layout->addWidget(rleCheck_);

    convertOnExportCheck_ = new QCheckBox(QStringLiteral("Конвертировать при экспорте"), this);
    convertOnExportCheck_->setObjectName(QStringLiteral("rmeTextureConvertOnExportCheck"));
    convertOnExportCheck_->setChecked(true);
    convertOnExportCheck_->setToolTip(
        QStringLiteral("Выполнять реальную конвертацию пикселей; при снятом флаге используются исходные байты."));
    layout->addWidget(convertOnExportCheck_);

    connect(formatCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int) { updateEnabledStates(); emit changed(); });
    connect(colorDepthCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) { emit changed(); });
    connect(preserveAlphaCheck_, &QCheckBox::toggled, this, [this](bool) { emit changed(); });
    connect(rleCheck_, &QCheckBox::toggled, this, [this](bool) { emit changed(); });
    connect(convertOnExportCheck_, &QCheckBox::toggled, this, [this](bool) {
        updateEnabledStates();
        emit changed();
    });
    updateEnabledStates();
}

void TextureExportOptionsWidget::updateEnabledStates() {
    const bool converting = convertOnExportCheck_->isChecked();
    const auto format = static_cast<TextureExportFormat>(formatCombo_->currentData().toInt());
    const bool tga = converting && format == TextureExportFormat::Tga;
    formatCombo_->setEnabled(!formatLocked_);
    convertOnExportCheck_->setEnabled(true);
    colorDepthCombo_->setEnabled(tga);
    preserveAlphaCheck_->setEnabled(converting);
    rleCheck_->setEnabled(tga);
}

void TextureExportOptionsWidget::setOptions(const TextureExportOptions& options) {
    {
        const QSignalBlocker formatBlock(formatCombo_);
        const QSignalBlocker depthBlock(colorDepthCombo_);
        const QSignalBlocker alphaBlock(preserveAlphaCheck_);
        const QSignalBlocker rleBlock(rleCheck_);
        const int formatIndex = formatCombo_->findData(static_cast<int>(options.format));
        formatCombo_->setCurrentIndex(formatIndex >= 0 ? formatIndex : 0);
        int depthValue = 0;
        switch (options.colorDepth) {
            case TgaColorDepth::Auto: depthValue = 0; break;
            case TgaColorDepth::Rgb24: depthValue = 24; break;
            case TgaColorDepth::Rgba32: depthValue = 32; break;
        }
        const int depthIndex = colorDepthCombo_->findData(depthValue);
        colorDepthCombo_->setCurrentIndex(depthIndex >= 0 ? depthIndex : 0);
        preserveAlphaCheck_->setChecked(options.preserveAlpha);
        rleCheck_->setChecked(options.rleCompression);
    }
    updateEnabledStates();
}

TextureExportOptions TextureExportOptionsWidget::options() const {
    TextureExportOptions options;
    switch (formatCombo_->currentData().toInt()) {
        case static_cast<int>(TextureExportFormat::Png): options.format = TextureExportFormat::Png; break;
        case static_cast<int>(TextureExportFormat::Original): options.format = TextureExportFormat::Original; break;
        default: options.format = TextureExportFormat::Tga; break;
    }
    switch (colorDepthCombo_->currentData().toInt()) {
        case 24: options.colorDepth = TgaColorDepth::Rgb24; break;
        case 32: options.colorDepth = TgaColorDepth::Rgba32; break;
        default: options.colorDepth = TgaColorDepth::Auto; break;
    }
    options.preserveAlpha = preserveAlphaCheck_->isChecked();
    options.rleCompression = rleCheck_->isChecked();
    return options;
}

void TextureExportOptionsWidget::setConvertOnExport(bool convert) {
    const QSignalBlocker blocker(convertOnExportCheck_);
    convertOnExportCheck_->setChecked(convert);
    updateEnabledStates();
}

bool TextureExportOptionsWidget::convertOnExport() const {
    return convertOnExportCheck_->isChecked();
}

void TextureExportOptionsWidget::setFormatLocked(bool locked) {
    formatLocked_ = locked;
    updateEnabledStates();
}

} // namespace rme::ui
